#include "editor_core.hpp"
#include <lithic3d/lithic3d.hpp>
#include <iostream>

namespace lithic3d
{

PlatformPathsPtr createPlatformPaths(const std::string& appName, const std::string& vendorName);
FileSystemPtr createDefaultFileSystem(PlatformPathsPtr platformPaths);

} // namespace lithic3d

namespace fs = std::filesystem;
using namespace lithic3d;

namespace
{

class EditorCoreImpl : public EditorCore
{
  public:
    EditorCoreImpl(const fs::path& projectRoot, WindowDelegate& windowDelegate);

    const GameConfig& config() const override;
    Engine& engine() const override;

    float getCursorDistance() const override;
    Vec3f getCursorRotation() override;
    const Vec3f& getCursorScale() const override;
    Mat4x4f getCursorTransform() const override;

    void hideCursor() override;
    void showCursor() override;
    void setCursorDistance(float worldUnits) override;
    void setCursorRotation(const Vec3f& ori) override;
    void setCursorScale(const Vec3f& scale) override;
    void setCursorRotationScale(const Mat3x3f& m) override;
    void displaceCursor(Vec2f dir) override;
    void recentreCursor() override;

    void setGridSize(float size) override;

    void lookAt(EntityId entityId, const Vec3f& dir) override;
    void goToPosition(const Vec3f& pos) override;

    void onKeyDown(KeyboardKey key) override;
    void onKeyUp(KeyboardKey key) override;
    void onMouseLeftBtnDown() override;
    void onMouseLeftBtnUp() override;
    void onMouseMove(float x, float y) override;
    void onMouseScroll(bool up) override;
    void onCameraMove() override;

    const lithic3d::InputState& inputState() const override;

    std::vector<std::string> listPrefabs() const override;
    void loadPrefab(const std::string& name) override;

    void onCanvasResize(uint32_t w, uint32_t h) override;

    void update() override;

    EventHandle listen(Event event, const EventHandler& handler) override;

    ~EditorCoreImpl() override;

  private:
    EntityId constructLight();
    void createEngine();
    void constructCursor();
    void positionCursor();
    void setCursorRotation(const Mat3x3f& rot);
    void processKeyboardInput();
    void cleanUp();

    fs::path m_projectRoot;
    WindowDelegate& m_windowDelegate;
    EnginePtr m_engine;
    GameConfig m_config;
    EventEmitterPtr m_eventEmitter;
    InputState m_inputState;
    bool m_cursorLockedToCentre = true; // TODO: Replace with state enum?
    Vec3f m_cursorDisplacement = { 0.f, 0.f, 0.f };
    EntityId m_cursorId = NULL_ENTITY_ID;
    Vec3f m_activeScale = { 1.f, 1.f, 1.f };
    Mat3x3f m_activeRotation = identityMatrix<3>();
    float m_activeTranslation = metresToWorldUnits(10.f);
    std::map<std::string, ResourceHandle> m_prefabs;
};

EditorCoreImpl::EditorCoreImpl(const fs::path& projectRoot, WindowDelegate& windowDelegate)
  : m_projectRoot(projectRoot)
  , m_windowDelegate(windowDelegate)
{
  m_eventEmitter = createEventEmitter();

  createEngine();

  try {
    constructLight();
    constructCursor();
  }
  catch (...) {
    cleanUp();
    throw;
  }
}

const GameConfig& EditorCoreImpl::config() const
{
  return m_config;
}

Engine& EditorCoreImpl::engine() const
{
  return *m_engine;
}

void EditorCoreImpl::cleanUp()
{
  m_engine->resourceManager().deactivate();
}

EventHandle EditorCoreImpl::listen(Event event, const EventHandler& handler)
{
  return m_eventEmitter->subscribe(static_cast<EventId>(event), handler);
}

void EditorCoreImpl::setGridSize(float size)
{
  // TODO
}

void EditorCoreImpl::hideCursor()
{
  auto& sysSpatial = m_engine->ecs().system<SysSpatial>();
  sysSpatial.setEnabled(m_cursorId, false);
}

void EditorCoreImpl::showCursor()
{
  auto& sysSpatial = m_engine->ecs().system<SysSpatial>();
  sysSpatial.setEnabled(m_cursorId, true);
}

float EditorCoreImpl::getCursorDistance() const
{
  return m_activeTranslation;
}

Vec3f EditorCoreImpl::getCursorRotation()
{
  return eulerAnglesFromMatrix(m_activeRotation);
}

const Vec3f& EditorCoreImpl::getCursorScale() const
{
  return m_activeScale;
}

void EditorCoreImpl::goToPosition(const Vec3f& pos)
{
  auto& camera = m_engine->ecs().system<SysRender3d>().camera();
  camera.setPosition(pos);

  positionCursor();

  m_eventEmitter->raise(static_cast<EventId>(Event::CameraMove));
}

void EditorCoreImpl::onCameraMove()
{
  m_eventEmitter->raise(static_cast<EventId>(Event::CameraMove));
}

Mat4x4f EditorCoreImpl::getCursorTransform() const
{
  auto& camera = m_engine->ecs().system<SysRender3d>().camera();
  auto& camPos = camera.getPosition();
  auto& camDir = camera.getDirection();

  auto translation = camPos + camDir * m_activeTranslation + m_cursorDisplacement;

  return translationMatrix4x4(translation) * rotationMatrix4x4(m_activeRotation) *
    scaleMatrix4x4(m_activeScale);
}

void EditorCoreImpl::lookAt(EntityId entityId, const Vec3f& dir)
{
  auto& sysRender3d = m_engine->ecs().system<SysRender3d>();
  auto& sysSpatial = m_engine->ecs().system<SysSpatial>();

  auto& camera = sysRender3d.camera();

  auto d = dir.normalise();

  if (entityId != NULL_ENTITY_ID) {
    auto entityPos = getTranslation(sysSpatial.getGlobalTransform(entityId));
    camera.setPosition(entityPos - d * m_activeTranslation);
  }

  camera.setDirection(d);

  positionCursor();

  m_eventEmitter->raise(static_cast<EventId>(Event::CameraMove));
}

std::vector<std::string> EditorCoreImpl::listPrefabs() const
{
  fs::directory_iterator it{m_projectRoot / "data/prefabs"};

  std::vector<std::string> prefabNames;

  auto end = fs::end(it);
  for (; it != end; ++it) {
    if (it->is_regular_file()) {
      prefabNames.push_back(it->path().stem().string());
    }
  }

  return prefabNames;
}

void EditorCoreImpl::loadPrefab(const std::string& name)
{
  if (!m_prefabs.contains(name)) {
    m_prefabs.insert({ name, m_engine->entityFactory().loadPrefabAsync(name).wait() });
  }
}

void EditorCoreImpl::setCursorRotationScale(const Mat3x3f& m)
{
  Mat3x3f rotation;
  Vec3f scale;
  decomposeRotationScale(m, rotation, scale);

  m_activeRotation = rotation;
  m_activeScale = scale;

  m_eventEmitter->raise(static_cast<EventId>(Event::CursorMove));
}

void EditorCoreImpl::setCursorDistance(float worldUnits)
{
  float min = metresToWorldUnits(MIN_CURSOR_DISTANCE);
  float max = metresToWorldUnits(MAX_CURSOR_DISTANCE);
  worldUnits = clip(worldUnits, min, max);

  m_activeTranslation = worldUnits;

  m_eventEmitter->raise(static_cast<EventId>(Event::CursorMove));
}

void EditorCoreImpl::setCursorRotation(const Vec3f& ori)
{
  setCursorRotation(rotationMatrix3x3(ori));
}

void EditorCoreImpl::setCursorRotation(const Mat3x3f& rot)
{
  m_activeRotation = rot;

  m_eventEmitter->raise(static_cast<EventId>(Event::CursorMove));
}

void EditorCoreImpl::setCursorScale(const Vec3f& scale)
{
  m_activeScale = scale;

  m_eventEmitter->raise(static_cast<EventId>(Event::CursorMove));
}

void EditorCoreImpl::displaceCursor(Vec2f dir)
{
  auto& sysRender3d = m_engine->ecs().system<SysRender3d>();
  auto& camera = sysRender3d.camera();

  auto& z = camera.getDirection();
  Vec3f x = z.cross({ 0.f, 1.f, 0.f });
  Vec3f y = x.cross(z);

  float speed = m_activeTranslation * 0.002f;  // TODO: Tweak

  Vec3f delta = x * dir[0] + y * dir[1];
  delta = delta.normalise() * speed;

  m_cursorDisplacement += delta;
  m_cursorLockedToCentre = false;
}

void EditorCoreImpl::recentreCursor()
{
  m_cursorLockedToCentre = true;
  m_cursorDisplacement = { 0.f, 0.f, 0.f };
}

void EditorCoreImpl::constructCursor()
{
  auto& sysSpatial = m_engine->ecs().system<SysSpatial>();
  auto& sysRender3d = m_engine->ecs().system<SysRender3d>();

  m_cursorId = m_engine->ecs().idGen().getNewEntityId();
  m_engine->ecs().componentStore().allocate<DSpatial, DModel>(m_cursorId);

  Vec3f sizeInMetres = Vec3f{ 1.f, 1.f, 1.f };

  DSpatial spatial{
    .transform = identityMatrix<4>(),
    .parent = sysSpatial.root(),
    .enabled = true,
    .aabb = {
      .min = metresToWorldUnits(-sizeInMetres * 0.5f),
      .max = metresToWorldUnits(sizeInMetres * 0.5f)
    }
  };

  sysSpatial.addEntity(m_cursorId, spatial);

  auto mesh = render::cuboid(sizeInMetres, metresToWorldUnits(Vec2f{ 1.f, 1.f }));
  mesh->featureSet = render::MeshFeatureSet{
    .vertexLayout = {
      render::BufferUsage::AttrPosition,
      render::BufferUsage::AttrNormal,
      render::BufferUsage::AttrTexCoord // TODO: Remove
    },
    .flags{}
  };

  auto material = std::make_unique<render::Material>();
  material->colour = { 1.f, 0.f, 0.f, 0.5f };
  material->featureSet = {
    .flags = bitflag(render::MaterialFeatures::HasTransparency)
  };

  auto model = std::make_unique<Model>();
  model->submodels.push_back(
    std::unique_ptr<Submodel>(new Submodel{
      .lods = { m_engine->renderResourceLoader().loadMeshAsync(std::move(mesh)).wait() },
      .material = m_engine->renderResourceLoader().loadMaterialAsync(std::move(material)).wait(),
      .skin = nullptr,
      .jointTransforms{}
    })
  );

  auto render = std::make_unique<DModel>();
  render->model = m_engine->modelLoader().loadModelAsync(std::move(model)).wait();

  sysRender3d.addEntity(m_cursorId, std::move(render));
}

void EditorCoreImpl::createEngine()
{
  auto platformPaths = createPlatformPaths("lithic3d_world_editor", "freeholdapps");
  auto fileSystem = createDefaultFileSystem(std::move(platformPaths));

  m_config.paths = GameDataPaths{
    .shadersDir = fileSystem->directory(m_projectRoot / "editor/cache/shaders"),
    .texturesDir = fileSystem->directory(m_projectRoot / "data/textures"),
    .soundsDir = fileSystem->directory(m_projectRoot / "data/sounds"),
    .prefabsDir = fileSystem->directory(m_projectRoot / "data/prefabs"),
    .modelsDir = fileSystem->directory(m_projectRoot / "data/models"),
    .worldsDir = fileSystem->directory(m_projectRoot / "data/worlds"),
    .shaderManifest = FilePath{
      .directory = fileSystem->directory(m_projectRoot),
      .subpath = "data/shaders.xml"
    }
  };
  m_config.features = {
    .terrain = true
  };
  m_config.drawDistance = 1000.f; // In metres

  auto logger = createLogger(std::cerr, std::cerr, std::cout, std::cout);
  auto audioSystem = createAudioSystem(m_config.paths.soundsDir, *logger);
  auto resourceManager = createResourceManager(*logger);
  auto renderer = createRenderer(m_windowDelegate, *resourceManager, m_config.paths, *logger, {},
    true);

  logger->info("Compiling shaders...");

  auto manifest = m_config.paths.shaderManifest.read();
  auto specs = parseShaderManifest(manifest, *logger);
  for (auto& spec : specs) {
    renderer->compileShader(spec);
  }

  logger->info("Finished compiling shaders");

  m_engine = lithic3d::createEngine(m_config, std::move(resourceManager), std::move(renderer),
    std::move(audioSystem), std::move(fileSystem), std::move(logger));
}

void EditorCoreImpl::positionCursor()
{
  auto& sysSpatial = m_engine->ecs().system<SysSpatial>();
  auto& sysRender3d = m_engine->ecs().system<SysRender3d>();

  auto& camera = sysRender3d.camera();
  auto camPos = camera.getPosition();
  auto camDir = camera.getDirection();

  Vec3f translation = camPos + camDir * m_activeTranslation + m_cursorDisplacement;

  auto transform = translationMatrix4x4(translation) * rotationMatrix4x4(m_activeRotation) *
    scaleMatrix4x4(m_activeScale);

  sysSpatial.setLocalTransform(m_cursorId, transform);
}

EntityId EditorCoreImpl::constructLight()
{
  auto id = m_engine->ecs().idGen().getNewEntityId();
  m_engine->ecs().componentStore().allocate<DSpatial, DDirectionalLight>(id);

  DSpatial spatial{
    .transform = translationMatrix4x4(metresToWorldUnits(Vec3f{ 0.f, 10.f, 10.f })),
    .parent = m_engine->ecs().system<SysSpatial>().root(),
    .enabled = true,
    .aabb{}
  };

  m_engine->ecs().system<SysSpatial>().addEntity(id, spatial);

  auto light = std::make_unique<DDirectionalLight>();
  light->colour = { 1.f, 0.9f, 0.9f };
  light->ambient = 0.4f;
  light->specular = 0.9f;

  m_engine->ecs().system<SysRender3d>().addEntity(id, std::move(light));

  return id;
}

void EditorCoreImpl::onCanvasResize(uint32_t w, uint32_t h)
{
  m_engine->onWindowResize(w, h);
}

void EditorCoreImpl::onKeyDown(KeyboardKey key)
{
  m_inputState.keysPressed.insert(key);
}

void EditorCoreImpl::onKeyUp(KeyboardKey key)
{
  m_inputState.keysPressed.erase(key);
}

void EditorCoreImpl::onMouseScroll(bool up)
{
  const float delta = up ? -0.1f : 0.1f;

  float distance = getCursorDistance();

  if (m_inputState.keysPressed.contains(KeyboardKey::CtrlLeft)) {
    auto& camera = m_engine->ecs().system<SysRender3d>().camera();
    camera.translate(camera.getDirection().normalise() * distance * delta);
    setCursorDistance(distance - distance * delta);

    m_eventEmitter->raise(static_cast<EventId>(Event::CameraMove));
  }
  else {
    setCursorDistance(distance + distance * delta);
  }
}

void EditorCoreImpl::onMouseLeftBtnDown()
{
  m_inputState.mouseButtonsPressed.insert(MouseButton::Left);
}

void EditorCoreImpl::onMouseLeftBtnUp()
{
  m_inputState.mouseButtonsPressed.erase(MouseButton::Left);
}

void EditorCoreImpl::onMouseMove(float x, float y)
{
  m_inputState.mouseX = x;
  m_inputState.mouseY = y;
}

const lithic3d::InputState& EditorCoreImpl::inputState() const
{
  return m_inputState;
}

void EditorCoreImpl::processKeyboardInput()
{
  auto& camera = m_engine->ecs().system<SysRender3d>().camera();

  float metresPerSecond = 6.f;
  float speed = metresToWorldUnits(metresPerSecond) / TICKS_PER_SECOND;
  const auto forward = camera.getDirection();
  const auto right = forward.cross(Vec3f{0, 1, 0});
  Vec3f direction;

  if (m_inputState.keysPressed.contains(KeyboardKey::W)) {
    direction += forward;
  }
  if (m_inputState.keysPressed.contains(KeyboardKey::S)) {
    direction -= forward;
  }
  if (m_inputState.keysPressed.contains(KeyboardKey::D)) {
    direction += right;
  }
  if (m_inputState.keysPressed.contains(KeyboardKey::A)) {
    direction -= right;
  }
  if (m_inputState.keysPressed.contains(KeyboardKey::Q)) {
    direction += { 0, -1, 0 };
  }
  if (m_inputState.keysPressed.contains(KeyboardKey::E)) {
    direction += { 0, 1, 0 };
  }

  if (direction != Vec3f{}) {
    direction = direction.normalise();
    auto delta = direction * speed;

    camera.translate(delta);

    m_eventEmitter->raise(static_cast<EventId>(Event::CameraMove));
  }
}

void EditorCoreImpl::update()
{
  ASSERT(m_engine, "Engine not started");

  m_engine->update(m_inputState, { Systems::Collision });
  positionCursor();
  processKeyboardInput();
}

EditorCoreImpl::~EditorCoreImpl()
{
  cleanUp();
}

} // namespace

EditorCorePtr createEditorCore(const fs::path& projectRoot, WindowDelegate& windowDelegate)
{
  return std::make_unique<EditorCoreImpl>(projectRoot, windowDelegate);
}
