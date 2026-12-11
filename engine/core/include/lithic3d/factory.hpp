#pragma once

#include "renderables.hpp"
#include "entity_id.hpp"
#include <filesystem>

namespace lithic3d
{

class Factory
{
  public:
    virtual EntityId createShape(EntityId parentId, render::MeshPtr mesh, const Vec4f& colour) = 0;
    virtual EntityId createShape(EntityId parentId, render::MeshPtr mesh,
      render::MaterialHandle material) = 0;
    // TODO: genMipmaps only applicable to PNG textures. Create PNG/KTX versions?
    virtual render::MaterialHandle createMaterialAsync(const std::filesystem::path& texture,
      bool genMipmaps) = 0;
    virtual render::MaterialHandle createMaterialAsync(const std::filesystem::path& texture,
      const std::filesystem::path& normalMap, bool genMipmaps) = 0;
    virtual EntityId createStaticCuboid(EntityId parentId, const Vec3f& sizeInMetres,
      render::MaterialHandle material, float restitution, float friction) = 0;
    virtual EntityId createDynamicCuboid(EntityId parentId, const Vec3f& sizeInMetres,
      render::MaterialHandle material, float inverseMass, float restitution, float friction) = 0;
    virtual EntityId createVideoPane(EntityId parentId, const std::vector<char>& videoData,
      const Rectf& rect) = 0;

    virtual ~Factory() = default;
};

using FactoryPtr = std::unique_ptr<Factory>;

class Ecs;
class ModelLoader;
class RenderResourceLoader;

FactoryPtr createFactory(Ecs& ecs, ModelLoader& modelLoader,
  RenderResourceLoader& renderResourceLoader);

}
