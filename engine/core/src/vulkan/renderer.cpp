#include "vulkan/vulkan_utils.hpp"
#include "vulkan/pipelines/pipeline_factory.hpp"
#include "vulkan/render_resources.hpp"
#include "vulkan/gpu_buffer_manager.hpp"
#include "lithic3d/vulkan/vulkan_window_delegate.hpp"
#include "lithic3d/renderer.hpp"
#include "lithic3d/exception.hpp"
#include "lithic3d/logger.hpp"
#include "lithic3d/utils.hpp"
#include "lithic3d/time.hpp"
#include "lithic3d/thread.hpp"
#include "lithic3d/triple_buffer.hpp"
#include "lithic3d/trace.hpp"
#include "lithic3d/platform.hpp"
#include "lithic3d/strings.hpp"
#include "lithic3d/game_data_paths.hpp"
#include "lithic3d/work_queue.hpp"
#include <array>
#include <vector>
#include <algorithm>
#include <cstring>
#include <optional>
#include <fstream>
#include <atomic>
#include <set>
#include <map>
#include <cassert>
#include <iostream>
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#if !defined(NDEBUG) && !defined(VULKAN_VALIDATION_LAYERS_OFF)
#define USE_VALIDATION_LAYERS 1
#endif

namespace lithic3d
{
namespace render
{
namespace
{

const std::vector<const char*> ValidationLayers = {
  "VK_LAYER_KHRONOS_validation"
};

const std::vector<const char*> DeviceExtensions = {
  VK_KHR_SWAPCHAIN_EXTENSION_NAME,
#ifdef PLATFORM_OSX
  "VK_KHR_portability_subset",
#endif
};

using PipelineKey = ShaderProgramSpec;

const HashedString strAddMesh = hashString("add_mesh");
const HashedString strRemoveMesh = hashString("remove_mesh");

// 90 degrees clockwise
// TODO: Support other rotations
VkRect2D rotateRect(const VkRect2D& rect)
{
  return VkRect2D{
    .offset {
      .x = rect.offset.y,
      .y = rect.offset.x
    },
    .extent{
      .width = rect.extent.height,
      .height = rect.extent.width
    }
  };
}

// 90 degrees clockwise
// TODO: Support other rotations
ScreenMargins rotateMargins(const ScreenMargins& margins)
{
  return ScreenMargins{
    .left = margins.bottom,
    .right = margins.top,
    .top = margins.left,
    .bottom = margins.right
  };
}

PipelineKey getPipelineKey(RenderPass renderPass, MeshFeatureSet meshFeatures,
  MaterialFeatureSet materialFeatures)
{
  PipelineKey key{
    .renderPass = renderPass,
    .meshFeatures = meshFeatures,
    .materialFeatures{} 
  };

  // If not a shadow pass
  if (renderPass > RenderPass::Shadow2) {
    key.materialFeatures = materialFeatures;
  }

  return key;
}

enum class QueueType
{
  Graphics,
  Present,
  Compute,
  Transfer
};

struct QueueFamilyIndices
{
  std::optional<uint32_t> graphicsFamily = std::nullopt;
  std::optional<uint32_t> presentFamily = std::nullopt;
  std::optional<uint32_t> computeFamily = std::nullopt;
  std::optional<uint32_t> transferFamily = std::nullopt;

  bool isComplete() const
  {
    return graphicsFamily.has_value() && presentFamily.has_value() && computeFamily.has_value()
      && transferFamily.has_value();
  }
};

struct SwapChainSupportDetails
{
  VkSurfaceCapabilitiesKHR capabilities;
  std::vector<VkSurfaceFormatKHR> formats;
  std::vector<VkPresentModeKHR> presentModes;
};

struct RenderPassState
{
  RenderGraph graph;
  std::map<RenderGraph::Key, RenderNode*> lookup;
  Vec3f viewPos;
  Mat4x4f viewMatrix;
  Mat4x4f projectionMatrix;
};

struct LightState
{
  Vec3f position;
  Vec3f direction;
  Vec3f colour;
  float ambient;
  float specular;
//  float zFar;
};

struct LightingState
{
  uint32_t numPointLights;
  LightState pointLights[MAX_POINT_LIGHTS];
  LightState directionalLight;
};

struct FrameState
{
  std::array<RenderPassState, 6> renderPasses; // TODO: Remove hard-coded 6
  std::array<bool, 6> activeRenderPasses;      //
  LightingState lighting;
  Vec4f clearColour;
  std::optional<RenderPass> currentRenderPass;
  uint32_t currentOrderKey = 0;
  std::vector<VkRect2D> scissors;
  uint32_t currentScissor = 0;
};

struct Subpass
{
  VkRenderPass renderPass = VK_NULL_HANDLE;
  uint32_t subpass = 0;
};

class RendererImpl : public Renderer
{
  public:
    RendererImpl(WindowDelegate& window, ResourceManager& resourceManager,
      const GameDataPaths& paths, Logger& logger, const ScreenMargins& margins, bool editorMode);

    void start() override;
    bool isStarted() const override;
    void onResize() override;
    void reset() override;
    double frameRate() const override;
    Vec2i getScreenSize() const override;
    Vec2i getViewportSize() const override;
    float getAspectRatio() const override;
    float getViewportRotation() const override;
    const ScreenMargins& getMargins() const override;
    void checkError() const override;

    // Initialisation
    //
    void compileShader(const ShaderProgramSpec& spec) override;
    bool hasCompiledShader(const ShaderProgramSpec& spec) const override;

    // Textures
    //
    void addTexture(ResourceId id, TexturePtr texture, bool genMipmaps) override;
    void addNormalMap(ResourceId id, TexturePtr texture, bool genMipmaps) override;
    void addCubeMap(ResourceId id, std::array<TexturePtr, 6>&& textures) override;
    void removeTexture(ResourceId id) override;
    void removeCubeMap(ResourceId id) override;

    // Videos
    //
    void addVideoSurface(ResourceId id, Vec2u resolution) override;
    void writeVideoSurface(ResourceId id, const VideoFrame& frame) override;
    void removeVideoSurface(ResourceId id) override;

    // Meshes
    //
    void addMesh(ResourceId id, MeshPtr mesh) override;
    const Mesh& getMesh(ResourceId id) const override;
    void removeMesh(ResourceId id) override;

    // Materials
    //
    void addMaterial(ResourceId id, MaterialPtr material) override;
    void removeMaterial(ResourceId id) override;

    // Per frame draw functions
    //
    void beginFrame(const Vec4f& clearColour) override;
    void beginPass(RenderPass renderPass, const Vec3f& viewPos, const Mat4x4f& viewMatrix,
      const Mat4x4f& projectionMatrix) override;
    void setOrderKey(uint32_t order) override;
    void setScissor(const Recti& scissor) override;
    void drawModel(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures, const Vec4f& colour,
      const Mat4x4f& transform) override;
    void drawModel(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures, const Vec4f& colour, const Mat4x4f& transform,
      const std::vector<Mat4x4f>& jointTransforms) override;
    void drawInstance(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures, const Mat4x4f& transform) override;
    void drawSprite(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures, const std::array<Vec2f, 4>& uvCoords,
      const Vec4f& colour, const Mat4x4f& transform) override;
    void drawVideo(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId surfaceId,
      const Mat4x4f& transform) override;
    void drawQuad(ResourceId mesh, const MeshFeatureSet& meshFeatures, float radius,
      const Vec4f& colour, const Mat4x4f& transform) override;
    void drawPointLight(const Vec3f& colour, float ambient, float specular,
      const Mat4x4f& transform) override;
    void drawDirectionalLight(const Vec3f& colour, float ambient, float specular,
      const Mat4x4f& transform) override;
    void drawDynamicText(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures, const std::string& text, const Vec4f& colour,
      const Mat4x4f& transform) override;
    void drawSkybox(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId cubeMap,
      const MaterialFeatureSet& cubeMapFeatures) override;
    void drawParticles(ResourceId material, const Mat4x4f& transform) override;
    void endPass() override;
    void endFrame() override;

    ~RendererImpl() override;

    void dbg_printMemUsageInfo(std::ostream& stream) const override;

  private:
    static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
      VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
      const VkDebugUtilsMessengerCallbackDataEXT* data, void* userData);

    void createInstance();
    void pickPhysicalDevice();
    bool isPhysicalDeviceSuitable(VkPhysicalDevice device) const;
    void checkValidationLayerSupport() const;
    bool checkDeviceExtensionSupport(VkPhysicalDevice device) const;
    std::vector<const char*> getRequiredExtensions() const;
    void setupDebugMessenger();
    void destroyDebugMessenger();
    VkDebugUtilsMessengerCreateInfoEXT getDebugMessengerCreateInfo() const;
    QueueFamilyIndices findQueueFamilies(VkPhysicalDevice device) const;
    void createLogicalDevice();
    SwapChainSupportDetails querySwapChainSupport(VkPhysicalDevice device) const;
    VkSurfaceFormatKHR chooseSwapChainSurfaceFormat(
      const std::vector<VkSurfaceFormatKHR>& formats) const;
    VkPresentModeKHR chooseSwapChainPresentMode(const std::vector<VkPresentModeKHR>& modes) const;
    VkExtent2D chooseSwapChainExtent(const VkSurfaceCapabilitiesKHR& capabilities) const;
    void createSwapChain();
    void createSwapChain(VkExtent2D extent);
    void recreateSwapChain(bool recreateSurface);
    void cleanupSwapChain();
    void createImageViews();
    void createCommandPools();
    void createFramebuffers();
    void createRenderPasses();
    void createShadowRenderPass();
    void createMainRenderPass();
    void createOverlayRenderPass();
    VkCommandPool createResourceThreadCommandPool();
    void createDepthResources();
    void createCommandBuffers();
    void doShadowPass(VkCommandBuffer commandBuffer, uint32_t cascade);
    void doMainPass(VkCommandBuffer commandBuffer);
    void doOverlayPass(VkCommandBuffer commandBuffer);
    void doSsrPass(VkCommandBuffer commandBuffer);
    void updateLightingUbo();
    void updateLightTransformsUbo();
    void updateCameraTransformsUbo(RenderPass renderPass);
    void finishFrame();
    void createSyncObjects();
    void renderLoop();
    void doComputePass();
    void recordCommandBuffer(RenderPass renderPass, const RenderGraph& renderGraph,
      const std::vector<VkRect2D>& scissors, VkCommandBuffer commandBuffer,
      uint32_t shadowMapCascade); // TODO: Remove shadowMapCascade
    RenderGraph::Key generateRenderGraphKey(uint32_t orderKey, ResourceId mesh,
      const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures) const;
    GraphicsPipeline& choosePipeline(RenderPass renderPass, const RenderNode& node);
    void drawModelInternal(ResourceId mesh, const MeshFeatureSet& meshFeatures, ResourceId material,
      const MaterialFeatureSet& materialFeatures, const Mat4x4f& transform, const Vec4f& colour,
      const std::optional<std::vector<Mat4x4f>>& jointTransforms);

    ResourceManager& m_resourceManager;
    const GameDataPaths& m_paths;
    ScreenMargins m_margins;
    VulkanWindowDelegate& m_window;
    Logger& m_logger;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkPhysicalDeviceLimits m_deviceLimits;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger;
    VkDevice m_device = VK_NULL_HANDLE;
    QueueFamilyIndices m_queueFamilyIndices;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue m_presentQueue = VK_NULL_HANDLE;
    VkQueue m_transferQueue = VK_NULL_HANDLE;
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_swapchainImageFormat;
    VkExtent2D m_swapchainExtent;
    std::array<Subpass, NUM_RENDER_PASSES> m_renderPasses{};
    GpuBufferManagerPtr m_bufferManager;
    float m_viewportRotation = 0;
    // Equals swapchain extent (with width/height swapped if rotated) with margins subtracted
    Vec2i m_viewDimensions;
    std::vector<VkImageView> m_swapchainImageViews;
    std::vector<VkImage> m_swapchainImages;
    std::vector<VkFramebuffer> m_swapchainFramebuffers;
    std::vector<VkFramebuffer> m_shadowMapFramebuffers;
    GpuImagePtr m_depthImage;
    std::array<VkCommandBuffer, MAX_FRAMES_IN_FLIGHT> m_commandBuffers;
    uint32_t m_imageIndex = 0;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;

    // Compute resources
    VkQueue m_computeQueue = VK_NULL_HANDLE;
    VkCommandPool m_computeCommandPool = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, MAX_FRAMES_IN_FLIGHT> m_computeCommandBuffers;
    std::array<VkFence, MAX_FRAMES_IN_FLIGHT> m_computeInFlightFences;
    std::array<VkSemaphore, MAX_FRAMES_IN_FLIGHT> m_computeFinishedSemaphores;

    size_t m_currentFrame = 0;
    std::atomic<int> m_framebufferResized = 0;
    std::atomic<bool> m_requireReset = 0;

    std::array<VkSemaphore, MAX_FRAMES_IN_FLIGHT> m_imageAvailableSemaphores;
    std::vector<VkSemaphore> m_renderFinishedSemaphores;
    std::array<VkFence, MAX_FRAMES_IN_FLIGHT> m_inFlightFences;

    TripleBuffer<FrameState> m_frameStates;
  
    RenderResourcesPtr m_resources;
    PipelineFactoryPtr m_pipelineFactory;
    std::unordered_map<PipelineKey, GraphicsPipelinePtr> m_pipelines;
    ComputePipelinePtr m_computePipeline; // TODO: Multiple pipelines

    Timer m_timer;
    std::atomic<double> m_frameRate;
    uint32_t m_frameNumber = 0;

    WorkQueue m_workQueue;  // TODO: Need this?
    Thread m_renderThread;
    Thread m_submissionThread;
    std::atomic<bool> m_running;
    mutable std::mutex m_errorMutex;
    bool m_hasError = false;
    std::string m_error;
};

RendererImpl::RendererImpl(WindowDelegate& window, ResourceManager& resourceManager,
  const GameDataPaths& paths, Logger& logger, const ScreenMargins& margins, bool editorMode)
  : m_resourceManager(resourceManager)
  , m_paths(paths)
  , m_margins(margins)
  , m_window(dynamic_cast<VulkanWindowDelegate&>(window))
  , m_logger(logger)
{
  DBG_TRACE(m_logger);

  m_logger.info(STR("Lithic3D " << getVersionString()));

  DBG_LOG(m_logger, STR("Main thread: " << std::this_thread::get_id()));

  m_renderThread.run<void>([this]() {
    DBG_LOG(m_logger, STR("Render thread: " << std::this_thread::get_id()));

    createInstance();
#ifdef USE_VALIDATION_LAYERS
    setupDebugMessenger();
#endif
  }).get();
  if (m_window.needsPhysicalDeviceForSurfaceCreation()) {
    m_renderThread.run<void>([this]() {
      pickPhysicalDevice();
    }).get();
    m_surface = m_window.createSurface(m_instance, m_physicalDevice);
  }
  else {
    m_surface = m_window.createSurface(m_instance, m_physicalDevice);
    m_renderThread.run<void>([this]() {
      pickPhysicalDevice();
    }).get();
  }
  m_renderThread.run<void>([this]() {
    createLogicalDevice();
  }).get();
  createSwapChain();
  m_renderThread.run<void>([this]() {
    createImageViews();
    createRenderPasses();
    createCommandPools();
  }).get();
  // Do we really need to be on the resource thread?
  m_resourceManager.thread().run<void>([this]() {
    DBG_LOG(m_logger, STR("Resource thread: " << std::this_thread::get_id()));

    auto commandPool = createResourceThreadCommandPool();

    m_bufferManager = createGpuBufferManager(m_physicalDevice, m_device, m_instance, commandPool,
      m_transferQueue, m_submissionThread, m_logger);

    m_resources = createRenderResources(std::this_thread::get_id(), *m_bufferManager,
      m_physicalDevice, m_device, commandPool, m_logger);
  }).get();
  m_renderThread.run<void>([this]() {
    m_resources->initialise();
    createDepthResources();
    createFramebuffers();
    createCommandBuffers();
    createSyncObjects();
  }).get();

  m_pipelineFactory = createPipelineFactory(*m_resources, m_logger, m_device, editorMode);
}

void RendererImpl::start()
{
  DBG_TRACE(m_logger);

  m_running = true;
  m_renderThread.run<void>([&]() {
    renderLoop();
  });
}

bool RendererImpl::isStarted() const
{
  return m_running;
}

void RendererImpl::checkError() const
{
  DBG_TRACE(m_logger);

  SCOPED_LOCK(m_errorMutex);

  if (m_hasError) {
    EXCEPTION(m_error);
  }
}

float RendererImpl::getViewportRotation() const
{
  return m_viewportRotation;
}

void RendererImpl::compileShader(const ShaderProgramSpec& spec)
{
  DBG_TRACE(m_logger);

  DBG_LOG(m_logger, STR("Compiling shader: [ Type: " << spec.type << ", RenderPass: "
    << spec.renderPass << ", Mesh: (" << spec.meshFeatures.vertexLayout << ") "
    << spec.meshFeatures.flags.to_string() << ", Material: "
    << spec.materialFeatures.flags.to_string() << " ]"));

  auto compile = [&, this]() {
    if (spec.type == ShaderProgramType::Compute) {
      auto shader = loadShaderProgram(m_paths.shadersDir, spec);
      m_computePipeline = m_pipelineFactory->createComputePipeline(spec, shader);
      return;
    }

    auto addPipeline = [this](PipelineKey key, VkExtent2D extent) {
      if (!m_pipelines.contains(key)) {
        auto shader = loadShaderProgram(m_paths.shadersDir, key);

        auto subpass = m_renderPasses[static_cast<size_t>(key.renderPass)];
        auto pipeline = m_pipelineFactory->createGraphicsPipeline(key, shader, subpass.renderPass,
          subpass.subpass, extent, m_viewportRotation != 0 ? rotateMargins(m_margins) : m_margins);

        m_pipelines.insert(std::make_pair(key, std::move(pipeline)));
      }
    };

    switch (spec.renderPass) {
      case RenderPass::Overlay:
      case RenderPass::Main: {
        addPipeline(PipelineKey{
          .renderPass = spec.renderPass,
          .meshFeatures = spec.meshFeatures,
          .materialFeatures = spec.materialFeatures
        }, m_swapchainExtent);
        break;
      }
      case RenderPass::Shadow0:
      case RenderPass::Shadow1:
      case RenderPass::Shadow2: {
        addPipeline(PipelineKey{
          .renderPass = spec.renderPass,
          .meshFeatures = spec.meshFeatures,
          .materialFeatures = {}
        }, VkExtent2D{ SHADOW_MAP_W, SHADOW_MAP_H });
        break;
      }
      case RenderPass::Ssr: {
        // TODO
        break;
      }
    }
  };

  if (m_running) {
    m_workQueue.addWorkItem(std::move(compile)).get();
  }
  else {
    compile();
  }
}

double RendererImpl::frameRate() const
{
  return m_frameRate;
}

void RendererImpl::onResize()
{
  DBG_TRACE(m_logger);

  ++m_framebufferResized;
}

void RendererImpl::reset()
{
  DBG_TRACE(m_logger);

  m_requireReset = true;
}

Vec2i RendererImpl::getScreenSize() const
{
  // TODO: Needs mutex

  return {
    static_cast<int>(m_swapchainExtent.width),
    static_cast<int>(m_swapchainExtent.height)
  };
}

Vec2i RendererImpl::getViewportSize() const
{
  // TODO: Needs mutex

  return m_viewDimensions;
}

float RendererImpl::getAspectRatio() const
{
  auto size = getViewportSize();
  return static_cast<float>(size[0]) / size[1];
}

const ScreenMargins& RendererImpl::getMargins() const
{
  return m_margins;
}

bool RendererImpl::hasCompiledShader(const ShaderProgramSpec& spec) const
{
  auto key = getPipelineKey(spec.renderPass, spec.meshFeatures, spec.materialFeatures);
  return m_pipelines.contains(key);
}

RenderGraph::Key RendererImpl::generateRenderGraphKey(uint32_t orderKey, ResourceId mesh,
  const MeshFeatureSet& meshFeatures, ResourceId material,
  const MaterialFeatureSet& matFeatures) const
{
  static RenderGraph::KeyPart nextId = 0;

  PipelineKey pipelineKey{
    .renderPass = RenderPass::Main,
    .meshFeatures = meshFeatures,
    .materialFeatures = matFeatures
  };
  auto pipelineHash = std::hash<PipelineKey>{}(pipelineKey);

  if (meshFeatures.flags.test(MeshFeatures::IsInstanced)) {
    return {
      static_cast<RenderGraph::KeyPart>(orderKey),
      static_cast<RenderGraph::KeyPart>(matFeatures.flags.test(MaterialFeatures::HasTransparency)),
      static_cast<RenderGraph::KeyPart>(pipelineHash),
      static_cast<RenderGraph::KeyPart>(mesh),
      static_cast<RenderGraph::KeyPart>(material),
      meshFeatures.flags.test(MeshFeatures::IsParticles) ? nextId++ : 0
    };
  }
  else if (meshFeatures.flags.test(MeshFeatures::IsSkybox)) {
    return {
      static_cast<RenderGraph::KeyPart>(orderKey),
      static_cast<RenderGraph::KeyPart>(matFeatures.flags.test(MaterialFeatures::HasTransparency)),
      static_cast<RenderGraph::KeyPart>(pipelineHash),
      0,
      0,
      0
    };
  }
  else {
    return {
      static_cast<RenderGraph::KeyPart>(orderKey),
      static_cast<RenderGraph::KeyPart>(matFeatures.flags.test(MaterialFeatures::HasTransparency)),
      static_cast<RenderGraph::KeyPart>(pipelineHash),
      static_cast<RenderGraph::KeyPart>(mesh),
      static_cast<RenderGraph::KeyPart>(material),
      nextId++
    };
  }
}

void RendererImpl::drawInstance(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures, const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, material,
    materialFeatures);

  InstancedModelNode* node = nullptr;
  auto i = state.lookup.find(key);
  if (i != state.lookup.end()) {
    node = dynamic_cast<InstancedModelNode*>(i->second);
  }
  else {
    auto newNode = std::make_unique<InstancedModelNode>();
    newNode->mesh = mesh;
    newNode->meshFeatures = meshFeatures;
    newNode->material = material;
    newNode->materialFeatures = materialFeatures;
    newNode->scissorId = frameState.currentScissor;
    node = newNode.get();
    renderGraph.insert(key, std::move(newNode));
    state.lookup.insert({ key, node });
  }
  node->instances.push_back(MeshInstance{transform});
}

void RendererImpl::drawSprite(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures,
  const std::array<Vec2f, 4>& uvCoords, const Vec4f& colour, const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto node = std::make_unique<SpriteNode>();
  node->mesh = mesh;
  node->meshFeatures = meshFeatures;
  node->material = material;
  node->materialFeatures = materialFeatures;
  node->modelMatrix = transform;
  node->uvCoords = uvCoords;
  node->colour = colour;
  node->scissorId = frameState.currentScissor;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, material,
    materialFeatures);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

// TODO: meshFeatures is redundant?
void RendererImpl::drawVideo(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId surfaceId, const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  MaterialFeatureSet materialFeatures{
    .flags = bitflag(MaterialFeatures::IsVideo)
  };

  auto node = std::make_unique<VideoNode>();
  node->mesh = mesh;
  node->meshFeatures = meshFeatures;
  node->material = surfaceId;
  node->materialFeatures = materialFeatures;
  node->modelMatrix = transform;
  node->scissorId = frameState.currentScissor;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, surfaceId,
    materialFeatures);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

void RendererImpl::drawQuad(ResourceId mesh, const MeshFeatureSet& meshFeatures, float radius,
  const Vec4f& colour, const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto node = std::make_unique<QuadNode>();
  node->mesh = mesh;
  node->meshFeatures = meshFeatures;
  node->modelMatrix = transform;
  node->radius = radius;
  node->colour = colour;
  node->scissorId = frameState.currentScissor;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, node->material,
    node->materialFeatures);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

void RendererImpl::drawModel(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures, const Vec4f& colour,
  const Mat4x4f& transform, const std::vector<Mat4x4f>& jointTransforms)
{
  drawModelInternal(mesh, meshFeatures, material, materialFeatures, transform, colour,
    jointTransforms);
}

void RendererImpl::drawModel(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures, const Vec4f& colour,
  const Mat4x4f& transform)
{
  drawModelInternal(mesh, meshFeatures, material, materialFeatures, transform, colour,
    std::nullopt);
}

void RendererImpl::drawModelInternal(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures, const Mat4x4f& transform,
  const Vec4f& colour, const std::optional<std::vector<Mat4x4f>>& jointTransforms)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto node = std::make_unique<DefaultModelNode>();
  node->mesh = mesh;
  node->meshFeatures = meshFeatures;
  node->material = material;
  node->materialFeatures = materialFeatures;
  node->modelMatrix = transform;
  node->colour = colour;
  node->jointTransforms = jointTransforms;
  node->scissorId = frameState.currentScissor;

  MaterialFeatureSet matFeaturesCpy = materialFeatures;
  if (colour[3] < 1.f) {
    matFeaturesCpy.flags.set(MaterialFeatures::HasTransparency);
  }
  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, material,
    matFeaturesCpy);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

void RendererImpl::drawPointLight(const Vec3f& colour, float ambient, float specular,
  const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  ASSERT(frameState.lighting.numPointLights < MAX_POINT_LIGHTS, "Exceeded max point lights");

  LightState& light = frameState.lighting.pointLights[frameState.lighting.numPointLights++];
  light.colour = colour;
  light.ambient = ambient;
  light.specular = specular;
  light.position = getTranslation(transform);
  light.direction = getDirection(transform);
}

void RendererImpl::drawDirectionalLight(const Vec3f& colour, float ambient, float specular,
  const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();

  LightState& light = frameState.lighting.directionalLight;
  light.colour = colour;
  light.ambient = ambient;
  light.specular = specular;
  light.position = getTranslation(transform);
  light.direction = getDirection(transform);
}

void RendererImpl::drawDynamicText(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures, const std::string& text,
  const Vec4f& colour, const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto node = std::make_unique<DynamicTextNode>();
  node->mesh = mesh;
  node->meshFeatures = meshFeatures;
  node->material = material;
  node->materialFeatures = materialFeatures;
  node->modelMatrix = transform;
  node->text = text;
  node->colour = colour;
  node->scissorId = frameState.currentScissor;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, material,
    materialFeatures);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

void RendererImpl::drawSkybox(ResourceId mesh, const MeshFeatureSet& meshFeatures,
  ResourceId material, const MaterialFeatureSet& materialFeatures)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto node = std::make_unique<SkyboxNode>();
  node->mesh = mesh;
  node->meshFeatures = meshFeatures;
  node->material = material;
  node->materialFeatures = materialFeatures;
  node->scissorId = frameState.currentScissor;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, mesh, meshFeatures, material,
    materialFeatures);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

void RendererImpl::drawParticles(ResourceId material, const Mat4x4f& transform)
{
  DBG_TRACE(m_logger);

  FrameState& frameState = m_frameStates.getWritable();
  auto& state = frameState.renderPasses[static_cast<int>(frameState.currentRenderPass.value())];
  RenderGraph& renderGraph = state.graph;

  auto node = std::make_unique<ParticlesNode>();
  // TODO: Retrieve mesh from render resources or let pipeline do it?
  node->meshFeatures.vertexLayout = { BufferUsage::AttrPosition, BufferUsage::AttrTexCoord };
  node->meshFeatures.flags = {
    bitflag(MeshFeatures::IsParticles) | bitflag(MeshFeatures::IsInstanced)
  };
  node->material = material;
  node->materialFeatures.flags = {
    bitflag(MaterialFeatures::HasTexture) | bitflag(MaterialFeatures::IsDoubleSided) |
    bitflag(MaterialFeatures::HasTransparency)
  };
  node->scissorId = frameState.currentScissor;
  node->modelMatrix = transform;

  auto key = generateRenderGraphKey(frameState.currentOrderKey, NULL_RESOURCE_ID,
    node->meshFeatures, node->material, node->materialFeatures);

  state.lookup.insert({ key, node.get() });
  renderGraph.insert(key, std::move(node));
}

void RendererImpl::beginFrame(const Vec4f& clearColour)
{
  DBG_TRACE(m_logger);

  VkRect2D defaultScissor{ VkOffset2D{0, 0}, m_swapchainExtent };
  if (m_viewportRotation != 0) {
    defaultScissor = rotateRect(defaultScissor);
  }

  auto& state = m_frameStates.getWritable();
  state.lighting = LightingState{};
  state.clearColour = clearColour;
  state.currentRenderPass = std::nullopt;
  state.renderPasses = {};
  state.activeRenderPasses = {};
  state.scissors.clear();
  state.scissors.push_back(defaultScissor);
  state.currentScissor = 0;
}

void RendererImpl::setOrderKey(uint32_t order)
{
  m_frameStates.getWritable().currentOrderKey = order;
}

void RendererImpl::setScissor(const Recti& scissor)
{
  auto& state = m_frameStates.getWritable();
  uint32_t index = static_cast<uint32_t>(state.scissors.size());
  state.scissors.push_back(VkRect2D{
    .offset{
      .x = scissor.x,
      .y = scissor.y
    },
    .extent{
      .width = static_cast<uint32_t>(scissor.w),
      .height = static_cast<uint32_t>(scissor.h)
    }
  });
  state.currentScissor = index;
}

void RendererImpl::beginPass(RenderPass renderPass, const Vec3f& viewPos, const Mat4x4f& viewMatrix,
  const Mat4x4f& projectionMatrix)
{
  DBG_TRACE(m_logger);

  // TODO: Extract viewPos from viewMatrix?

  auto& state = m_frameStates.getWritable();
  state.currentRenderPass = renderPass;

  auto& renderPassState = state.renderPasses[static_cast<int>(renderPass)];
  renderPassState.viewPos = viewPos;
  renderPassState.viewMatrix = viewMatrix;
  renderPassState.projectionMatrix = projectionMatrix;

  state.activeRenderPasses[static_cast<int>(renderPass)] = true;
}

void RendererImpl::doComputePass()
{
  VK_CHECK(vkWaitForFences(m_device, 1, &m_computeInFlightFences[m_currentFrame], VK_TRUE,
    UINT64_MAX), "Error waiting for fence");

  // TODO: Update UBOs here

  VK_CHECK(vkResetFences(m_device, 1, &m_computeInFlightFences[m_currentFrame]),
    "Error resetting fence");

  VkCommandBuffer commandBuffer = m_computeCommandBuffers[m_currentFrame];

  VK_CHECK(vkResetCommandBuffer(commandBuffer, 0), "Error resetting command buffer");

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;

  VK_CHECK(vkBeginCommandBuffer(commandBuffer, &beginInfo),
    "Failed to begin recording command buffer");

  m_computePipeline->recordCommandBuffer(commandBuffer, m_currentFrame, m_frameNumber);

  VK_CHECK(vkEndCommandBuffer(commandBuffer), "Failed to record command buffer");

  m_submissionThread.run<void>([this, commandBuffer]() {
    VkSubmitInfo submitInfo{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .pNext = nullptr,
      .waitSemaphoreCount = 0,
      .pWaitSemaphores = nullptr,
      .pWaitDstStageMask = 0,
      .commandBufferCount = 1,
      .pCommandBuffers = &commandBuffer,
      .signalSemaphoreCount = 1,
      .pSignalSemaphores = &m_computeFinishedSemaphores[m_currentFrame]
    };

    VK_CHECK(vkQueueSubmit(m_computeQueue, 1, &submitInfo, m_computeInFlightFences[m_currentFrame]),
      "Failed to submit compute command buffer");
  }).wait();
}

void RendererImpl::renderLoop()
{
  DBG_TRACE(m_logger);

  try {
    while (m_running) {
      m_resources->update(m_frameNumber);
      m_workQueue.runAll();

      doComputePass();

      VK_CHECK(vkWaitForFences(m_device, 1, &m_inFlightFences[m_currentFrame], VK_TRUE, UINT64_MAX),
        "Error waiting for fence");

      VkResult acqImgResult = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX,
        m_imageAvailableSemaphores[m_currentFrame], VK_NULL_HANDLE, &m_imageIndex);

      if (m_requireReset || acqImgResult == VK_ERROR_OUT_OF_DATE_KHR
        || acqImgResult == VK_ERROR_SURFACE_LOST_KHR || acqImgResult == VK_SUBOPTIMAL_KHR) {

        m_logger.info(STR("Recreating swap chain due to acquire image result " << acqImgResult));
        recreateSwapChain(m_requireReset || acqImgResult == VK_ERROR_SURFACE_LOST_KHR);
        m_requireReset = false;
        continue;
      }
      else if (acqImgResult != VK_SUCCESS) {
        EXCEPTION("Error obtaining image from swap chain");
      }

      VK_CHECK(vkResetFences(m_device, 1, &m_inFlightFences[m_currentFrame]),
        "Error resetting fence");

      auto commandBuffer = m_commandBuffers[m_currentFrame];

      VK_CHECK(vkResetCommandBuffer(commandBuffer, 0), "Error resetting command buffer");

      VkCommandBufferBeginInfo beginInfo{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = 0,
        .pInheritanceInfo = nullptr
      };

      VK_CHECK(vkBeginCommandBuffer(commandBuffer, &beginInfo),
        "Failed to begin recording command buffer");

      auto& frameState = m_frameStates.getReadable();

      bool colourAttachmentWritten = false;

      if (frameState.activeRenderPasses[static_cast<int>(RenderPass::Shadow0)]) {
        updateLightTransformsUbo();
        doShadowPass(commandBuffer, 0);
      }
      if (frameState.activeRenderPasses[static_cast<int>(RenderPass::Shadow1)]) {
        doShadowPass(commandBuffer, 1);
      }
      if (frameState.activeRenderPasses[static_cast<int>(RenderPass::Shadow2)]) {
        doShadowPass(commandBuffer, 2);
      }
      if (frameState.activeRenderPasses[static_cast<int>(RenderPass::Main)]) {
        updateCameraTransformsUbo(RenderPass::Main);
        updateLightingUbo();
        doMainPass(commandBuffer);
        colourAttachmentWritten = true;
      }
      if (frameState.activeRenderPasses[static_cast<int>(RenderPass::Ssr)]) {
        doSsrPass(commandBuffer);
      }
      if (frameState.activeRenderPasses[static_cast<int>(RenderPass::Overlay)]) {
        updateCameraTransformsUbo(RenderPass::Overlay);
        doOverlayPass(commandBuffer);
        colourAttachmentWritten = true;
      }

      VkImageMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = 0,
        .oldLayout = colourAttachmentWritten ?
          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = m_swapchainImages[m_imageIndex],
        .subresourceRange = VkImageSubresourceRange{
          .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
          .baseMipLevel = 0,
          .levelCount = 1,
          .baseArrayLayer = 0,
          .layerCount = 1
        }
      };

      vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

      VK_CHECK(vkEndCommandBuffer(commandBuffer), "Failed to record command buffer");

      finishFrame();

      m_frameStates.readComplete();

      m_frameRate = 1.0 / m_timer.elapsed();
      m_timer.reset();

      ++m_frameNumber;
    }
  }
  catch (const std::exception& e) {
    SCOPED_LOCK(m_errorMutex);

    m_hasError = true;
    m_error = e.what();
    m_running = false;
  }
}

void RendererImpl::updateCameraTransformsUbo(RenderPass renderPass)
{
  DBG_TRACE(m_logger);

  auto& frameState = m_frameStates.getReadable();
  auto& renderPassState = frameState.renderPasses[static_cast<int>(renderPass)];

  CameraTransformsUbo cameraTransformsUbo{
    .viewMatrix = renderPassState.viewMatrix,
    .projMatrix = renderPassState.projectionMatrix
  };

  if (renderPass == RenderPass::Overlay) {
    m_resources->updateOverlayCameraUbo(cameraTransformsUbo, m_currentFrame);
  }
  else {
    m_resources->updateMainCameraUbo(cameraTransformsUbo, m_currentFrame);
  }
}

void RendererImpl::updateLightTransformsUbo()
{
  DBG_TRACE(m_logger);

  auto& frameState = m_frameStates.getReadable();
  auto& shadowPass0State = frameState.renderPasses[static_cast<int>(RenderPass::Shadow0)];
  auto& shadowPass1State = frameState.renderPasses[static_cast<int>(RenderPass::Shadow1)];
  auto& shadowPass2State = frameState.renderPasses[static_cast<int>(RenderPass::Shadow2)];

  LightTransformsUbo lightTransformsUbo{
    .viewMatrix = {
      shadowPass0State.viewMatrix,
      shadowPass1State.viewMatrix,
      shadowPass2State.viewMatrix
    },
    .projMatrix = {
      shadowPass0State.projectionMatrix,
      shadowPass1State.projectionMatrix,
      shadowPass2State.projectionMatrix
    }
  };
  m_resources->updateLightTransformsUbo(lightTransformsUbo, m_currentFrame);
}

void RendererImpl::updateLightingUbo()
{
  DBG_TRACE(m_logger);

  auto& frameState = m_frameStates.getReadable();
  auto& renderPassState = frameState.renderPasses[static_cast<int>(RenderPass::Main)];

  LightingUbo lightingUbo{
    .viewPos = renderPassState.viewPos,
    .numPointLights = frameState.lighting.numPointLights,
    .lights{},
    .directionalLight = {
      .worldPos = frameState.lighting.directionalLight.position,
      ._pad0{},
      .colour = frameState.lighting.directionalLight.colour,
      .ambient = frameState.lighting.directionalLight.ambient,
      .specular = frameState.lighting.directionalLight.specular,
      ._pad1{}
    }
  };
  for (uint32_t i = 0; i < frameState.lighting.numPointLights; ++i) {
    auto& light = frameState.lighting.pointLights[i];

    lightingUbo.lights[i] = Light{
      .worldPos = light.position,
      ._pad0{},
      .colour = light.colour,
      .ambient = light.ambient,
      .specular = light.specular,
      ._pad1{}
    };
  }

  m_resources->updateLightingUbo(lightingUbo, m_currentFrame);
}

void RendererImpl::endPass()
{
  DBG_TRACE(m_logger);

  m_frameStates.getWritable().currentRenderPass = std::nullopt;
}

void RendererImpl::endFrame()
{
  DBG_TRACE(m_logger);

  m_frameStates.writeComplete();
}

void RendererImpl::finishFrame()
{
  DBG_TRACE(m_logger);

  m_submissionThread.run<void>([this]() {
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

    std::array<VkSemaphore, 2> waitSemaphores = {
      m_computeFinishedSemaphores[m_currentFrame],
      m_imageAvailableSemaphores[m_currentFrame]
    };
    std::array<VkPipelineStageFlags, 2> waitStages = {
      VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
    };

    submitInfo.waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size());
    submitInfo.pWaitSemaphores = waitSemaphores.data();
    submitInfo.pWaitDstStageMask = waitStages.data();
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &m_commandBuffers[m_currentFrame];

    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &m_renderFinishedSemaphores[m_imageIndex];

    VK_CHECK(vkQueueSubmit(m_graphicsQueue, 1, &submitInfo, m_inFlightFences[m_currentFrame]),
      "Failed to submit draw command buffer");

    VkSwapchainKHR swapchains[] = { m_swapchain };

    VkPresentInfoKHR presentInfo{
      .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .pNext = nullptr,
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &m_renderFinishedSemaphores[m_imageIndex],
      .swapchainCount = 1,
      .pSwapchains = swapchains,
      .pImageIndices = &m_imageIndex,
      .pResults = nullptr
    };

    VkResult presentResult = vkQueuePresentKHR(m_presentQueue, &presentInfo);
    if (m_requireReset || presentResult == VK_ERROR_OUT_OF_DATE_KHR
      || presentResult == VK_SUBOPTIMAL_KHR || presentResult == VK_ERROR_SURFACE_LOST_KHR
      || m_framebufferResized > 0) {

      m_logger.info(STR("Recreating swap chain due to present result " << presentResult));
      recreateSwapChain(m_requireReset || presentResult == VK_ERROR_SURFACE_LOST_KHR);

      m_framebufferResized = std::max(0, m_framebufferResized - 1);
      m_requireReset = false;
    }
    else if (presentResult != VK_SUCCESS) {
      EXCEPTION("Failed to present swap chain image");
    }
  }).wait();

  m_currentFrame = (m_currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
}

VkExtent2D RendererImpl::chooseSwapChainExtent(
  const VkSurfaceCapabilitiesKHR& capabilities) const
{
  if (capabilities.currentExtent.width == std::numeric_limits<uint32_t>::max()) {
    int width = 0;
    int height = 0;
    m_window.getFrameBufferSize(width, height);

    VkExtent2D extent = {
      static_cast<uint32_t>(width),
      static_cast<uint32_t>(height)
    };

    extent.width = std::max(capabilities.minImageExtent.width,
      std::min(capabilities.maxImageExtent.width, static_cast<uint32_t>(width)));
    extent.height = std::max(capabilities.minImageExtent.height,
      std::min(capabilities.maxImageExtent.height, static_cast<uint32_t>(height)));

    return extent;
  }
  else {
    return capabilities.currentExtent;
  }
}

VkPresentModeKHR RendererImpl::chooseSwapChainPresentMode(
  const std::vector<VkPresentModeKHR>& availableModes) const
{
  for (auto& mode : availableModes) {
    if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
      //return mode;
    }
  }

  return VK_PRESENT_MODE_FIFO_KHR;
}

VkSurfaceFormatKHR RendererImpl::chooseSwapChainSurfaceFormat(
  const std::vector<VkSurfaceFormatKHR>& availableFormats) const
{
  DBG_LOG(m_logger, "Available surface formats:");
  for ([[maybe_unused]] const auto& format : availableFormats) {
    DBG_LOG(m_logger, STR("Format = " << format.format << ", colourSpace = " << format.colorSpace));
  }

  for (const auto& format : availableFormats) {
    if (format.format == VK_FORMAT_B8G8R8A8_SRGB &&
      format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {

      return format;
    }
    if (format.format == VK_FORMAT_R8G8B8A8_UNORM &&
      format.colorSpace == VK_COLOR_SPACE_DISPLAY_P3_LINEAR_EXT) {

      return format;
    }
  }

  assert(availableFormats.size() > 0);

  m_logger.warn("Preferred swap chain surface format not available");

  return availableFormats[0];
}

void RendererImpl::createFramebuffers()
{
  DBG_TRACE(m_logger);

  m_swapchainFramebuffers.resize(m_swapchainImageViews.size());

  for (size_t i = 0; i < m_swapchainImageViews.size(); ++i) {
    std::array<VkImageView, 2> attachments = {
      m_swapchainImageViews[i],
      m_depthImage->vkImageViews()[0]
    };

    VkFramebufferCreateInfo framebufferInfo{
      .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
       // Also compatible with overlay render pass
      .renderPass = m_renderPasses[static_cast<int>(RenderPass::Main)].renderPass,
      .attachmentCount = static_cast<uint32_t>(attachments.size()),
      .pAttachments = attachments.data(),
      .width = m_swapchainExtent.width,
      .height = m_swapchainExtent.height,
      .layers = 1
    };

    VK_CHECK(vkCreateFramebuffer(m_device, &framebufferInfo, nullptr, &m_swapchainFramebuffers[i]),
      "Failed to create framebuffer");
  }

  m_shadowMapFramebuffers.resize(NUM_SHADOW_MAPS);

  for (size_t cascade = 0; cascade < NUM_SHADOW_MAPS; ++cascade) {
    auto attachment = m_resources->getShadowMap().vkImageViews()[1 + cascade];

    VkFramebufferCreateInfo framebufferInfo{
      .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .renderPass = m_renderPasses[static_cast<int>(RenderPass::Shadow0)].renderPass,
      .attachmentCount = 1,
      .pAttachments = &attachment,
      .width = SHADOW_MAP_W,
      .height = SHADOW_MAP_H,
      .layers = 1
    };

    VK_CHECK(vkCreateFramebuffer(m_device, &framebufferInfo, nullptr,
      &m_shadowMapFramebuffers[cascade]), "Failed to create framebuffer");
  }
}

void RendererImpl::createRenderPasses()
{
  DBG_TRACE(m_logger);

  createShadowRenderPass();
  createMainRenderPass();
  createOverlayRenderPass();
}

void RendererImpl::createShadowRenderPass()
{
  DBG_TRACE(m_logger);

  auto depthFormat = findDepthFormat(m_physicalDevice);

  VkAttachmentDescription shadowMapAttachment{
    .flags = 0,
    .format = depthFormat,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
    .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
  };

  VkAttachmentReference shadowMapAttachmentRef{
    .attachment = 0,
    .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
  };

  VkSubpassDescription subpass{
    .flags = 0,
    .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
    .inputAttachmentCount = 0,
    .pInputAttachments = nullptr,
    .colorAttachmentCount = 0,
    .pColorAttachments = nullptr,
    .pResolveAttachments = nullptr,
    .pDepthStencilAttachment = &shadowMapAttachmentRef,
    .preserveAttachmentCount = 0,
    .pPreserveAttachments = nullptr,
  };

  VkRenderPassCreateInfo renderPassInfo{
    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .attachmentCount = 1,
    .pAttachments = &shadowMapAttachment,
    .subpassCount = 1,
    .pSubpasses = &subpass,
    .dependencyCount = 0,
    .pDependencies = nullptr
  };

  VkRenderPass renderPass;

  VK_CHECK(vkCreateRenderPass(m_device, &renderPassInfo, nullptr, &renderPass),
    "Failed to create render pass");

  // We're just using 1 subpass, so these are identical

  m_renderPasses[static_cast<int>(RenderPass::Shadow0)] = {
    .renderPass = renderPass,
    .subpass = 0
  };
  m_renderPasses[static_cast<int>(RenderPass::Shadow1)] = {
    .renderPass = renderPass,
    .subpass = 0
  };
  m_renderPasses[static_cast<int>(RenderPass::Shadow2)] = {
    .renderPass = renderPass,
    .subpass = 0
  };
}

void RendererImpl::createMainRenderPass()
{
  DBG_TRACE(m_logger);

  const uint32_t colourAttachmentRefNum = 0;
  const uint32_t depthAttachmentRefNum = 1;

  auto depthFormat = findDepthFormat(m_physicalDevice);

  VkAttachmentDescription colourAttachment{
    .flags = 0,
    .format = m_swapchainImageFormat,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
    .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
  };

  VkAttachmentReference colourAttachmentRef{
    .attachment = colourAttachmentRefNum,
    .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
  };

  VkAttachmentDescription depthAttachment{
    .flags = 0,
    .format = depthFormat,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
    .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
  };

  VkAttachmentReference depthAttachmentRef{
    .attachment = depthAttachmentRefNum,
    .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
  };

  std::array<VkAttachmentDescription, 2> attachments = {
    colourAttachment,
    depthAttachment
  };

  VkSubpassDescription subpass{
    .flags = 0,
    .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
    .inputAttachmentCount = 0,
    .pInputAttachments = nullptr,
    .colorAttachmentCount = 1,
    .pColorAttachments = &colourAttachmentRef,
    .pResolveAttachments = nullptr,
    .pDepthStencilAttachment = &depthAttachmentRef,
    .preserveAttachmentCount = 0,
    .pPreserveAttachments = nullptr,
  };

  VkRenderPassCreateInfo renderPassInfo{
    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .attachmentCount = static_cast<uint32_t>(attachments.size()),
    .pAttachments = attachments.data(),
    .subpassCount = 1,
    .pSubpasses = &subpass,
    .dependencyCount = 0,
    .pDependencies = nullptr
  };

  VkRenderPass renderPass;

  VK_CHECK(vkCreateRenderPass(m_device, &renderPassInfo, nullptr, &renderPass),
    "Failed to create render pass");

  m_renderPasses[static_cast<int>(RenderPass::Main)] = {
    .renderPass = renderPass,
    .subpass = 0
  };
}

void RendererImpl::createOverlayRenderPass()
{
  DBG_TRACE(m_logger);

  // TODO: Can we remove attachments without breaking compatibility with frame buffers?
  // Can we render overlays in the main pass?

  const uint32_t colourAttachmentRefNum = 0;
  const uint32_t depthAttachmentRefNum = 1;

  auto depthFormat = findDepthFormat(m_physicalDevice);

  VkAttachmentDescription colourAttachment{
    .flags = 0,
    .format = m_swapchainImageFormat,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
    .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
  };

  VkAttachmentReference colourAttachmentRef{
    .attachment = colourAttachmentRefNum,
    .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
  };

  VkAttachmentDescription depthAttachment{
    .flags = 0,
    .format = depthFormat,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
    .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
  };

  VkAttachmentReference depthAttachmentRef{
    .attachment = depthAttachmentRefNum,
    .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
  };

  std::array<VkAttachmentDescription, 2> attachments = {
    colourAttachment,
    depthAttachment
  };

  VkSubpassDescription subpass{
    .flags = 0,
    .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
    .inputAttachmentCount = 0,
    .pInputAttachments = nullptr,
    .colorAttachmentCount = 1,
    .pColorAttachments = &colourAttachmentRef,
    .pResolveAttachments = nullptr,
    .pDepthStencilAttachment = &depthAttachmentRef,
    .preserveAttachmentCount = 0,
    .pPreserveAttachments = nullptr,
  };

  VkRenderPassCreateInfo renderPassInfo{
    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .attachmentCount = static_cast<uint32_t>(attachments.size()),
    .pAttachments = attachments.data(),
    .subpassCount = 1,
    .pSubpasses = &subpass,
    .dependencyCount = 0,
    .pDependencies = nullptr
  };

  VkRenderPass renderPass;

  VK_CHECK(vkCreateRenderPass(m_device, &renderPassInfo, nullptr, &renderPass),
    "Failed to create render pass");

  m_renderPasses[static_cast<int>(RenderPass::Overlay)] = {
    .renderPass = renderPass,
    .subpass = 0
  };
}

void RendererImpl::createSwapChain()
{
  DBG_TRACE(m_logger);

  auto swapchainSupport = querySwapChainSupport(m_physicalDevice);
  auto extent = chooseSwapChainExtent(swapchainSupport.capabilities);
  createSwapChain(extent);
}

void RendererImpl::createSwapChain(VkExtent2D extent)
{
  DBG_TRACE(m_logger);

  m_logger.info(STR("Creating swapchain with extent " << extent.width << ", " << extent.height));

  auto swapchainSupport = querySwapChainSupport(m_physicalDevice);
  auto surfaceFormat = chooseSwapChainSurfaceFormat(swapchainSupport.formats);
  auto presentMode = chooseSwapChainPresentMode(swapchainSupport.presentModes);

  uint32_t minImageCount = swapchainSupport.capabilities.minImageCount + 1;
  if (swapchainSupport.capabilities.maxImageCount != 0) {
    minImageCount = std::min(minImageCount, swapchainSupport.capabilities.maxImageCount);
  }

  m_viewDimensions = {
    static_cast<int>(extent.width - m_margins.left - m_margins.right),
    static_cast<int>(extent.height - m_margins.top - m_margins.bottom)
  };

  m_logger.info(STR("Surface capabilities currentTransform = "
    << swapchainSupport.capabilities.currentTransform));

  // TODO: Support 270 rotation
  m_viewportRotation = 0;
  if (swapchainSupport.capabilities.currentTransform & VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR) {
    m_viewportRotation = degreesToRadians(90.f);
    std::swap(extent.width, extent.height);
  }
  else if (swapchainSupport.capabilities.currentTransform
    & VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) {

    EXCEPTION("Unsupported surface transform");
  }

  VkSwapchainCreateInfoKHR createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  createInfo.surface = m_surface;
  createInfo.minImageCount = minImageCount;
  createInfo.imageFormat = surfaceFormat.format;
  createInfo.imageColorSpace = surfaceFormat.colorSpace;
  createInfo.imageExtent = extent;
  createInfo.imageArrayLayers = 1;
  createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

  uint32_t queueFamilyIndices[] = {
    m_queueFamilyIndices.graphicsFamily.value(),
    m_queueFamilyIndices.presentFamily.value()
  };
  if (m_queueFamilyIndices.graphicsFamily == m_queueFamilyIndices.presentFamily) {
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  }
  else {
    createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
    createInfo.queueFamilyIndexCount = 2;
    createInfo.pQueueFamilyIndices = queueFamilyIndices;
  }

  createInfo.preTransform = swapchainSupport.capabilities.currentTransform;
  createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  createInfo.presentMode = presentMode;
  createInfo.clipped = VK_TRUE;
  createInfo.oldSwapchain = VK_NULL_HANDLE;// m_swapchain;

  VK_CHECK(vkCreateSwapchainKHR(m_device, &createInfo, nullptr, &m_swapchain),
    "Failed to create swap chain");

  uint32_t imageCount;
  VK_CHECK(vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageCount, nullptr),
    "Failed to retrieve swap chain images");

  m_swapchainImages.resize(imageCount);
  VK_CHECK(vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageCount, m_swapchainImages.data()),
    "Failed to retrieve swap chain images");

  m_swapchainImageFormat = surfaceFormat.format;
  m_swapchainExtent = extent;
}

void RendererImpl::cleanupSwapChain()
{
  DBG_TRACE(m_logger);

  for (auto framebuffer : m_swapchainFramebuffers) {
    vkDestroyFramebuffer(m_device, framebuffer, nullptr);
  }
  for (auto framebuffer : m_shadowMapFramebuffers) {
    vkDestroyFramebuffer(m_device, framebuffer, nullptr);
  }
  for (auto imageView : m_swapchainImageViews) {
    vkDestroyImageView(m_device, imageView, nullptr);
  }
  vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
}

void RendererImpl::recreateSwapChain(bool recreateSurface)
{
  DBG_TRACE(m_logger);

  VK_CHECK(vkDeviceWaitIdle(m_device), "Error waiting for device to be idle");

  int width = 0;
  int height = 0;
  m_window.getFrameBufferSize(width, height);

  VkExtent2D extent{
    .width = static_cast<uint32_t>(width),
    .height = static_cast<uint32_t>(height)
  };

  cleanupSwapChain();
  if (recreateSurface) {
    vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
    m_surface = m_window.createSurface(m_instance, m_physicalDevice);
  }
  createSwapChain(extent);
  createImageViews();
  createDepthResources();
  createFramebuffers();

  for (auto& i : m_pipelines) {
    if (i.first.renderPass == RenderPass::Main || i.first.renderPass == RenderPass::Overlay) {
      i.second->onViewportResize(m_swapchainExtent);
    }
  }
}

SwapChainSupportDetails RendererImpl::querySwapChainSupport(VkPhysicalDevice device) const
{
  assert(m_surface != VK_NULL_HANDLE);

  SwapChainSupportDetails details;

  VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, m_surface, &details.capabilities),
    "Failed to retrieve physical device surface capabilities");

  uint32_t formatCount = 0;
  VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(device, m_surface, &formatCount, nullptr),
    "Failed to retrieve physical device surface formats");

  details.formats.resize(formatCount);
  VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(device, m_surface, &formatCount,
    details.formats.data()), "Failed to retrieve physical device surface formats");

  uint32_t presentModeCount = 0;
  VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(device, m_surface, &presentModeCount, nullptr),
    "Failed to retrieve physical device surface present modes");

  details.presentModes.resize(presentModeCount);
  VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(device, m_surface, &presentModeCount,
    details.presentModes.data()), "Failed to retrieve physical device surface present modes");

  return details;
}

QueueFamilyIndices RendererImpl::findQueueFamilies(VkPhysicalDevice device) const
{
  assert(m_surface != VK_NULL_HANDLE);

  QueueFamilyIndices indices;

  uint32_t queueFamilyCount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, nullptr);

  m_logger.debug(STR("Queue family count: " << queueFamilyCount));

  std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
  vkGetPhysicalDeviceQueueFamilyProperties(device, &queueFamilyCount, queueFamilies.data());

  for (uint32_t i = 0; i < queueFamilies.size(); ++i) {
    if (!indices.graphicsFamily.has_value()) {
      if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
        indices.graphicsFamily = i;

        indices.transferFamily = i; // TODO
      }
    }

    //if (!indices.transferFamily.has_value()) {
      // TODO: Check for lack of graphics bit, indicating dedicated transfer queue family?
    //  if (queueFamilies[i].queueFlags & VK_QUEUE_TRANSFER_BIT) {
    //    indices.transferFamily = i;
    //  }
    //}

    if (!indices.computeFamily.has_value()) {
      if (queueFamilies[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
        indices.computeFamily = i;
      }
    }

    if (!indices.presentFamily.has_value()) {
      VkBool32 presentSupport = false;

      VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(device, i, m_surface, &presentSupport),
        "Failed to check present support for device");

      if (presentSupport) {
        indices.presentFamily = i;
      }
    }

    if (indices.isComplete()) {
      break;
    }
  }

  return indices;
}

std::vector<const char*> RendererImpl::getRequiredExtensions() const
{
  std::vector<const char*> extensions{
    VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME
  };

#if defined(PLATFORM_OSX)
  extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
#endif
  auto windowExtensions = m_window.getRequiredExtensions();
  extensions.insert(extensions.end(), windowExtensions.begin(), windowExtensions.end());

#ifdef USE_VALIDATION_LAYERS
  extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
#endif

  return extensions;
}

bool RendererImpl::checkDeviceExtensionSupport(VkPhysicalDevice device) const
{
  uint32_t count;
  VK_CHECK(vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr),
    "Failed to enumerate device extensions");

  std::vector<VkExtensionProperties> available(count);

  VK_CHECK(vkEnumerateDeviceExtensionProperties(device, nullptr, &count, available.data()),
    "Failed to enumerate device extensions");

  for (auto extension : DeviceExtensions) {
    auto fnMatches = [=](const VkExtensionProperties& p) {
      return strcmp(extension, p.extensionName) == 0;
    };
    if (std::find_if(available.begin(), available.end(), fnMatches) == available.end()) {
      return false;
    }
  }
  return true;
}

bool RendererImpl::isPhysicalDeviceSuitable(VkPhysicalDevice device) const
{
  // On some platforms (e.g. Raspberry Pi 5), we create the physical device before the surface,
  // so m_surface is unset at this point
  if (m_surface == VK_NULL_HANDLE) {
    return true;
  }

  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(device, &props);

  bool extensionsSupported = checkDeviceExtensionSupport(device);

  if (!extensionsSupported) {
    m_logger.warn("Extensions not supported");
    return false;
  }

  auto indices = findQueueFamilies(device);

  auto swapchainSupport = querySwapChainSupport(device);
  bool swapchainAdequate = !swapchainSupport.formats.empty() &&
    !swapchainSupport.presentModes.empty();

  VkPhysicalDeviceFeatures supportedFeatures;
  vkGetPhysicalDeviceFeatures(device, &supportedFeatures);

  return swapchainAdequate && indices.isComplete() && supportedFeatures.samplerAnisotropy;
}

void RendererImpl::createLogicalDevice()
{
  DBG_TRACE(m_logger);

  m_queueFamilyIndices = findQueueFamilies(m_physicalDevice);

  std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
  std::set<uint32_t> uniqueQueueFamilies = {
    m_queueFamilyIndices.graphicsFamily.value(),
    m_queueFamilyIndices.presentFamily.value(),
    m_queueFamilyIndices.transferFamily.value(),
    m_queueFamilyIndices.computeFamily.value()
  };

  for (uint32_t queueFamily : uniqueQueueFamilies) {
    VkDeviceQueueCreateInfo queueCreateInfo{};

    queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueCreateInfo.queueFamilyIndex = queueFamily;
    queueCreateInfo.queueCount = 1;
    float queuePriority = 1;
    queueCreateInfo.pQueuePriorities = &queuePriority;

    queueCreateInfos.push_back(queueCreateInfo);
  }

  VkPhysicalDeviceFeatures2 deviceFeatures2{};
  deviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  deviceFeatures2.pNext = nullptr;
  deviceFeatures2.features.samplerAnisotropy = VK_TRUE;

  VkDeviceCreateInfo createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  createInfo.pNext = &deviceFeatures2;
  createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
  createInfo.pQueueCreateInfos = queueCreateInfos.data();
  createInfo.pEnabledFeatures = nullptr;
  createInfo.enabledExtensionCount = static_cast<uint32_t>(DeviceExtensions.size());
  createInfo.ppEnabledExtensionNames = DeviceExtensions.data();

#ifndef USE_VALIDATION_LAYERS
  createInfo.enabledLayerCount = 0;
#else
  createInfo.enabledLayerCount = static_cast<uint32_t>(ValidationLayers.size());
  createInfo.ppEnabledLayerNames = ValidationLayers.data();
#endif

  VK_CHECK(vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device),
    "Failed to create logical device");

  vkGetDeviceQueue(m_device, m_queueFamilyIndices.graphicsFamily.value(), 0, &m_graphicsQueue);
  vkGetDeviceQueue(m_device, m_queueFamilyIndices.presentFamily.value(), 0, &m_presentQueue);
  vkGetDeviceQueue(m_device, m_queueFamilyIndices.transferFamily.value(), 0, &m_transferQueue);
  vkGetDeviceQueue(m_device, m_queueFamilyIndices.computeFamily.value(), 0, &m_computeQueue);

  DBG_LOG(m_logger, STR("Graphics queue: " << m_graphicsQueue));
  DBG_LOG(m_logger, STR("Present queue: " << m_presentQueue));
  DBG_LOG(m_logger, STR("Compute queue: " << m_computeQueue));
  DBG_LOG(m_logger, STR("Transfer queue: " << m_transferQueue));
}

void RendererImpl::createImageViews()
{
  DBG_TRACE(m_logger);

  m_swapchainImageViews.resize(m_swapchainImages.size());

  for (size_t i = 0; i < m_swapchainImages.size(); ++i) {
    m_swapchainImageViews[i] = createImageView(m_device, m_swapchainImages[i],
      m_swapchainImageFormat, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, 1);
  }
}

void RendererImpl::createCommandPools()
{
  DBG_TRACE(m_logger);

  VkCommandPoolCreateInfo poolInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
    .pNext = nullptr,
    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    .queueFamilyIndex = m_queueFamilyIndices.graphicsFamily.value()
  };

  VK_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool),
    "Failed to create command pool");

  poolInfo = VkCommandPoolCreateInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
    .pNext = nullptr,
    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    .queueFamilyIndex = m_queueFamilyIndices.computeFamily.value()
  };

  VK_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_computeCommandPool),
    "Failed to create command pool");
}

VkCommandPool RendererImpl::createResourceThreadCommandPool()
{
  DBG_TRACE(m_logger);

  VkCommandPoolCreateInfo poolInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
    .pNext = nullptr,
    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    .queueFamilyIndex = m_queueFamilyIndices.graphicsFamily.value() // TODO: Transfer family?
  };

  VkCommandPool pool;

  VK_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &pool),
    "Failed to create command pool");

  return pool;
}

GraphicsPipeline& RendererImpl::choosePipeline(RenderPass renderPass, const RenderNode& node)
{
  auto key = getPipelineKey(renderPass, node.meshFeatures, node.materialFeatures);
  auto i = m_pipelines.find(key);
  if (i == m_pipelines.end()) {
    EXCEPTION("No shader has been compiled for this combination of pass/mesh/material features: "
      << "[ RenderPass: " << renderPass << ", Mesh: (" << node.meshFeatures.vertexLayout << ") "
      << node.meshFeatures.flags.to_string() << ", Material: "
      << node.materialFeatures.flags.to_string() << " ]");
  }
  return *i->second;
}

void RendererImpl::recordCommandBuffer(RenderPass renderPass, const RenderGraph& renderGraph,
  const std::vector<VkRect2D>& scissors, VkCommandBuffer commandBuffer, uint32_t shadowMapCascade)
{
  DBG_TRACE(m_logger);

  uint32_t scissorId = std::numeric_limits<uint32_t>::max();
  GraphicsPipeline* prevPipeline = nullptr;
  BindState bindState{};

  //m_logger.info(STR("Drawing " << renderGraph.size()));

  for (auto& node : renderGraph) {
    switch (node->type) {
      case RenderNodeType::DefaultModel: {
        auto& modelNode = dynamic_cast<const DefaultModelNode&>(*node);
        if (modelNode.jointTransforms.has_value()) {
          auto& joints = modelNode.jointTransforms.value();
          m_resources->updateJointTransforms(modelNode.mesh, joints, m_currentFrame);
        }
        break;
      }
      case RenderNodeType::InstancedModel: {
        auto& instancedNode = dynamic_cast<const InstancedModelNode&>(*node);
        m_resources->updateMeshInstances(instancedNode.mesh, instancedNode.instances,
          m_currentFrame);
        break;
      }
      default: break;
    }

    auto& pipeline = choosePipeline(renderPass, *node);

    if (node->scissorId != scissorId || &pipeline != prevPipeline) {
      scissorId = node->scissorId;
      auto margins = m_viewportRotation != 0 ? rotateMargins(m_margins) : m_margins;

      auto rect = m_viewportRotation != 0 ? rotateRect(scissors[scissorId]) : scissors[scissorId];
      rect.offset.x += margins.left;
      rect.offset.y += margins.top;

      //VkRect2D rect{
      //  .offset{},
      //  .extent = m_swapchainExtent
      //};

      // TODO: Rethink this
      if (renderPass == RenderPass::Main || renderPass == RenderPass::Overlay) {
        vkCmdSetScissor(commandBuffer, 0, 1, &rect);
      }
      prevPipeline = &pipeline;
    }

    pipeline.recordCommandBuffer(commandBuffer, *node, bindState, m_currentFrame, m_frameNumber,
      shadowMapCascade);
  }
}

void RendererImpl::doShadowPass(VkCommandBuffer commandBuffer, uint32_t cascade)
{
  DBG_TRACE(m_logger);

  VkImageMemoryBarrier barrier1{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = 0,
    .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .image = m_resources->getShadowMap().vkImage(),
    .subresourceRange = VkImageSubresourceRange{
      .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
      .baseMipLevel = 0,
      .levelCount = 1,
      .baseArrayLayer = cascade,
      .layerCount = 1
    }
  };

  vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier1);

  VkClearValue clearValues{};
  clearValues.depthStencil = { 1.0f, 0 };

  VkRenderPassBeginInfo renderPassInfo{
    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
    .pNext = nullptr,
    .renderPass = m_renderPasses[static_cast<int>(RenderPass::Shadow0)].renderPass,
    .framebuffer = m_shadowMapFramebuffers[cascade],
    .renderArea = VkRect2D{
      .offset = { 0, 0 },
      .extent = {
        .width = SHADOW_MAP_W,
        .height = SHADOW_MAP_H
      }
    },
    .clearValueCount = 1,
    .pClearValues = &clearValues
  };

  vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

  auto& frameState = m_frameStates.getReadable();
  auto& renderPassState = frameState.renderPasses[static_cast<int>(shadowPass(cascade))];
  const auto& renderGraph = renderPassState.graph;

  recordCommandBuffer(shadowPass(cascade), renderGraph, frameState.scissors, commandBuffer,
    cascade);

  vkCmdEndRenderPass(commandBuffer);

  VkImageMemoryBarrier barrier2{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .image = m_resources->getShadowMap().vkImage(),
    .subresourceRange = VkImageSubresourceRange{
      .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
      .baseMipLevel = 0,
      .levelCount = 1,
      .baseArrayLayer = cascade,
      .layerCount = 1
    }
  };

  vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier2);
}

void RendererImpl::doMainPass(VkCommandBuffer commandBuffer)
{
  DBG_TRACE(m_logger);

  auto& frameState = m_frameStates.getReadable();
  auto& colour = frameState.clearColour;

  VkImageMemoryBarrier barrier1{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = 0,
    .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .image = m_swapchainImages[m_imageIndex],
    .subresourceRange = VkImageSubresourceRange{
      .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
      .baseMipLevel = 0,
      .levelCount = 1,
      .baseArrayLayer = 0,
      .layerCount = 1
    }
  };

  vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier1);

  std::array<VkClearValue, 2> clearValues{};
  // Colour attachment
  clearValues[0].color = VkClearColorValue{
    .float32 = { colour[0], colour[1], colour[2],colour[3]
  }};
  // Depth attachment
  clearValues[1].depthStencil = { 1.0f, 0 };

  VkRenderPassBeginInfo renderPassInfo{
    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
    .pNext = nullptr,
    .renderPass = m_renderPasses[static_cast<int>(RenderPass::Main)].renderPass,
    .framebuffer = m_swapchainFramebuffers[m_imageIndex],
    .renderArea = VkRect2D{
      .offset = { 0, 0 },
      .extent = m_swapchainExtent
    },
    .clearValueCount = clearValues.size(),
    .pClearValues = clearValues.data()
  };

  vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

  auto& renderPassState = frameState.renderPasses[static_cast<int>(RenderPass::Main)];
  const auto& renderGraph = renderPassState.graph;

  recordCommandBuffer(RenderPass::Main, renderGraph, frameState.scissors, commandBuffer, 0);

  vkCmdEndRenderPass(commandBuffer);
}

void RendererImpl::doOverlayPass(VkCommandBuffer commandBuffer)
{
  DBG_TRACE(m_logger);

  auto& frameState = m_frameStates.getReadable();
  auto& colour = frameState.clearColour;

  std::array<VkClearValue, 2> clearValues{};
  // Colour attachment
  clearValues[0].color = VkClearColorValue{
    .float32 = { colour[0], colour[1], colour[2], colour[3]
  }};
  // Depth attachment
  clearValues[1].depthStencil = { 1.0f, 0 };

  VkRenderPassBeginInfo renderPassInfo{
    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
    .pNext = nullptr,
    .renderPass = m_renderPasses[static_cast<int>(RenderPass::Overlay)].renderPass,
    .framebuffer = m_swapchainFramebuffers[m_imageIndex],
    .renderArea = VkRect2D{
      .offset = { 0, 0 },
      .extent = m_swapchainExtent
    },
    .clearValueCount = clearValues.size(),
    .pClearValues = clearValues.data()
  };

  vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

  auto& renderPassState = frameState.renderPasses[static_cast<int>(RenderPass::Overlay)];
  const auto& renderGraph = renderPassState.graph;

  recordCommandBuffer(RenderPass::Overlay, renderGraph, frameState.scissors, commandBuffer, 0);

  vkCmdEndRenderPass(commandBuffer);
}

void RendererImpl::doSsrPass(VkCommandBuffer /*commandBuffer*/)
{
  DBG_TRACE(m_logger);

  // TODO
}

void RendererImpl::createCommandBuffers()
{
  DBG_TRACE(m_logger);

  VkCommandBufferAllocateInfo allocInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .pNext = nullptr,
    .commandPool = m_commandPool,
    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
    .commandBufferCount = static_cast<uint32_t>(m_commandBuffers.size())
  };

  VK_CHECK(vkAllocateCommandBuffers(m_device, &allocInfo, m_commandBuffers.data()),
    "Failed to allocate command buffers");

  allocInfo = VkCommandBufferAllocateInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .pNext = nullptr,
    .commandPool = m_computeCommandPool,
    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
    .commandBufferCount = static_cast<uint32_t>(m_computeCommandBuffers.size())
  };

  VK_CHECK(vkAllocateCommandBuffers(m_device, &allocInfo, m_computeCommandBuffers.data()),
    "Failed to allocate compute command buffers");
}

void RendererImpl::addTexture(ResourceId id, TexturePtr texture, bool genMipmaps)
{
  DBG_TRACE(m_logger);

  m_resources->addTexture(id, std::move(texture), genMipmaps);
}

void RendererImpl::addNormalMap(ResourceId id, TexturePtr texture, bool genMipmaps)
{
  DBG_TRACE(m_logger);

  m_resources->addNormalMap(id, std::move(texture), genMipmaps);
}

void RendererImpl::addCubeMap(ResourceId id, std::array<TexturePtr, 6>&& textures)
{
  DBG_TRACE(m_logger);

  m_resources->addCubeMap(id, std::move(textures));
}

void RendererImpl::addVideoSurface(ResourceId id, Vec2u resolution)
{
  DBG_TRACE(m_logger);

  m_resources->addVideoSurface(id, resolution);
}

void RendererImpl::removeVideoSurface(ResourceId id)
{
  DBG_TRACE(m_logger);

  m_resources->removeVideoSurface(id);
}

void RendererImpl::writeVideoSurface(ResourceId id, const VideoFrame& frame)
{
  m_resources->writeVideoSurface(id, frame);
}

void RendererImpl::addMaterial(ResourceId id, MaterialPtr material)
{
  DBG_TRACE(m_logger);

  m_resources->addMaterial(id, std::move(material));
}

void RendererImpl::addMesh(ResourceId id, MeshPtr mesh)
{
  DBG_TRACE(m_logger);

  m_resources->addMesh(id, std::move(mesh));
}

const Mesh& RendererImpl::getMesh(ResourceId id) const
{
  return m_resources->getMesh(id);
}

void RendererImpl::removeMesh(ResourceId id)
{
  DBG_TRACE(m_logger);

  m_resources->removeMesh(id);
}

void RendererImpl::removeTexture(ResourceId id)
{
  DBG_TRACE(m_logger);

  m_resources->removeTexture(id);
}

void RendererImpl::removeCubeMap(ResourceId id)
{
  DBG_TRACE(m_logger);

  m_resources->removeCubeMap(id);
}

void RendererImpl::removeMaterial(ResourceId id)
{
  DBG_TRACE(m_logger);

  m_resources->removeMaterial(id);
}

void RendererImpl::createSyncObjects()
{
  DBG_TRACE(m_logger);

  m_renderFinishedSemaphores.resize(m_swapchainImages.size());

  VkSemaphoreCreateInfo semaphoreInfo{};
  semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

  VkFenceCreateInfo fenceInfo{};
  fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
    VK_CHECK(vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &m_imageAvailableSemaphores[i]),
      "Failed to create semaphore");
    VK_CHECK(vkCreateFence(m_device, &fenceInfo, nullptr, &m_inFlightFences[i]),
      "Failed to create fence");
  }

  for (size_t i = 0; i < m_swapchainImages.size(); ++i) {
    VK_CHECK(vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &m_renderFinishedSemaphores[i]),
      "Failed to create semaphore");
  }

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
    VK_CHECK(vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &m_computeFinishedSemaphores[i]),
      "Failed to create semaphore");
    VK_CHECK(vkCreateFence(m_device, &fenceInfo, nullptr, &m_computeInFlightFences[i]),
      "Failed to create fence");
  }
}

void RendererImpl::createDepthResources()
{
  DBG_TRACE(m_logger);

  m_depthImage = m_bufferManager->createDepthAttachment(m_swapchainExtent);
}

void RendererImpl::pickPhysicalDevice()
{
  uint32_t deviceCount = 0;
  VK_CHECK(vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr),
    "Failed to enumerate physical devices");

  if (deviceCount == 0) {
    EXCEPTION("No physical devices found");
  }

  DBG_LOG(m_logger, STR("Found " << deviceCount << " devices"));

  std::vector<VkPhysicalDevice> devices(deviceCount);
  VK_CHECK(vkEnumeratePhysicalDevices(m_instance, &deviceCount, devices.data()),
    "Failed to enumerate physical devices");

  VkPhysicalDeviceProperties props;

  const std::map<int, size_t> deviceTypePriority{
    { VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, 0 },
    { VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, 1 },
    { VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, 2 },
    { VK_PHYSICAL_DEVICE_TYPE_CPU, 3 },
    { VK_PHYSICAL_DEVICE_TYPE_OTHER, 4}
  };

  // (priority, device index)
  std::set<std::pair<size_t, size_t>> sortedDevices;

  for (size_t i = 0; i < deviceCount; ++i) {
    vkGetPhysicalDeviceProperties(devices[i], &props);

    DBG_LOG(m_logger, STR("Device: " << props.deviceName));
    DBG_LOG(m_logger, STR("Type: " << props.deviceType));
    DBG_LOG(m_logger, STR("  Vulkan version: "
      << VK_API_VERSION_MAJOR(props.apiVersion) << "." << VK_API_VERSION_MINOR(props.apiVersion)));

    DBG_LOG(m_logger, "Physical device limits");
    DBG_LOG(m_logger, STR("  maxComputeWorkGroupSize: "
      << props.limits.maxComputeWorkGroupSize[0] << ", "
      << props.limits.maxComputeWorkGroupSize[1] << ", "
      << props.limits.maxComputeWorkGroupSize[2]));
    DBG_LOG(m_logger, STR("  maxComputeWorkGroupCount: "
      << props.limits.maxComputeWorkGroupCount[0] << ", "
      << props.limits.maxComputeWorkGroupCount[1] << ", "
      << props.limits.maxComputeWorkGroupCount[2]));
    DBG_LOG(m_logger, STR("  maxComputeWorkGroupInvocations: "
      << props.limits.maxComputeWorkGroupInvocations));

    MAP_GET(iPriority, deviceTypePriority, props.deviceType);
    size_t priority = iPriority->second;
    sortedDevices.insert(std::make_pair(priority, i));
  }

  assert(!sortedDevices.empty());
  int index = -1;
  for (auto& dev : sortedDevices) {
    if (isPhysicalDeviceSuitable(devices[dev.second])) {
      index = static_cast<int>(dev.second);
      break;
    }
  }
  if (index == -1) {
    EXCEPTION("No suitable physical device found");
  }

  vkGetPhysicalDeviceProperties(devices[index], &props);

  DBG_LOG(m_logger, STR("Selecting " << props.deviceName));
  m_deviceLimits = props.limits;

  m_physicalDevice = devices[index];
}

void RendererImpl::createInstance()
{
  DBG_TRACE(m_logger);

#ifdef USE_VALIDATION_LAYERS
  checkValidationLayerSupport();
#endif

  VkApplicationInfo appInfo{
    .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
    .pNext = nullptr,
    .pApplicationName = "Lithic3D Application", // TODO
    .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
    .pEngineName = "Lithic3D",
    .engineVersion = VK_MAKE_VERSION(getVersionMajor(), getVersionMinor(), 0),
    .apiVersion = VK_API_VERSION_1_1
  };

  VkInstanceCreateInfo createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  createInfo.pApplicationInfo = &appInfo;
#ifdef PLATFORM_OSX
  createInfo.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
#ifndef USE_VALIDATION_LAYERS
  createInfo.enabledLayerCount = 0;
  createInfo.pNext = nullptr;
#else
  createInfo.enabledLayerCount = static_cast<uint32_t>(ValidationLayers.size());
  createInfo.ppEnabledLayerNames = ValidationLayers.data();

  auto debugMessengerInfo = getDebugMessengerCreateInfo();
  createInfo.pNext = &debugMessengerInfo;
#endif

  auto extensions = getRequiredExtensions();

  createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
  createInfo.ppEnabledExtensionNames = extensions.data();

  VK_CHECK(vkCreateInstance(&createInfo, nullptr, &m_instance), "Failed to create instance");
}

#ifdef USE_VALIDATION_LAYERS
VKAPI_ATTR VkBool32 VKAPI_CALL RendererImpl::debugCallback(
  VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
  const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
{
  std::cerr << "Validation layer: " << data->pMessage << std::endl;

  return VK_FALSE;
}

void RendererImpl::checkValidationLayerSupport() const
{
  uint32_t layerCount;
  VK_CHECK(vkEnumerateInstanceLayerProperties(&layerCount, nullptr),
    "Failed to enumerate instance layer properties");

  std::vector<VkLayerProperties> available(layerCount);
  VK_CHECK(vkEnumerateInstanceLayerProperties(&layerCount, available.data()),
    "Failed to enumerate instance layer properties");

  for (auto layer : ValidationLayers) {
    auto fnMatches = [=](const VkLayerProperties& p) {
      return strcmp(layer, p.layerName) == 0;
    };
    if (std::find_if(available.begin(), available.end(), fnMatches) == available.end()) {
      EXCEPTION("Validation layer '" << layer << "' not supported");
    }
  }
}

VkDebugUtilsMessengerCreateInfoEXT RendererImpl::getDebugMessengerCreateInfo() const
{
  return VkDebugUtilsMessengerCreateInfoEXT{
    .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
    .pNext = nullptr,
    .flags = 0,
    .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT
      | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT
      | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
    .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
      | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
      | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
    .pfnUserCallback = debugCallback,
    .pUserData = nullptr
  };
}

void RendererImpl::setupDebugMessenger()
{
  DBG_TRACE(m_logger);

  auto createInfo = getDebugMessengerCreateInfo();

  auto func = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
    vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
  if (func == nullptr) {
    EXCEPTION("Error getting pointer to vkCreateDebugUtilsMessengerEXT()");
  }
  VK_CHECK(func(m_instance, &createInfo, nullptr, &m_debugMessenger),
    "Error setting up debug messenger");
}

void RendererImpl::destroyDebugMessenger()
{
  DBG_TRACE(m_logger);

  auto func = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
    vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
  func(m_instance, m_debugMessenger, nullptr);
}
#endif

RendererImpl::~RendererImpl()
{
  DBG_TRACE(m_logger);

  m_running = false;

  m_renderThread.waitAll();

  vkDeviceWaitIdle(m_device);

  m_resources.reset();
  m_resourceManager.waitAll();

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
    vkDestroySemaphore(m_device, m_imageAvailableSemaphores[i], nullptr);
    vkDestroyFence(m_device, m_inFlightFences[i], nullptr);

    vkDestroySemaphore(m_device, m_computeFinishedSemaphores[i], nullptr);
    vkDestroyFence(m_device, m_computeInFlightFences[i], nullptr);
  }
  for (size_t i = 0; i < m_renderFinishedSemaphores.size(); ++i) {
    vkDestroySemaphore(m_device, m_renderFinishedSemaphores[i], nullptr);
  }
  vkDestroyCommandPool(m_device, m_commandPool, nullptr);
  vkDestroyCommandPool(m_device, m_computeCommandPool, nullptr);
  m_pipelines.clear();
  m_computePipeline.reset();
  VkRenderPass prevRp = VK_NULL_HANDLE;
  for (auto& renderPass : m_renderPasses) {
    if (renderPass.renderPass != VK_NULL_HANDLE && renderPass.renderPass != prevRp) {
      vkDestroyRenderPass(m_device, renderPass.renderPass, nullptr);
      prevRp = renderPass.renderPass;
    }
  }
  cleanupSwapChain();
  m_depthImage.reset();
  m_bufferManager.reset();
#ifdef USE_VALIDATION_LAYERS
  destroyDebugMessenger();
#endif
  vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
  vkDestroyDevice(m_device, nullptr);
  vkDestroyInstance(m_instance, nullptr);
}

void RendererImpl::dbg_printMemUsageInfo(std::ostream& stream) const
{
  m_bufferManager->dbg_printMemUsageInfo(stream);
}

} // namespace
} // namespace render

render::RendererPtr createRenderer(WindowDelegate& window, ResourceManager& resourceManager,
  const GameDataPaths& paths, Logger& logger, const render::ScreenMargins& margins, bool editorMode)
{
  return std::make_unique<render::RendererImpl>(window, resourceManager, paths, logger, margins,
    editorMode);
}

} // namespace lithic3d
