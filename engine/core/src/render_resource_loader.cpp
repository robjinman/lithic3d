#include "lithic3d/render_resource_loader.hpp"
#include "lithic3d/game_data_paths.hpp"
#include "lithic3d/trace.hpp"
#include "lithic3d/logger.hpp"
#include "lithic3d/strings.hpp"
#include "lithic3d/scoped_lock.hpp"
#include <unordered_map>
#include <mutex>

namespace lithic3d
{

namespace fs = std::filesystem;

using render::MeshPtr;
using render::MeshHandle;
using render::MaterialPtr;
using render::MaterialHandle;

namespace
{

class RenderResourceLoaderImpl : public RenderResourceLoader
{
  public:
    RenderResourceLoaderImpl(ResourceManager& resourceManager, const GameDataPaths& paths,
      render::Renderer& renderer, Logger& logger);

    ResourceHandle loadTextureAsync(const fs::path& path, bool genMipmaps,
      DirectoryPtr directory) override;
    ResourceHandle loadNormalMapAsync(const fs::path& path, bool genMipmaps) override;
    ResourceHandle loadCubeMapAsync(const std::array<fs::path, 6>& paths) override;
    MaterialHandle loadMaterialAsync(render::MaterialPtr material) override;
    MeshHandle loadMeshAsync(render::MeshPtr mesh) override;
    ResourceHandle loadVideoSurfaceAsync(Vec2i resolution) override;

    bool hasMaterial(const std::string& name) const override;
    bool hasTexture(const fs::path& path) const override;

    ResourceHandle getMaterialHandle(const std::string& name) const override;
    ResourceHandle getTextureHandle(const fs::path& path) const override;

    ~RenderResourceLoaderImpl() override;

  private:
    Logger& m_logger;
    ResourceManager& m_resourceManager;
    const GameDataPaths& m_paths;
    render::Renderer& m_renderer;
    std::unordered_map<std::string, ResourceId> m_materials;
    std::unordered_map<fs::path, ResourceId> m_textures;
    std::unordered_map<fs::path, ResourceId> m_videos;
    mutable std::mutex m_mutex;

    ResourceHandle loadTextureAsync(const fs::path& path, bool genMipmaps, DirectoryPtr directory,
      bool isNormalMap);
};

RenderResourceLoaderImpl::RenderResourceLoaderImpl(ResourceManager& resourceManager,
  const GameDataPaths& paths, render::Renderer& renderer, Logger& logger)
  : m_logger(logger)
  , m_resourceManager(resourceManager)
  , m_paths(paths)
  , m_renderer(renderer)
{}

bool RenderResourceLoaderImpl::hasMaterial(const std::string& name) const
{
  SCOPED_LOCK(m_mutex);
  return m_materials.contains(name);
}

bool RenderResourceLoaderImpl::hasTexture(const fs::path& path) const
{
  SCOPED_LOCK(m_mutex);
  return m_textures.contains(path);
}

ResourceHandle RenderResourceLoaderImpl::getMaterialHandle(const std::string& name) const
{
  SCOPED_LOCK(m_mutex);

  auto i = m_materials.find(name);
  ASSERT(i != m_materials.end(), "No material with name '" << name << "' loaded");
  return m_resourceManager.getHandle(i->second);
}

ResourceHandle RenderResourceLoaderImpl::getTextureHandle(const fs::path& path) const
{
  SCOPED_LOCK(m_mutex);

  auto i = m_textures.find(path);
  ASSERT(i != m_textures.end(), "No texture with path '" << path << "' loaded");
  return m_resourceManager.getHandle(i->second);
}

ResourceHandle RenderResourceLoaderImpl::loadTextureAsync(const fs::path& path, bool genMipmaps,
  DirectoryPtr directory)
{
  DBG_TRACE(m_logger);

  return loadTextureAsync(path, genMipmaps, directory, false);
}

ResourceHandle RenderResourceLoaderImpl::loadNormalMapAsync(const fs::path& path, bool genMipmaps)
{
  DBG_TRACE(m_logger);

  return loadTextureAsync(path, genMipmaps, nullptr, true);
}

ResourceHandle RenderResourceLoaderImpl::loadTextureAsync(const fs::path& path, bool genMipmaps,
  DirectoryPtr directory, bool isNormalMap)
{
  DBG_TRACE(m_logger);

  {
    SCOPED_LOCK(m_mutex);
    auto i = m_textures.find(path);
    if (i != m_textures.end()) {
      m_logger.info(STR("Texture " << path << " already loaded"));
      return m_resourceManager.getHandle(i->second);
    }
  }

  auto loaderFn = [this, path, directory, genMipmaps, isNormalMap](ResourceId id) {
    DBG_TRACE(m_logger);

    bool isPng = path.extension() == ".png";

    auto data = (directory ? directory : m_paths.texturesDir)->readFile(path);
    auto texture = isPng ? render::loadRgbaPngTexture(data) : render::loadRgbaKtxTexture(data);

    if (isNormalMap) {
      m_renderer.addNormalMap(id, std::move(texture), genMipmaps);
    }
    else {
      m_renderer.addTexture(id, std::move(texture), genMipmaps);
    }

    {
      SCOPED_LOCK(m_mutex);
      m_textures.insert({ path, id });
    }

    return ManagedResource{
      .unloader = [this, path](ResourceId id) {
        DBG_TRACE(m_logger);
        m_renderer.removeTexture(id);

        {
          SCOPED_LOCK(m_mutex);
          m_textures.erase(path);
        }
      }
    };
  };

  return m_resourceManager.loadResource(std::move(loaderFn));
}

ResourceHandle RenderResourceLoaderImpl::loadCubeMapAsync(
  const std::array<fs::path, 6>& paths)
{
  DBG_TRACE(m_logger);

  return m_resourceManager.loadResource([this, paths](ResourceId id) {
    DBG_TRACE(m_logger);

    std::array<render::TexturePtr, 6> textures;

    for (size_t i = 0; i < 6; ++i) {
      auto data = m_paths.texturesDir->readFile(paths[i]);
      bool isPng = paths[i].extension() == ".png";
      textures[i] = isPng ? render::loadRgbaPngTexture(data) : render::loadRgbaKtxTexture(data);
    }

    m_renderer.addCubeMap(id, std::move(textures));

    return ManagedResource{
      .unloader = [this](ResourceId id) {
        DBG_TRACE(m_logger);
        m_renderer.removeCubeMap(id);
      }
    };
  });
}

MaterialHandle RenderResourceLoaderImpl::loadMaterialAsync(MaterialPtr material)
{
  DBG_TRACE(m_logger);

  auto features = material->featureSet;

  auto loader = [this, m = std::move(material)](ResourceId id) mutable {
    DBG_TRACE(m_logger);

    m_renderer.addMaterial(id, std::move(m));

    return ManagedResource{
      .unloader = [this](ResourceId id) {
        DBG_TRACE(m_logger);
        m_renderer.removeMaterial(id);
      }
    };
  };

  return MaterialHandle{
    .resource = m_resourceManager.loadResource(std::move(loader)),
    .features = features
  };
}

ResourceHandle RenderResourceLoaderImpl::loadVideoSurfaceAsync(Vec2i resolution)
{
  DBG_TRACE(m_logger);

  auto texture = m_resourceManager.loadResource([this, resolution](ResourceId id) {
    DBG_TRACE(m_logger);

    m_renderer.addVideoSurface(id, resolution);

    return ManagedResource{
      .unloader = [this](ResourceId id) {
        DBG_TRACE(m_logger);
        m_renderer.removeVideoSurface(id);
      }
    };
  });

  return m_resourceManager.loadResource([this, texture](ResourceId id) {
    DBG_TRACE(m_logger);

    auto material = std::make_unique<render::Material>();
    material->featureSet.flags.set(render::MaterialFeatures::IsVideo);
    material->textures = { texture };

    m_renderer.addMaterial(id, std::move(material));

    return ManagedResource{
      .unloader = [this](ResourceId id) {
        DBG_TRACE(m_logger);
        m_renderer.removeMaterial(id);
      }
    };
  });
}

MeshHandle RenderResourceLoaderImpl::loadMeshAsync(MeshPtr mesh)
{
  DBG_TRACE(m_logger);

  auto features = mesh->featureSet;

  auto loader = [this, m = std::move(mesh)](ResourceId id) mutable {
    DBG_TRACE(m_logger);

    m_renderer.addMesh(id, std::move(m));

    return ManagedResource{
      .unloader = [this](ResourceId id) {
        DBG_TRACE(m_logger);
        m_renderer.removeMesh(id);
      }
    };
  };

  return MeshHandle{
    .resource = m_resourceManager.loadResource(std::move(loader)),
    .features = features
  };
}

RenderResourceLoaderImpl::~RenderResourceLoaderImpl()
{
  DBG_TRACE(m_logger);
  m_resourceManager.waitAll();
}

} // namespace

RenderResourceLoaderPtr createRenderResourceLoader(ResourceManager& resourceManager,
  const GameDataPaths& paths, render::Renderer& renderer, Logger& logger)
{
  return std::make_unique<RenderResourceLoaderImpl>(resourceManager, paths, renderer, logger);
}

} // lithic3d
