#include <lithic3d/lithic3d.hpp>

using namespace lithic3d;
using namespace lithic3d::render;

namespace
{

class Demo : public Game
{
  public:
    Demo(Engine& engine);

    float gameViewportAspectRatio() const override { return 1.4f; }
    void onKeyDown(KeyboardKey key) override;
    void onKeyUp(KeyboardKey) override {}
    void onButtonDown(GamepadButton) override {}
    void onButtonUp(GamepadButton) override {}
    void onMouseButtonDown() override {}
    void onMouseButtonUp() override {}
    void onMouseMove(const Vec2f&, const Vec2f&) override {}
    void onLeftStickMove(const Vec2f&) override {}
    void onRightStickMove(const Vec2f&) override {}
    void onWindowResize(uint32_t, uint32_t) override {}
    void hideMobileControls() override {}
    void showMobileControls() override {}
    bool update() override;

  private:
    Engine& m_engine;
    FactoryPtr m_factory;
    EntityId m_video = NULL_ENTITY_ID;

    EntityId constructLight();
    EntityId constructVideo();
    EntityId constructCaption();
};

Demo::Demo(Engine& engine)
  : m_engine(engine)
{
  m_factory = createFactory(m_engine.ecs(), m_engine.modelLoader(),
    m_engine.renderResourceLoader());

  auto camPos = metresToWorldUnits(Vec3f{ 0.f, 0.f, 10.f });
  m_engine.ecs().system<SysRender3d>().camera().setPosition(camPos);

  constructLight();
  m_video = constructVideo();
  constructCaption();

  m_engine.ecs().system<SysRender2d>().playVideo(m_video, true);
}

EntityId Demo::constructLight()
{
  auto id = m_engine.ecs().idGen().getNewEntityId();
  m_engine.ecs().componentStore().allocate<DSpatial, DDirectionalLight>(id);

  DSpatial spatial{
    .transform = translationMatrix4x4(metresToWorldUnits(Vec3f{ 5.f, 5.f, 2.f })),
    .parent = m_engine.ecs().system<SysSpatial>().root(),
    .enabled = true,
    .aabb{}
  };

  m_engine.ecs().system<SysSpatial>().addEntity(id, spatial);

  auto light = std::make_unique<DDirectionalLight>();
  light->colour = { 1.f, 0.9f, 0.9f };
  light->ambient = 0.4f;
  light->specular = 0.9f;

  m_engine.ecs().system<SysRender3d>().addEntity(id, std::move(light));

  return id;
}

EntityId Demo::constructVideo()
{
  auto& sysSpatial = m_engine.ecs().system<SysSpatial>();

  auto videoData = m_engine.fileSystem().appDataDirectory()->readFile("videos/video.ogv");
  Rectf rect{
    .x = 0.f,
    .y = 0.f,
    .w = 1.f,
    .h = 0.7f
  };

  return m_factory->createVideoPane(sysSpatial.root(), videoData, rect);
}

EntityId Demo::constructCaption()
{
  auto& sysSpatial = m_engine.ecs().system<SysSpatial>();
  auto& sysRender2d = m_engine.ecs().system<SysRender2d>();

  auto id = m_engine.ecs().idGen().getNewEntityId();
  m_engine.ecs().componentStore().allocate<DSpatial, DText>(id);

  DSpatial spatial{
    .transform = screenSpaceTransform({ 0.15f, 0.2f }, { 0.05f, 0.1f }),
    .parent = sysSpatial.root(),
    .enabled = true,
    .aabb{}
  };

  sysSpatial.addEntity(id, spatial);

  DText render{
    .scissor = 0,
    .material = m_factory->createMaterialAsync("fonts.png", false).wait(),
    .textureRect = {
      .x = pxToUvX(768.f, 1024.f),
      .y = pxToUvY(0.f, 256.f, 256.f),
      .w = pxToUvW(256.f, 1024.f),
      .h = pxToUvH(256.f, 256.f)
    },
    .text = "Welcome to Lithic3D!",
    .zIndex = 5,
    .colour = { 1.f, 1.f, 1.f, 1.f }
  };

  sysRender2d.addEntity(id, render);

  return id;
}

bool Demo::update()
{
  m_engine.update({});

  return true;
}

void Demo::onKeyDown(KeyboardKey key)
{
  auto& sysRender2d = m_engine.ecs().system<SysRender2d>();

  switch (key) {
    case KeyboardKey::F: {
      m_engine.logger().info(STR("Simulation thread tick rate: " << m_engine.measuredTickRate()));
      m_engine.logger().info(STR("Render thread frame rate: " << m_engine.renderer().frameRate()));
      break;
    }
    case KeyboardKey::S: {
      sysRender2d.stopVideo(m_video);
      break;
    }
    case KeyboardKey::R: {
      sysRender2d.restartVideo(m_video);
      break;
    }
    case KeyboardKey::P: {
      sysRender2d.playVideo(m_video, false);
      break;
    }
    case KeyboardKey::L: {
      sysRender2d.playVideo(m_video, true);
      break;
    }
    default: break;
  }
}

} // namespace

GameConfig getGameConfig()
{
  return {
    .appDisplayName = "Lithic3D Demo - Video",
    .appShortName = "video",
    .vendorShortName = "freeholdapps",
    .windowW = 640,
    .windowH = 480,
    .fullscreenResolutionW = 1920,
    .fullscreenResolutionH = 1080,
    .aspectRatio = 64.f / 48.f,
    .captureMouse = false,
    .paths{},
    .features{},
    .drawDistance = 1000.f
  };
}

GamePtr createGame(Engine& engine)
{
  return std::make_unique<Demo>(engine);
}
