#include "lithic3d/terrain_builder.hpp"
#include "lithic3d/renderables.hpp"
#include "lithic3d/logger.hpp"
#include "lithic3d/game_data_paths.hpp"
#include "lithic3d/render_resource_loader.hpp"
#include "lithic3d/units.hpp"
#include "lithic3d/xml.hpp"
#include "lithic3d/ecs.hpp"
#include "lithic3d/sys_spatial.hpp"
#include "lithic3d/sys_render_3d.hpp"
#include "lithic3d/sys_collision.hpp"
#include "lithic3d/model_loader.hpp"
#include "lithic3d/xml_utils.hpp"
#include "lithic3d/scoped_lock.hpp"
#include <cassert>
#include <unordered_map>
#include <mutex>

namespace fs = std::filesystem;

namespace lithic3d
{

using render::Mesh;
using render::MeshPtr;
using render::MeshHandle;
using render::Material;
using render::MaterialHandle;
using render::Texture;
using render::BufferUsage;
using render::Buffer;
using render::AlignedBytes;

namespace
{

std::string cellName(uint32_t x, uint32_t y)
{
  std::stringstream ss;
  ss << std::setw(3) << std::setfill('0') << x << std::setw(3) << std::setfill('0') << y;
  return ss.str();
}

class TerrainBuilderImpl : public TerrainBuilder
{
  public:
    TerrainBuilderImpl(const Vec2f& cellSizeMetres, Ecs& ecs, ModelLoader& modelLoader,
      RenderResourceLoader& renderResourceLoader, ResourceManager& resourceManager,
      const GameDataPaths& paths, Logger& logger);

    ResourceHandle loadTerrainRegionAsync(uint32_t x, uint32_t y, XmlNodePtr xmlTerrain) override;
    std::vector<EntityId> createEntities(EntityId parentId, ResourceId regionId) override;
    const TerrainPiece& getTerrainPiece(EntityId id) const override;
    const TerrainRegion& getTerrainRegion(ResourceId id) const override;
    void reloadTerrainRegion(ResourceId regionId) override;

  private:
    Logger& m_logger;
    Ecs& m_ecs;
    ModelLoader& m_modelLoader;
    RenderResourceLoader& m_renderResourceLoader;
    ResourceManager& m_resourceManager;
    const GameDataPaths& m_paths;
    std::string m_worldName = "world"; // TODO
    Vec2f m_cellSizeMetres;
    std::mutex m_mutex;
    std::unordered_map<ResourceId, TerrainRegion> m_regions;

    MeshPtr constructLandMesh(const Texture& heightMap, const Recti& rect, bool inverted,
      std::vector<float>& heights, std::vector<bool>& mask, float& maxHeight) const;
    TerrainPiece constructTerrainPieceAsync(uint32_t x, uint32_t y,
      const XmlNode& xmlTerrain) const;
    MeshPtr constructWaterMesh(const Vec2f& cellSize) const;
    ResourceHandle constructWaterModelAsync(const Vec2f& cellSize) const;
    void createLandEntities(EntityId parentId, TerrainRegion& region,
      std::vector<EntityId>& entities);
    EntityId createWaterEntity(EntityId parentId, const TerrainRegion& region);
    void constructTerrainPieceAsync(TerrainPiece& piece) const;
};

TerrainBuilderImpl::TerrainBuilderImpl(const Vec2f& cellSizeMetres, Ecs& ecs,
  ModelLoader& modelLoader, RenderResourceLoader& renderResourceLoader,
  ResourceManager& resourceManager, const GameDataPaths& paths, Logger& logger)
  : m_logger(logger)
  , m_ecs(ecs)
  , m_modelLoader(modelLoader)
  , m_renderResourceLoader(renderResourceLoader)
  , m_resourceManager(resourceManager)
  , m_paths(paths)
  , m_cellSizeMetres(cellSizeMetres)
{
}

const TerrainRegion& TerrainBuilderImpl::getTerrainRegion(ResourceId id) const
{
  MAP_GET(i, m_regions, id);
  return i->second;
}

const TerrainPiece& TerrainBuilderImpl::getTerrainPiece(EntityId id) const
{
  // Naive search

  for (auto& entry : m_regions) {
    for (auto& piece : entry.second.land) {
      if (piece.entityId == id) {
        return piece;
      }
    }
  }

  EXCEPTION(STR("No terrain piece with entity ID " << id));
}

EntityId TerrainBuilderImpl::createWaterEntity(EntityId parentId, const TerrainRegion& region)
{
  auto& sysSpatial = m_ecs.system<SysSpatial>();
  auto& sysRender3d = m_ecs.system<SysRender3d>();

  auto id = m_ecs.idGen().getNewEntityId();

  m_ecs.componentStore().allocate<DSpatial, DModel>(id);

  float cellWidth = metresToWorldUnits(m_cellSizeMetres[0]);
  float cellHeight = metresToWorldUnits(m_cellSizeMetres[1]);

  float waterSurfaceThickness = metresToWorldUnits(0.5f);

  DSpatial spatial{
    .transform = translationMatrix4x4(region.water.position),
    .parent = parentId,
    .enabled = true,
    .aabb = Aabb{
      .min = { 0.f, -0.5f * waterSurfaceThickness, 0.f },
      .max = { cellWidth, 0.5f * waterSurfaceThickness, cellHeight }
    }
  };

  sysSpatial.addEntity(id, spatial);

  DModelPtr render = std::make_unique<DModel>();
  render->model = region.water.model;

  sysRender3d.addEntity(id, std::move(render));

  return id;
}

void TerrainBuilderImpl::createLandEntities(EntityId parentId, TerrainRegion& region,
  std::vector<EntityId>& entities)
{
  auto& sysSpatial = m_ecs.system<SysSpatial>();
  auto& sysRender3d = m_ecs.system<SysRender3d>();
  auto& sysCollision = m_ecs.system<SysCollision>();

  for (auto& piece : region.land) {
    auto pieceId = piece.entityId == NULL_ENTITY_ID ?
      m_ecs.idGen().getNewEntityId() : piece.entityId;

    m_ecs.componentStore().allocate<DSpatial>(pieceId);

    DSpatial spatial{
      .transform = piece.transform,
      .parent = parentId,
      .enabled = true,
      .aabb = Aabb{
        .min = { 0.f, 0.f, 0.f },
        .max = metresToWorldUnits(Vec3f{ 1.f, 1.f, 1.f })
      }
    };

    sysSpatial.addEntity(pieceId, spatial);

    for (auto& chunk : piece.chunks) {
      auto chunkId = m_ecs.idGen().getNewEntityId();
      m_ecs.componentStore().allocate<DSpatial, DModel, DTerrainChunk>(chunkId);

      DSpatial pieceSpatial{
        .transform = translationMatrix4x4(chunk.offset),
        .parent = pieceId,
        .enabled = true,
        .aabb = Aabb{
          .min = { 0.f, 0.f, 0.f },
          .max = chunk.dimensions
        }
      };

      sysSpatial.addEntity(chunkId, pieceSpatial);

      DModelPtr render = std::make_unique<DModel>();
      render->model = chunk.model;

      sysRender3d.addEntity(chunkId, std::move(render));

      DTerrainChunk collision{
        .restitution = 0.1f,   // TODO
        .friction = 0.5f,     // TODO
        // TODO: This copies the height map. Use pointer instead?
        // Alternatively, clear piece.heightMap?
        .heightMap = chunk.heightMap
      };

      sysCollision.addEntity(chunkId, collision);
    }

    piece.entityId = pieceId;
    entities.push_back(pieceId);
  }
}

// First entity ID is water, the rest are land
std::vector<EntityId> TerrainBuilderImpl::createEntities(EntityId parentId, ResourceId regionId)
{
  TerrainRegion* region = nullptr;

  {
    SCOPED_LOCK(m_mutex);
    region = &m_regions.at(regionId);
  }

  region->parentId = parentId;

  std::vector<EntityId> entities;
  entities.push_back(createWaterEntity(parentId, *region));
  createLandEntities(parentId, *region, entities);

  return entities;
}

void TerrainBuilderImpl::reloadTerrainRegion(ResourceId regionId)
{
  auto& sysSpatial = m_ecs.system<SysSpatial>();

  TerrainRegion* region = nullptr;

  {
    SCOPED_LOCK(m_mutex);
    region = &m_regions.at(regionId);
  }

  for (auto& piece : region->land) {
    ASSERT(piece.entityId != NULL_ENTITY_ID,
      "Error reloading terrain; Terrain piece entity does not exist");

    piece.transform = sysSpatial.getLocalTransform(piece.entityId);

    m_ecs.removeEntity(piece.entityId);
    constructTerrainPieceAsync(piece);
  }

  m_resourceManager.waitAll();

  ASSERT(region->parentId != NULL_ENTITY_ID, "Error reloading terrain; Region parent ID not set");

  std::vector<EntityId> entities;
  createLandEntities(region->parentId, *region, entities);
}

MeshPtr TerrainBuilderImpl::constructLandMesh(const Texture& heightMap, const Recti& rect,
  bool inverted, std::vector<float>& heights, std::vector<bool>& mask, float& outMaxHeight) const
{
  ASSERT(heightMap.channels == 1,
    "Height map has " << heightMap.channels << " channels; expected 1");

  assert(heightMap.data.size() == heightMap.width * heightMap.height);
  assert(rect.w <= heightMap.width);
  assert(rect.h <= heightMap.height);
  assert(rect.x + rect.w <= heightMap.width);
  assert(rect.y + rect.h <= heightMap.height);

  uint32_t numVertices = rect.w * rect.h;
  size_t numIndices = 6 * (rect.w - 1) * (rect.h - 1);

  std::vector<Vec3f> positions(numVertices);
  std::vector<Vec3f> normals(numVertices);
  std::vector<Vec2f> texCoords(numVertices);
  std::vector<uint16_t> indices(numIndices);

  heights.resize(numVertices);
  mask.resize(numVertices);

  MeshPtr mesh = std::make_unique<Mesh>();

  mesh->featureSet = render::MeshFeatureSet{
    .vertexLayout = {
      BufferUsage::AttrPosition,
      BufferUsage::AttrNormal,
      BufferUsage::AttrTexCoord,
      BufferUsage::AttrTangent
    },
    .flags =
      bitflag(render::MeshFeatures::IsTerrain) |
      bitflag(render::MeshFeatures::CastsShadow) |
      bitflag(render::MeshFeatures::HasTangents)
  };

  auto calcHeight = [inverted](uint32_t pixelValue) {
    if (inverted) {
      pixelValue = 255 - pixelValue;
    }
    return static_cast<float>(pixelValue) / 255.f;
  };

  float w_rp = 1.f / (heightMap.width - 1);
  float d_rp = 1.f / (heightMap.height - 1);
  float dx = w_rp;
  float dz = d_rp;

  float maxHeight = std::numeric_limits<float>::lowest();

  for (uint32_t i = 0; i < numVertices; ++i) {
    uint32_t chunkPxX = i % rect.w;
    uint32_t chunkPxZ = i / rect.w;
    uint32_t globalPxX = rect.x + chunkPxX;
    uint32_t globalPxZ = rect.y + chunkPxZ;
    float chunkX = dx * chunkPxX;
    float chunkZ = dz * chunkPxZ;

    float height = calcHeight(heightMap.data.at(globalPxZ * heightMap.width + globalPxX));
    if (height > maxHeight) {
      maxHeight = height;
    }

    positions[i] = { chunkX, height, chunkZ };
    texCoords[i] = { w_rp * globalPxX, d_rp * globalPxZ };

    heights[i] = metresToWorldUnits(height);
    mask[i] = true;
  }

  auto chunkToGlobalIndex = [&rect, &heightMap](uint32_t chunkIdx) {
    uint32_t chunkPxX = chunkIdx % rect.w;
    uint32_t chunkPxZ = chunkIdx / rect.w;
    return (rect.y + chunkPxZ) * heightMap.width + (rect.x + chunkPxX);
  };

  size_t indexIdx = 0;
  for (uint32_t chunkPxZ = 1; chunkPxZ < rect.h; ++chunkPxZ) {
    for (uint32_t chunkPxX = 1; chunkPxX < rect.w; ++chunkPxX) {
      uint32_t i = chunkPxZ * rect.w + chunkPxX;

      uint32_t A = i - 1;
      uint32_t B = i;
      uint32_t D = i - rect.w - 1;
      uint32_t C = D + 1;

      uint32_t Ay = heightMap.data.at(chunkToGlobalIndex(A));
      uint32_t By = heightMap.data.at(chunkToGlobalIndex(B));
      uint32_t Cy = heightMap.data.at(chunkToGlobalIndex(C));
      uint32_t Dy = heightMap.data.at(chunkToGlobalIndex(D));

      // TODO: Consider holes that cross chunk boundaries
      if (Ay == 0 && By == 0 && Cy == 0 && Dy == 0) {
        uint32_t E = A + rect.w;
        uint32_t F = E + 1;
        uint32_t G = B + 1;
        uint32_t H = C + 1;
        uint32_t I = C - rect.w;
        uint32_t J = I - 1;
        uint32_t K = D - 1;
        uint32_t L = A - 1;

        positions[A][1] = 0.5f * (positions[E][1] + positions[L][1]);
        positions[B][1] = 0.5f * (positions[F][1] + positions[G][1]);
        positions[C][1] = 0.5f * (positions[H][1] + positions[I][1]);
        positions[D][1] = 0.5f * (positions[J][1] + positions[K][1]);

        heights[A] = metresToWorldUnits(positions[A][1]);
        heights[B] = metresToWorldUnits(positions[B][1]);
        heights[C] = metresToWorldUnits(positions[C][1]);
        heights[D] = metresToWorldUnits(positions[D][1]);

        mask[A] = false;
        mask[B] = false;
        mask[C] = false;
        mask[D] = false;

        // TODO: Remove vertex data?
      }
      else {
        if (inverted) {
          indices[indexIdx++] = C;
          indices[indexIdx++] = B;
          indices[indexIdx++] = A;

          indices[indexIdx++] = D;
          indices[indexIdx++] = C;
          indices[indexIdx++] = A;
        }
        else {
          indices[indexIdx++] = A;
          indices[indexIdx++] = B;
          indices[indexIdx++] = C;

          indices[indexIdx++] = A;
          indices[indexIdx++] = C;
          indices[indexIdx++] = D;
        }
      }

      Vec3f AB = positions[B] - positions[A];
      Vec3f AC = positions[C] - positions[A];
      Vec3f AD = positions[D] - positions[A];

      if (Ay != 0 && Cy != 0) {
        auto abcNormal = AB.cross(AC);
        auto acdNormal = AC.cross(AD);

        if (By != 0 && Dy != 0) {
          normals[A] += abcNormal + acdNormal;
          normals[C] += abcNormal + acdNormal;
        }
        if (By != 0) {
          normals[B] += abcNormal;
        }
        if (Dy != 0) {
          normals[D] += acdNormal;
        }
      }
    }
  }

  for (auto& n : normals) {
    n = n.normalise();
  }

  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{positions}, BufferUsage::AttrPosition});
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{normals}, BufferUsage::AttrNormal});
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{texCoords}, BufferUsage::AttrTexCoord});
  mesh->indexBuffer = Buffer{AlignedBytes{indices}, BufferUsage::Index};

  outMaxHeight = maxHeight;

  computeMeshTangents(*mesh);

  return mesh;
}

MeshPtr TerrainBuilderImpl::constructWaterMesh(const Vec2f& cellSize) const
{
  MeshPtr mesh = std::make_unique<Mesh>();

  mesh->featureSet = render::MeshFeatureSet{
    .vertexLayout = {
      BufferUsage::AttrPosition,
      BufferUsage::AttrNormal,
      BufferUsage::AttrTexCoord
    },
    .flags = 0
  };

  std::vector<Vec3f> positions{
    Vec3f{ 0.f, 0.f, 0.f },
    Vec3f{ cellSize[0], 0.f, 0.f },
    Vec3f{ cellSize[0], 0.f, cellSize[1] },
    Vec3f{ 0.f, 0.f, cellSize[1] }
  };

  std::vector<Vec3f> normals{
    Vec3f{ 0.f, 1.f, 0.f },
    Vec3f{ 0.f, 1.f, 0.f },
    Vec3f{ 0.f, 1.f, 0.f },
    Vec3f{ 0.f, 1.f, 0.f }
  };

  std::vector<Vec2f> texCoords
  {
    Vec2f{ 0.f, 0.f },
    Vec2f{ 1.f, 0.f },
    Vec2f{ 1.f, 1.f },
    Vec2f{ 0.f, 1.f }
  };

  std::vector<uint16_t> indices{
    0, 3, 1,
    3, 2, 1
  };

  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{positions}, BufferUsage::AttrPosition});
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{normals}, BufferUsage::AttrNormal});
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{texCoords}, BufferUsage::AttrTexCoord});
  mesh->indexBuffer = Buffer{AlignedBytes{indices}, BufferUsage::Index};

  return mesh;
}

void smoothHorizontalSeam(Mesh& meshA, const Recti& rectA, Mesh& meshB, const Recti& rectB)
{
  assert(rectA.h == rectB.h);

  auto normalsA = meshA.attributeBuffers.at(1).data.data<Vec3f>();
  auto normalsB = meshB.attributeBuffers.at(1).data.data<Vec3f>();

  for (uint32_t chunkPxZ = 1; chunkPxZ < rectA.h; ++chunkPxZ) {
    uint32_t indexA = chunkPxZ * rectA.w + (rectA.w - 1);
    uint32_t indexB = chunkPxZ * rectB.w + 1;

    uint32_t Ba = indexA;
    uint32_t Ca = indexA - rectA.w;

    uint32_t Ab = indexB - 1;
    uint32_t Db = indexB - rectB.w - 1;

    Vec3f normal0 = (normalsA[Ba] + normalsB[Ab]) * 0.5f;
    Vec3f normal1 = (normalsA[Ca] + normalsB[Db]) * 0.5f;

    normalsA[Ba] = normal0;
    normalsA[Ca] = normal1;
    normalsB[Ab] = normal0;
    normalsB[Db] = normal1;
  }
}

void smoothVerticalSeam(Mesh& meshA, const Recti& rectA, Mesh& meshB, const Recti& rectB)
{
  assert(rectA.w == rectB.w);

  auto normalsA = meshA.attributeBuffers.at(1).data.data<Vec3f>();
  auto normalsB = meshB.attributeBuffers.at(1).data.data<Vec3f>();

  for (uint32_t chunkPxX = 1; chunkPxX < rectA.w; ++chunkPxX) {
    uint32_t indexA = rectA.w * (rectA.h - 1) + chunkPxX;
    uint32_t indexB = rectB.w + chunkPxX;

    uint32_t Aa = indexA - 1;
    uint32_t Ba = indexA;

    uint32_t Cb = indexB - rectB.w;
    uint32_t Db = indexB - rectB.w - 1;

    Vec3f normal0 = (normalsA[Aa] + normalsB[Db]) * 0.5f;
    Vec3f normal1 = (normalsA[Ba] + normalsB[Cb]) * 0.5f;

    normalsA[Aa] = normal0;
    normalsA[Ba] = normal1;
    normalsB[Db] = normal0;
    normalsB[Cb] = normal1;
  }
}

void smoothCornerSeam(Mesh& meshA, const Recti& rectA, Mesh& meshB, const Recti& rectB, Mesh& meshC,
  const Recti& rectC, Mesh& meshD, const Recti& rectD)
{
  auto normalsA = meshA.attributeBuffers.at(1).data.data<Vec3f>();
  auto normalsB = meshB.attributeBuffers.at(1).data.data<Vec3f>();
  auto normalsC = meshC.attributeBuffers.at(1).data.data<Vec3f>();
  auto normalsD = meshD.attributeBuffers.at(1).data.data<Vec3f>();

  // Index of the B vertex from each mesh corner
  uint32_t indexA = rectA.w + rectA.w - 1;
  uint32_t indexB = rectB.w + 1;
  uint32_t indexC = rectC.w * (rectC.h - 1) + 1;
  uint32_t indexD = rectD.w * rectD.h - 1;

  uint32_t Ca = indexA - rectA.w;
  uint32_t Db = indexB - rectB.w - 1;
  uint32_t Ac = indexC - 1;
  uint32_t Bd = indexD;

  Vec3f normal = normalsA[Ca] + normalsB[Db] + normalsC[Ac] + normalsD[Bd];
  normalsA[Ca] = normal;
  normalsB[Db] = normal;
  normalsC[Ac] = normal;
  normalsD[Bd] = normal;
}

void TerrainBuilderImpl::constructTerrainPieceAsync(TerrainPiece& piece) const
{
  // TODO: Magic numbers. Parameterise.
  const int chunkPxW = 20;
  const int chunkPxD = 20;

  piece.chunks.clear();

  //auto pieceDimensionsMetres = constructVec3f(*xmlTerrainPiece.child("dim"));

  //piece.position = metresToWorldUnits(constructVec3f(*xmlTerrainPiece.child("pos")));
  //piece.dimensions = metresToWorldUnits(pieceDimensionsMetres);

  Vec3f dimensions = metresToWorldUnits(Vec3f{ 1.f, 1.f, 1.f });

  const auto cellPath = fs::path{m_worldName} / cellName(piece.cellX, piece.cellY);

  auto heightMapTextureData = m_paths.worldsDir->readFile(cellPath / piece.heightMapFile);
  auto heightMapTexture = render::loadGreyscalePngTexture(heightMapTextureData);

  int heightMapW = heightMapTexture->width;
  int heightMapD = heightMapTexture->height;

  int nChunksX = heightMapW / chunkPxW;
  int nChunksZ = heightMapD / chunkPxD;
  int lastChunkPxW = chunkPxW;
  int lastChunkPxD = chunkPxD;
  if (heightMapW % chunkPxW != 0) {
    ++nChunksX;
    lastChunkPxW = heightMapW % chunkPxW;
  }
  if (heightMapD % chunkPxD != 0) {
    ++nChunksZ;
    lastChunkPxD = heightMapD % chunkPxD;
  }

  render::MaterialFeatureSet materialFeatures{
    .flags =
      bitflag(render::MaterialFeatures::HasTexture) |
      bitflag(render::MaterialFeatures::HasNormalMap)
  };

  auto material = std::make_unique<render::Material>();
  material->featureSet = materialFeatures;
  material->roughnessFactor = 0.99; // TODO: We need separate roughness for each material
  material->splatMap = m_renderResourceLoader.loadTextureAsync(cellPath / piece.splatMapFile, true,
    m_paths.worldsDir);

  for (uint32_t i = 0; i < 4; ++i) {
    auto& texture = piece.splatTextures[i];
    auto& normalMap = piece.splatNormalMaps[i];

    material->textures.push_back(m_renderResourceLoader.loadTextureAsync(texture, true));
    material->normalMaps.push_back(m_renderResourceLoader.loadTextureAsync(normalMap, true));
  }

  auto materialHandle = m_renderResourceLoader.loadMaterialAsync(std::move(material));

  std::vector<MeshPtr> meshes(nChunksX * nChunksZ);
  std::vector<TerrainChunk> chunks(nChunksX * nChunksZ);
  std::vector<Recti> rects(nChunksX * nChunksZ);

  for (int i = 0; i < nChunksX; ++i) {
    for (int j = 0; j < nChunksZ; ++j) {
      uint32_t index = j * nChunksX + i;
      auto& rect = rects[index];
      auto& chunk = chunks[index];

      rect = {
        .x = i * chunkPxW,
        .y = j * chunkPxD,
        .w = i + 1 == nChunksX ? lastChunkPxW : chunkPxW + 1,
        .h = j + 1 == nChunksZ ? lastChunkPxD : chunkPxD + 1,
      };

      // TODO: Multiple terrain LODs

      float maxHeightMetres = 0.f;
      auto mesh = constructLandMesh(*heightMapTexture, rect, piece.inverted,
        chunk.heightMap.data, chunk.heightMap.mask, maxHeightMetres);

      if (i > 0) {
        smoothHorizontalSeam(*meshes[index - 1], rects[index - 1], *mesh, rect);
      }

      if (j > 0) {
        smoothVerticalSeam(*meshes[index - nChunksX], rects[index - nChunksX], *mesh, rect);
      }

      if (i > 0 && j > 0) {
        uint32_t aIdx = index - 1;
        uint32_t cIdx = index - nChunksX;
        uint32_t dIdx = cIdx - 1;
        smoothCornerSeam(*meshes[aIdx], rects[aIdx], *mesh, rect, *meshes[cIdx], rects[cIdx],
          *meshes[dIdx], rects[dIdx]);
      }

      meshes[index] = std::move(mesh);

      float x = (dimensions[0] * rect.x) / (heightMapW - 1);
      float z = (dimensions[2] * rect.y) / (heightMapD - 1);

      chunk.offset = Vec3f{ x, 0.f, z } - dimensions * 0.5f;
      chunk.dimensions[0] = (dimensions[0] * (rect.w - 1)) / (heightMapW - 1);
      chunk.dimensions[1] = metresToWorldUnits(maxHeightMetres);
      chunk.dimensions[2] = (dimensions[2] * (rect.h - 1)) / (heightMapD - 1);
      chunk.heightMap.inverted = piece.inverted;
      chunk.heightMap.widthPx = rect.w;
      chunk.heightMap.heightPx = rect.h;
      chunk.heightMap.width = chunk.dimensions[0];
      chunk.heightMap.height = chunk.dimensions[2];
    }
  }

  for (int i = 0; i < nChunksX; ++i) {
    for (int j = 0; j < nChunksZ; ++j) {
      uint32_t index = j * nChunksX + i;
      auto& chunk = chunks[index];

      auto submodel = std::make_unique<Submodel>();
      submodel->lods = { m_renderResourceLoader.loadMeshAsync(std::move(meshes[index])) };
      submodel->material = materialHandle;

      auto model = std::make_unique<Model>();
      model->submodels.push_back(std::move(submodel));

      chunk.model = m_modelLoader.loadModelAsync(std::move(model));

      piece.chunks.push_back(chunk);
    }
  }
}

TerrainPiece TerrainBuilderImpl::constructTerrainPieceAsync(uint32_t x, uint32_t y,
  const XmlNode& xmlTerrainPiece) const
{
  TerrainPiece piece;
  piece.cellX = x;
  piece.cellY = y;
  piece.inverted = xmlTerrainPiece.attribute("inverted") == "true";
  piece.heightMapFile = xmlTerrainPiece.attribute("height_map");

  piece.transform = constructTransform(*xmlTerrainPiece.child("transform"));

  auto& xmlSplatMap = *xmlTerrainPiece.child("splat_map");
  piece.splatMapFile = xmlSplatMap.attribute("file");

  int i = 0;
  for (auto& xmlMaterial : xmlSplatMap) {
    ASSERT(i < 4, "Too many splat materials");

    piece.splatTextures[i] = xmlMaterial.attribute("colour");
    piece.splatNormalMaps[i] = xmlMaterial.attribute("normal");

    ++i;
  }

  constructTerrainPieceAsync(piece);

  return piece;
}

ResourceHandle TerrainBuilderImpl::constructWaterModelAsync(const Vec2f& cellSize) const
{
  auto material = std::make_unique<render::Material>();
  material->featureSet = {
    .flags = bitflag(render::MaterialFeatures::IsWater) |
      bitflag(render::MaterialFeatures::HasTransparency)
  };
  material->colour = { 0.15f, 0.2f, 0.6f, 0.6f };

  auto mesh = constructWaterMesh(cellSize);

  auto submodel = std::make_unique<Submodel>();
  submodel->lods = { m_renderResourceLoader.loadMeshAsync(std::move(mesh)) };
  submodel->material = m_renderResourceLoader.loadMaterialAsync(std::move(material));

  auto model = std::make_unique<Model>();
  model->submodels.push_back(std::move(submodel));

  return m_modelLoader.loadModelAsync(std::move(model));
}

// TODO: Cache meshes
ResourceHandle TerrainBuilderImpl::loadTerrainRegionAsync(uint32_t x, uint32_t y,
  XmlNodePtr xmlTerrain)
{
  auto loader = [this, x, y, xmlTerrain = std::move(xmlTerrain)](ResourceId id) mutable {
    Vec2f cellSizeWorld = metresToWorldUnits(m_cellSizeMetres);

    TerrainRegion region;

    for (auto& xmlTerrainPiece : *xmlTerrain) {
      region.land.push_back(constructTerrainPieceAsync(x, y, xmlTerrainPiece));
    }

    float waterLevel = metresToWorldUnits(std::stof(xmlTerrain->attribute("water_level")));

    region.water = {
      .position = { x * cellSizeWorld[0], waterLevel, y * cellSizeWorld[1] },
      .model = constructWaterModelAsync(m_cellSizeMetres)
    };

    {
      SCOPED_LOCK(m_mutex);
      m_regions.insert({ id, std::move(region) });
    }

    return ManagedResource{
      .unloader = [this](ResourceId id) {
        SCOPED_LOCK(m_mutex);
        m_regions.erase(id);
      }
    };
  };

  return m_resourceManager.loadResource(std::move(loader));
}

} // namespace

TerrainBuilderPtr createTerrainBuilder(const Vec2f& cellSizeMetres, Ecs& ecs,
  ModelLoader& modelLoader, RenderResourceLoader& renderResourceLoader,
  ResourceManager& resourceManager, const GameDataPaths& paths, Logger& logger)
{
  return std::make_unique<TerrainBuilderImpl>(cellSizeMetres, ecs, modelLoader,
    renderResourceLoader, resourceManager, paths, logger);
}

} // namespace lithic3d
