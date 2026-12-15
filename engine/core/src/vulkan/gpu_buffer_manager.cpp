#include "vulkan/gpu_buffer_manager.hpp"
#include "vulkan/vulkan_utils.hpp"
#include "lithic3d/logger.hpp"
#include "lithic3d/trace.hpp"
#include "lithic3d/thread.hpp"
#include "lithic3d/strings.hpp"
#include <ktxvulkan.h>
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
//#define VMA_DEBUG_MARGIN 16
//#define VMA_DEBUG_DETECT_CORRUPTION 1
#include <vk_mem_alloc.h>
#include <cstring>

#define KTX_CHECK(fnCall, msg) \
  { \
    KTX_error_code MAC_code = fnCall; \
    if (MAC_code != KTX_SUCCESS) { \
      EXCEPTION(msg << " (result: " << MAC_code << ")"); \
    } \
  }

namespace lithic3d
{
namespace render
{
namespace
{

class GpuBufferImpl : public GpuBuffer
{
  public:
    VmaAllocationInfo allocationInfo;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;

    GpuBufferImpl(VmaAllocator allocator);
    GpuBufferImpl(const GpuBufferImpl& cpy) = delete;

    size_t size() const override;
    char* mappedAddress() override;
    VkBuffer vkBuffer() override;

    ~GpuBufferImpl();

  private:
    VmaAllocator m_allocator;
};

GpuBufferImpl::GpuBufferImpl(VmaAllocator allocator)
  : m_allocator(allocator)
{
}

size_t GpuBufferImpl::size() const
{
  return allocationInfo.size;
}

char* GpuBufferImpl::mappedAddress()
{
  return reinterpret_cast<char*>(allocationInfo.pMappedData);
}

VkBuffer GpuBufferImpl::vkBuffer()
{
  return buffer;
}

GpuBufferImpl::~GpuBufferImpl()
{
  vmaDestroyBuffer(m_allocator, buffer, allocation);
}

class GpuImageImpl : public GpuImage
{
  public:
    VmaAllocationInfo allocationInfo;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImage image;
    std::vector<VkImageView> imageViews;

    GpuImageImpl(VmaAllocator allocator, VkDevice device, VkExtent2D extent);
    GpuImageImpl(const GpuImageImpl& cpy) = delete;

    VkImage vkImage() override;
    const std::vector<VkImageView>& vkImageViews() override;
    VkExtent2D dimensions() const override;

    ~GpuImageImpl();

  private:
    VmaAllocator m_allocator;
    VkDevice m_device;
    VkExtent2D m_extent;
};

GpuImageImpl::GpuImageImpl(VmaAllocator allocator, VkDevice device, VkExtent2D extent)
  : m_allocator(allocator)
  , m_device(device)
  , m_extent(extent)
{
}

VkImage GpuImageImpl::vkImage()
{
  return image;
}

const std::vector<VkImageView>& GpuImageImpl::vkImageViews()
{
  return imageViews;
}

VkExtent2D GpuImageImpl::dimensions() const
{
  return m_extent;
}

GpuImageImpl::~GpuImageImpl()
{
  for (auto& imageView : imageViews) {
    vkDestroyImageView(m_device, imageView, nullptr);
  }
  vmaDestroyImage(m_allocator, image, allocation);
}

class GpuBufferManagerImpl : public GpuBufferManager
{
  public:
    GpuBufferManagerImpl(VkPhysicalDevice physicalDevice, VkDevice device, VkInstance instance,
      VkCommandPool commandPool, VkQueue queue, Thread& submissionThread, Logger& logger);

    GpuBufferPtr createUbo(size_t size) override;
    GpuBufferPtr createVertexBuffer(const char* data, size_t size) override;
    GpuBufferPtr createIndexBuffer(const char* data, size_t size) override;
    GpuBufferPtr createInstanceBuffer(size_t size) override;
    GpuBufferPtr createParticleBuffer(const char* data, size_t size) override;
    GpuBufferPtr createStagingBuffer(size_t size) override;
    GpuImagePtr createCubeMap(const std::array<TexturePtr, 6>& textures) override;
    GpuImagePtr createTexture(const Texture& texture, bool genMipmaps) override;
    GpuImagePtr createNormalMap(const Texture& texture, bool genMipmaps) override;
    GpuImagePtr createDepthAttachment(VkExtent2D extent) override;
    GpuImagePtr createShadowMap(VkExtent2D extent) override;
    GpuImagePtr createVideoSurface(VkExtent2D resolution) override;

    void update(uint32_t frame) override;
    void writeToBuffer(GpuBuffer& buffer, const char* data, size_t size) override;
    void writeVideoSurface(GpuImage& image, GpuBuffer& stagingBuffer,
      const VideoFrame& frame) override;

    ~GpuBufferManagerImpl();

    void dbg_printMemUsageInfo(std::ostream& stream) const override;

  private:
    Logger& m_logger;
    Thread& m_submissionThread;
    VmaAllocator m_allocator;
    VkPhysicalDevice m_physicalDevice;
    VkDevice m_device;
    VkCommandPool m_commandPool;
    VkQueue m_queue;
    uint32_t m_numMemoryHeaps = 0;

    VkCommandBuffer beginSingleTimeCommands();
    void endSingleTimeCommands(VkCommandBuffer commandBuffer);
    GpuBufferPtr createBuffer(const char* data, size_t size, VmaMemoryUsage memUsage,
      VkBufferUsageFlags bufferUsage);
    GpuBufferPtr createBuffer(size_t size, VmaMemoryUsage memUsage, VkBufferUsageFlags bufferUsage);

    void transitionImageLayout(GpuImage& image, VkImageLayout oldLayout, VkImageLayout newLayout,
      uint32_t layerCount, uint32_t mipLevels, VkImageAspectFlags aspectMask);
    void copyBufferToImage(GpuBuffer& buffer, GpuImage& image, uint32_t width, uint32_t height,
      VkDeviceSize bufferOffset, uint32_t layer);
    GpuImagePtr createTextureFromRaw(const Texture& texture, VkFormat format, bool genMipmaps);
    GpuImagePtr createTextureFromKtx(const Texture& texture);
    GpuImagePtr createCubeMapFromRaw(const std::array<TexturePtr, 6>& textures);
    GpuImagePtr createCubeMapFromKtx(const std::array<TexturePtr, 6>& textures);
    void generateMipmaps(VkImage image, VkFormat format, int32_t texWidth, int32_t texHeight,
      uint32_t mipLevels);
};

GpuBufferManagerImpl::GpuBufferManagerImpl(VkPhysicalDevice physicalDevice, VkDevice device,
  VkInstance instance, VkCommandPool commandPool, VkQueue queue, Thread& submissionThread,
  Logger& logger)
  : m_logger(logger)
  , m_submissionThread(submissionThread)
  , m_physicalDevice(physicalDevice)
  , m_device(device)
  , m_commandPool(commandPool)
  , m_queue(queue)
{
  DBG_TRACE(m_logger);

  VkPhysicalDeviceMemoryProperties memProperties;
  vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProperties);
  m_numMemoryHeaps = memProperties.memoryHeapCount;

  VmaVulkanFunctions vulkanFunctions = {};
  vulkanFunctions.vkGetInstanceProcAddr = &vkGetInstanceProcAddr;
  vulkanFunctions.vkGetDeviceProcAddr = &vkGetDeviceProcAddr;

  VmaAllocatorCreateInfo createInfo{
    .flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT,
    .physicalDevice = physicalDevice,
    .device = device,
    .preferredLargeHeapBlockSize = 0,
    .pAllocationCallbacks = nullptr,
    .pDeviceMemoryCallbacks = nullptr,
    .pHeapSizeLimit = nullptr,
    .pVulkanFunctions = &vulkanFunctions,
    .instance = instance,
    .vulkanApiVersion = VK_API_VERSION_1_2,
    .pTypeExternalMemoryHandleTypes = nullptr
  };
  VK_CHECK(vmaCreateAllocator(&createInfo, &m_allocator),
    "Failed to create vulkan memory allocator");
}

GpuBufferPtr GpuBufferManagerImpl::createStagingBuffer(size_t size)
{
  DBG_TRACE(m_logger);

  auto buffer = std::make_unique<GpuBufferImpl>(m_allocator);

  VkBufferCreateInfo bufferInfo{
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .size = size,
    .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr
  };

  VmaAllocationCreateInfo allocInfo{};
  allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;

  VK_CHECK(vmaCreateBuffer(m_allocator, &bufferInfo, &allocInfo, &buffer->buffer,
    &buffer->allocation, &buffer->allocationInfo), "Failed to create buffer");

  m_logger.info(STR("Created VkBuffer: " << buffer->buffer));

  return buffer;
}

void GpuBufferManagerImpl::update(uint32_t frame)
{
  DBG_TRACE(m_logger);

  vmaSetCurrentFrameIndex(m_allocator, frame);
}

VkCommandBuffer GpuBufferManagerImpl::beginSingleTimeCommands()
{
  DBG_TRACE(m_logger);

  VkCommandBufferAllocateInfo allocInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
    .pNext = nullptr,
    .commandPool = m_commandPool, // TODO: Separate pool for temp buffers?
    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
    .commandBufferCount = 1
  };

  VkCommandBuffer commandBuffer;
  vkAllocateCommandBuffers(m_device, &allocInfo, &commandBuffer);

  VkCommandBufferBeginInfo beginInfo{
    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    .pNext = nullptr,
    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    .pInheritanceInfo = nullptr
  };

  vkBeginCommandBuffer(commandBuffer, &beginInfo);

  return commandBuffer;
}

void GpuBufferManagerImpl::endSingleTimeCommands(VkCommandBuffer commandBuffer)
{
  DBG_TRACE(m_logger);

  vkEndCommandBuffer(commandBuffer);

  m_submissionThread.run<void>([this, commandBuffer]() {
    VkSubmitInfo submitInfo{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
      .pNext = nullptr,
      .waitSemaphoreCount = 0,
      .pWaitSemaphores = nullptr,
      .pWaitDstStageMask = nullptr,
      .commandBufferCount = 1,
      .pCommandBuffers = &commandBuffer,
      .signalSemaphoreCount = 0,
      .pSignalSemaphores = nullptr
    };

    VK_CHECK(vkQueueSubmit(m_queue, 1, &submitInfo, VK_NULL_HANDLE),
      "Failed to submit command buffer");

    vkQueueWaitIdle(m_queue); // TODO: Submit commands asynchronously (see p201)
  }).wait();

  vkFreeCommandBuffers(m_device, m_commandPool, 1, &commandBuffer);
}

GpuBufferPtr GpuBufferManagerImpl::createUbo(size_t size)
{
  DBG_TRACE(m_logger);

  auto buffer = std::make_unique<GpuBufferImpl>(m_allocator);

  VkBufferCreateInfo bufferInfo{
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .size = size,
    .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr
  };

  VmaAllocationCreateInfo allocInfo{};
  allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;

  VK_CHECK(vmaCreateBuffer(m_allocator, &bufferInfo, &allocInfo, &buffer->buffer,
    &buffer->allocation, &buffer->allocationInfo), "Failed to create buffer");

  m_logger.info(STR("Created VkBuffer: " << buffer->buffer));

  return buffer;
}

GpuBufferPtr GpuBufferManagerImpl::createBuffer(const char* data, size_t size,
  VmaMemoryUsage memUsage, VkBufferUsageFlags bufferUsage)
{
  DBG_TRACE(m_logger);

  auto stagingBufferPtr = createStagingBuffer(size);
  auto& stagingBuffer = dynamic_cast<GpuBufferImpl&>(*stagingBufferPtr);

  memcpy(stagingBuffer.mappedAddress(), data, size);

  VK_CHECK(vmaFlushAllocation(m_allocator, stagingBuffer.allocation, 0, VK_WHOLE_SIZE),
    "Failed to flush memory ranges");

  auto bufferPtr = createBuffer(size, memUsage, bufferUsage);
  auto& buffer = dynamic_cast<GpuBufferImpl&>(*bufferPtr);

  VkCommandBuffer commandBuffer = beginSingleTimeCommands();

  VkBufferCopy copyRegion{
    .srcOffset = 0,
    .dstOffset = 0,
    .size = size
  };

  vkCmdCopyBuffer(commandBuffer, stagingBuffer.buffer, buffer.buffer, 1, &copyRegion);

  endSingleTimeCommands(commandBuffer);

  return bufferPtr;
}

GpuBufferPtr GpuBufferManagerImpl::createBuffer(size_t size, VmaMemoryUsage memUsage,
  VkBufferUsageFlags bufferUsage)
{
  auto buffer = std::make_unique<GpuBufferImpl>(m_allocator);

  VkBufferCreateInfo bufferInfo{
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .size = size,
    .usage = bufferUsage,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr
  };

  VmaAllocationCreateInfo allocInfo{};
  allocInfo.usage = memUsage;

  VK_CHECK(vmaCreateBuffer(m_allocator, &bufferInfo, &allocInfo, &buffer->buffer,
    &buffer->allocation, &buffer->allocationInfo), "Failed to create buffer");

  m_logger.info(STR("Created VkBuffer: " << buffer->buffer));

  return buffer;
}

GpuBufferPtr GpuBufferManagerImpl::createVertexBuffer(const char* data, size_t size)
{
  auto usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
  return createBuffer(data, size, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, usage);
}

GpuBufferPtr GpuBufferManagerImpl::createIndexBuffer(const char* data, size_t size)
{
  auto usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  return createBuffer(data, size, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, usage);
}

GpuBufferPtr GpuBufferManagerImpl::createInstanceBuffer(size_t size)
{
  auto buffer = std::make_unique<GpuBufferImpl>(m_allocator);

  VkBufferCreateInfo bufferInfo{
    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .size = size,
    .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr
  };

  VmaAllocationCreateInfo allocInfo{};
  allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT; // Use random access instead?
  allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

  VK_CHECK(vmaCreateBuffer(m_allocator, &bufferInfo, &allocInfo, &buffer->buffer,
    &buffer->allocation, &buffer->allocationInfo), "Failed to create buffer");

  m_logger.info(STR("Created VkBuffer: " << buffer->buffer));

  return buffer;
}

GpuBufferPtr GpuBufferManagerImpl::createParticleBuffer(const char* data, size_t size)
{
  auto usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
    | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  return createBuffer(data, size, VMA_MEMORY_USAGE_GPU_ONLY, usage);
}

void GpuBufferManagerImpl::writeToBuffer(GpuBuffer& buffer_, const char* data, size_t size)
{
  DBG_TRACE(m_logger);

  auto& buffer = dynamic_cast<GpuBufferImpl&>(buffer_);

  assert(size <= buffer.size());

  memcpy(buffer.allocationInfo.pMappedData, data, size);

  VK_CHECK(vmaFlushAllocation(m_allocator, buffer.allocation, 0, VK_WHOLE_SIZE),
    "Failed to flush memory ranges");
}

void GpuBufferManagerImpl::transitionImageLayout(GpuImage& image, VkImageLayout oldLayout,
  VkImageLayout newLayout, uint32_t layerCount, uint32_t mipLevels, VkImageAspectFlags aspectMask)
{
  DBG_TRACE(m_logger);

  VkCommandBuffer commandBuffer = beginSingleTimeCommands();

  VkImageMemoryBarrier barrier{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = 0,
    .dstAccessMask = 0,
    .oldLayout = oldLayout,
    .newLayout = newLayout,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .image = image.vkImage(),
    .subresourceRange = {
      .aspectMask = aspectMask,
      .baseMipLevel = 0,
      .levelCount = mipLevels,
      .baseArrayLayer = 0,
      .layerCount = layerCount
    }
  };

  VkPipelineStageFlags sourceStage;
  VkPipelineStageFlags destinationStage;

  if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
  }
  else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
    newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {

    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  }
  else {
    EXCEPTION("Unsupported layout transition");
  }

  vkCmdPipelineBarrier(commandBuffer, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1,
    &barrier);

  endSingleTimeCommands(commandBuffer);
}

void GpuBufferManagerImpl::copyBufferToImage(GpuBuffer& buffer, GpuImage& image, uint32_t width,
  uint32_t height, VkDeviceSize bufferOffset, uint32_t layer)
{
  DBG_TRACE(m_logger);

  VkCommandBuffer commandBuffer = beginSingleTimeCommands();

  VkBufferImageCopy region{
    .bufferOffset = bufferOffset,
    .bufferRowLength = 0,
    .bufferImageHeight = 0,
    .imageSubresource = {
      .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
      .mipLevel = 0,
      .baseArrayLayer = layer,
      .layerCount = 1
    },
    .imageOffset = { 0, 0, 0 },
    .imageExtent = { width, height, 1 }
  };

  vkCmdCopyBufferToImage(commandBuffer, buffer.vkBuffer(), image.vkImage(),
    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

  endSingleTimeCommands(commandBuffer);
}

GpuImagePtr GpuBufferManagerImpl::createCubeMap(const std::array<TexturePtr, 6>& textures)
{
  DBG_TRACE(m_logger);

  switch (textures[0]->format) {
    case TextureFormat::RGBA_RAW: {
      return createCubeMapFromRaw(textures);
    }
    case TextureFormat::KTX: {
      return createCubeMapFromKtx(textures);
    }
  }

  return nullptr;
}

GpuImagePtr GpuBufferManagerImpl::createCubeMapFromRaw(const std::array<TexturePtr, 6>& textures)
{
  DBG_TRACE(m_logger);

  VkDeviceSize imageSize = textures[0]->data.size();
  VkDeviceSize cubeMapSize = imageSize * 6;

  auto stagingBuffer = createStagingBuffer(cubeMapSize);

  uint32_t width = textures[0]->width;
  uint32_t height = textures[0]->height;

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, VkExtent2D{ width, height });

  for (size_t i = 0; i < 6; ++i) {
    ASSERT(textures[i]->data.size() % 4 == 0, "Texture data size should be multiple of 4");
    ASSERT(textures[i]->width == width, "Cube map images should have same size");
    ASSERT(textures[i]->height == height, "Cube map images should have same size");

    size_t offset = i * imageSize;
    memcpy(stagingBuffer->mappedAddress() + offset, textures[i]->data.data(),
      static_cast<size_t>(imageSize));
  }

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = VK_FORMAT_R8G8B8A8_SRGB,
    .extent = VkExtent3D{
      .width = width,
      .height = height,
      .depth = 1
    },
    .mipLevels = 1,
    .arrayLayers = 6,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.0f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 6,
    1, VK_IMAGE_ASPECT_COLOR_BIT);

  for (uint32_t i = 0; i < 6; ++i) {
    VkDeviceSize offset = i * imageSize;
    copyBufferToImage(*stagingBuffer, *image, width, height, offset, i);
  }

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 6, 1, VK_IMAGE_ASPECT_COLOR_BIT);

  image->imageViews.push_back(createImageView(m_device, image->image, VK_FORMAT_R8G8B8A8_SRGB,
    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_CUBE, 6, 0, 1));

  return image;
}

GpuImagePtr GpuBufferManagerImpl::createCubeMapFromKtx(const std::array<TexturePtr, 6>& textures)
{
  DBG_TRACE(m_logger);

  std::array<ktxTexture2*, 6> ktxTextures;
  VkDeviceSize cubeMapSize = 0;

  uint32_t width = 0;
  uint32_t height = 0;

  for (size_t i = 0; i < 6; ++i) {
    auto& texture = textures[i];
    auto& ktxTexture = ktxTextures[i];

    KTX_CHECK(ktxTexture2_CreateFromMemory(texture->data.data(), texture->data.size(),
      KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &ktxTexture), "Failed to create KTX texture");

  #if defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS) || defined(PLATFORM_EMBEDDED)
    auto transcodeFormat = KTX_TTF_ASTC_4x4_RGBA;
  #else
    auto transcodeFormat = KTX_TTF_BC7_RGBA;
  #endif

    KTX_CHECK(ktxTexture2_TranscodeBasis(ktxTexture, transcodeFormat, 0),
      "Failed to transcode KTX texture");

    width = ktxTexture->baseWidth;
    height = ktxTexture->baseHeight;

    cubeMapSize += ktxTexture->dataSize;
  }

  auto stagingBuffer = createStagingBuffer(cubeMapSize);

  ktx_size_t offset = 0;
  for (size_t i = 0; i < 6; ++i) {
    auto ktxTexture = ktxTextures[i];
    memcpy(stagingBuffer->mappedAddress() + offset, ktxTexture->pData, ktxTexture->dataSize);
    offset += ktxTexture->dataSize;
  }

  VkFormat format = ktxTexture2_GetVkFormat(ktxTextures[0]);

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, VkExtent2D{ width, height });

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = format,
    .extent = VkExtent3D{
      .width = width,
      .height = height,
      .depth = 1
    },
    .mipLevels = 1,
    .arrayLayers = 6,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.0f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 6,
    1, VK_IMAGE_ASPECT_COLOR_BIT);

  offset = 0;
  for (uint32_t i = 0; i < 6; ++i) {
    copyBufferToImage(*stagingBuffer, *image, width, height, offset, i);
    offset += ktxTextures[i]->dataSize;
  }

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 6, 1, VK_IMAGE_ASPECT_COLOR_BIT);

  image->imageViews.push_back(createImageView(m_device, image->image, format,
    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_CUBE, 6, 0, 1));

  return image;
}

void GpuBufferManagerImpl::generateMipmaps(VkImage image, VkFormat format, int32_t width,
  int32_t height, uint32_t mipLevels)
{
  VkFormatProperties formatProperties;
  vkGetPhysicalDeviceFormatProperties(m_physicalDevice, format, &formatProperties);

  if (!(formatProperties.optimalTilingFeatures &
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) {

    EXCEPTION("Texture image format does not support linear blitting");
  }

  VkCommandBuffer commandBuffer = beginSingleTimeCommands();

  VkImageMemoryBarrier barrier{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
    .pNext = nullptr,
    .srcAccessMask = 0,
    .dstAccessMask = 0,
    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .newLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
    .image = image,
    .subresourceRange{
      .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
      .baseMipLevel = 0,
      .levelCount = 1,
      .baseArrayLayer = 0,
      .layerCount = 1
    }
  };

  int32_t mipWidth = width;
  int32_t mipHeight = height;

  for (uint32_t i = 1; i < mipLevels; ++i) {
    barrier.subresourceRange.baseMipLevel = i - 1;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkImageBlit blit{
      .srcSubresource{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = i - 1,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .srcOffsets{
        { 0, 0, 0 },
        { mipWidth, mipHeight, 1 }
      },
      .dstSubresource{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = i,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .dstOffsets{
        { 0, 0, 0 },
        { mipWidth > 1 ? mipWidth / 2 : 1, mipHeight > 1 ? mipHeight / 2 : 1, 1 }
      }
    };

    vkCmdBlitImage(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    if (mipWidth > 1) {
      mipWidth /= 2;
    }
    if (mipHeight > 1) {
      mipHeight /= 2;
    }
  }

  barrier.subresourceRange.baseMipLevel = mipLevels - 1;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

  vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

  endSingleTimeCommands(commandBuffer);
}

GpuImagePtr GpuBufferManagerImpl::createTextureFromKtx(const Texture& texture)
{
  ktxTexture2* ktxTex = nullptr;

  KTX_CHECK(ktxTexture2_CreateFromMemory(texture.data.data(), texture.data.size(),
    KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &ktxTex), "Failed to create KTX texture");

#if defined(PLATFORM_ANDROID) || defined(PLATFORM_IOS) || defined(PLATFORM_EMBEDDED)
  auto transcodeFormat = KTX_TTF_ASTC_4x4_RGBA;
#else
  auto transcodeFormat = KTX_TTF_BC7_RGBA;
#endif

  KTX_CHECK(ktxTexture2_TranscodeBasis(ktxTex, transcodeFormat, 0),
    "Failed to transcode KTX texture");

  uint32_t w = ktxTex->baseWidth;
  uint32_t h = ktxTex->baseHeight;
  VkFormat format = ktxTexture2_GetVkFormat(ktxTex);
  uint32_t mipLevels = ktxTex->numLevels;

  auto stagingBuffer = createStagingBuffer(ktxTex->dataSize);
  memcpy(stagingBuffer->mappedAddress(), ktxTex->pData, ktxTex->dataSize);

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, VkExtent2D{ w, h });

  VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = format,
    .extent = VkExtent3D{
      .width = w,
      .height = h,
      .depth = 1
    },
    .mipLevels = mipLevels,
    .arrayLayers = 1,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = usage,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
    mipLevels, VK_IMAGE_ASPECT_COLOR_BIT);

  VkCommandBuffer commandBuffer = beginSingleTimeCommands();

  std::vector<VkBufferImageCopy> regions;
  regions.reserve(mipLevels);

  ktx_size_t offset = 0;
  for (uint32_t i = 0; i < mipLevels; ++i) {
    ktxTexture2_GetImageOffset(ktxTex, i, 0, 0, &offset);

    regions.push_back({
      .bufferOffset = offset,
      .bufferRowLength = 0,
      .bufferImageHeight = 0,
      .imageSubresource = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = i,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .imageOffset = { 0, 0, 0 },
      .imageExtent = {
        .width = std::max(1u, w >> i),
        .height = std::max(1u, h >> i),
        .depth = 1
      }
    });
  }

  vkCmdCopyBufferToImage(commandBuffer, stagingBuffer->vkBuffer(), image->image,
    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regions.size(), regions.data());

  endSingleTimeCommands(commandBuffer);

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, mipLevels, VK_IMAGE_ASPECT_COLOR_BIT);

  image->imageViews.push_back(createImageView(m_device, image->image, format,
    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, mipLevels));

  ktxTexture2_Destroy(ktxTex);

  return image;
}

GpuImagePtr GpuBufferManagerImpl::createTextureFromRaw(const Texture& texture, VkFormat format,
  bool genMipmaps)
{
  VkDeviceSize imageSize = texture.data.size();
  const uint8_t* textureData = texture.data.data();

  uint32_t w = texture.width;
  uint32_t h = texture.height;

  ASSERT(texture.data.size() % 4 == 0, "Texture data size should be multiple of 4");

  auto stagingBuffer = createStagingBuffer(imageSize);

  memcpy(stagingBuffer->mappedAddress(), textureData, static_cast<size_t>(imageSize));

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, VkExtent2D{ w, h });

  auto mipLevels = static_cast<uint32_t>(genMipmaps ?
    std::floor(std::log2(std::max(w, h))) + 1 : 1);

  VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (genMipmaps) {
    usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  }

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = format,
    .extent = VkExtent3D{
      .width = w,
      .height = h,
      .depth = 1
    },
    .mipLevels = mipLevels,
    .arrayLayers = 1,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = usage,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.0f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  transitionImageLayout(*image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
    mipLevels, VK_IMAGE_ASPECT_COLOR_BIT);

  copyBufferToImage(*stagingBuffer, *image, w, h, 0, 0);

  if (genMipmaps) {
    generateMipmaps(image->image, format, w, h, mipLevels);
  }
  else {
    transitionImageLayout(*image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, mipLevels, VK_IMAGE_ASPECT_COLOR_BIT);
  }

  image->imageViews.push_back(createImageView(m_device, image->image, format,
    VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, mipLevels));

  return image;
}

GpuImagePtr GpuBufferManagerImpl::createTexture(const Texture& texture, bool genMipmaps)
{
  DBG_TRACE(m_logger);

  switch (texture.format) {
    case TextureFormat::KTX:
      return createTextureFromKtx(texture);
    case TextureFormat::RGBA_RAW:
      return createTextureFromRaw(texture, VK_FORMAT_R8G8B8A8_SRGB, genMipmaps);
  }

  return nullptr;
}

GpuImagePtr GpuBufferManagerImpl::createNormalMap(const Texture& texture, bool genMipmaps)
{
  DBG_TRACE(m_logger);

  switch (texture.format) {
    case TextureFormat::KTX:
      return createTextureFromKtx(texture);
    case TextureFormat::RGBA_RAW:
      return createTextureFromRaw(texture, VK_FORMAT_R8G8B8A8_UNORM, genMipmaps);
  }

  return nullptr;
}

GpuImagePtr GpuBufferManagerImpl::createDepthAttachment(VkExtent2D extent)
{
  DBG_TRACE(m_logger);

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, extent);
  auto depthFormat = findDepthFormat(m_physicalDevice);

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = depthFormat,
    .extent = VkExtent3D{
      .width = extent.width,
      .height = extent.height,
      .depth = 1
    },
    .mipLevels = 1,
    .arrayLayers = 1,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.0f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  image->imageViews.push_back(createImageView(m_device, image->image, depthFormat,
    VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, 1));

  return image;
}

// The first image view is the array image view used for sampling. The remaining NUM_SHADOW_MAPS
// image views are for rendering into
GpuImagePtr GpuBufferManagerImpl::createShadowMap(VkExtent2D extent)
{
  DBG_TRACE(m_logger);

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, extent);

  auto depthFormat = findDepthFormat(m_physicalDevice);

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = 0,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = depthFormat,
    .extent = VkExtent3D{
      .width = extent.width,
      .height = extent.height,
      .depth = 1
    },
    .mipLevels = 1,
    .arrayLayers = NUM_SHADOW_MAPS,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.0f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  image->imageViews.push_back(createImageView(m_device, image->image, depthFormat,
    VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, NUM_SHADOW_MAPS, 0, 1));

  for (uint32_t i = 0; i < NUM_SHADOW_MAPS; ++i) {
    image->imageViews.push_back(createImageView(m_device, image->image, depthFormat,
      VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, i, 1));
  }

  return image;
}

GpuImagePtr GpuBufferManagerImpl::createVideoSurface(VkExtent2D extent)
{
  // TODO: Copied from createTexture

  DBG_TRACE(m_logger);

  auto image = std::make_unique<GpuImageImpl>(m_allocator, m_device, extent);

  VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

  VkImageCreateInfo imageInfo{
    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
    .pNext = nullptr,
    .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT,
    .imageType = VK_IMAGE_TYPE_2D,
    .format = VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM,
    .extent = VkExtent3D{
      .width = extent.width,
      .height = extent.height,
      .depth = 1
    },
    .mipLevels = 1,
    .arrayLayers = 1,
    .samples = VK_SAMPLE_COUNT_1_BIT,
    .tiling = VK_IMAGE_TILING_OPTIMAL,
    .usage = usage,
    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    .queueFamilyIndexCount = 0,
    .pQueueFamilyIndices = nullptr,
    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED
  };

  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocCreateInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  allocCreateInfo.priority = 1.0f;

  VK_CHECK(vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &image->image,
    &image->allocation, nullptr), "Failed to create image");

  image->imageViews = {
    createImageView(m_device, image->image, VK_FORMAT_R8_UNORM,
      VK_IMAGE_ASPECT_PLANE_0_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, 1),
    createImageView(m_device, image->image, VK_FORMAT_R8_UNORM,
      VK_IMAGE_ASPECT_PLANE_1_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, 1),
    createImageView(m_device, image->image, VK_FORMAT_R8_UNORM,
      VK_IMAGE_ASPECT_PLANE_2_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, 0, 1)
  };

  return image;
}

void GpuBufferManagerImpl::writeVideoSurface(GpuImage& image, GpuBuffer& stagingBuffer,
  const VideoFrame& frame)
{
  DBG_TRACE(m_logger);

  transitionImageLayout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
    1, VK_IMAGE_ASPECT_PLANE_0_BIT | VK_IMAGE_ASPECT_PLANE_1_BIT | VK_IMAGE_ASPECT_PLANE_2_BIT);

  auto extent = image.dimensions();

  uint32_t ySize = frame.y.stride * extent.height;
  uint32_t cbSize = frame.cb.stride * extent.height / 2;
  uint32_t crSize = frame.cr.stride * extent.height / 2;

  memcpy(stagingBuffer.mappedAddress(), frame.y.data, ySize);
  memcpy(stagingBuffer.mappedAddress() + ySize, frame.cb.data, cbSize);
  memcpy(stagingBuffer.mappedAddress() + ySize + cbSize, frame.cr.data, crSize);

  VkCommandBuffer commandBuffer = beginSingleTimeCommands();

  uint32_t w = extent.width;
  uint32_t h = extent.height;

  assert(frame.y.stride >= 0);
  assert(frame.cb.stride >= 0);
  assert(frame.cr.stride >= 0);

  std::array<VkBufferImageCopy, 3> regions{
    VkBufferImageCopy{
      .bufferOffset = 0,
      .bufferRowLength = static_cast<uint32_t>(frame.y.stride),
      .bufferImageHeight = h,
      .imageSubresource = {
        .aspectMask =  VK_IMAGE_ASPECT_PLANE_0_BIT,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .imageOffset = { 0, 0, 0 },
      .imageExtent = { w, h, 1 }
    },
    VkBufferImageCopy{
      .bufferOffset = ySize,
      .bufferRowLength = static_cast<uint32_t>(frame.cb.stride),
      .bufferImageHeight = h / 2,
      .imageSubresource = {
        .aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .imageOffset = { 0, 0, 0 },
      .imageExtent = { w / 2, h / 2, 1 }
    },
    VkBufferImageCopy{
      .bufferOffset = ySize + cbSize,
      .bufferRowLength = static_cast<uint32_t>(frame.cr.stride),
      .bufferImageHeight = h / 2,
      .imageSubresource = {
        .aspectMask = VK_IMAGE_ASPECT_PLANE_2_BIT,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1
      },
      .imageOffset = { 0, 0, 0 },
      .imageExtent = { w / 2, h / 2, 1 }
    }
  };

  vkCmdCopyBufferToImage(commandBuffer, stagingBuffer.vkBuffer(), image.vkImage(),
    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regions.size(), regions.data());

  endSingleTimeCommands(commandBuffer);

  transitionImageLayout(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1,
    VK_IMAGE_ASPECT_PLANE_0_BIT | VK_IMAGE_ASPECT_PLANE_1_BIT | VK_IMAGE_ASPECT_PLANE_2_BIT);
}

GpuBufferManagerImpl::~GpuBufferManagerImpl()
{
  DBG_TRACE(m_logger);

  vmaDestroyAllocator(m_allocator);
  vkDestroyCommandPool(m_device, m_commandPool, nullptr);
}

void GpuBufferManagerImpl::dbg_printMemUsageInfo(std::ostream& stream) const
{
  std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets;
  vmaGetHeapBudgets(m_allocator, budgets.data());

  for (size_t i = 0; i < m_numMemoryHeaps; ++i) {
    stream << "HEAP " << i << std::endl;

    stream << "Heap currently has " << budgets[i].statistics.allocationCount
      << " allocations taking " << budgets[i].statistics.allocationBytes / 1000000 << " MB"
      << std::endl;

    stream << "allocated out of " << budgets[i].statistics.blockCount
      << " Vulkan device memory blocks taking " << budgets[i].statistics.blockBytes / 1000000
      << " MB" << std::endl; 

    stream << "Vulkan reports total usage " << budgets[i].usage / 1000000 << " MB with budget "
      << budgets[i].budget / 1000000 << " MB" << std::endl;
  }
}

} // namespace

GpuBufferManagerPtr createGpuBufferManager(VkPhysicalDevice physicalDevice, VkDevice device,
  VkInstance instance, VkCommandPool commandPool, VkQueue queue, Thread& submissionThread,
  Logger& logger)
{
  return std::make_unique<GpuBufferManagerImpl>(physicalDevice, device, instance, commandPool,
    queue, submissionThread, logger);
}

} // namespace render
} // namespace lithic3d
