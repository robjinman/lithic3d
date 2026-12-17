#pragma once

#include <filesystem>

namespace lithic3d
{
namespace tools
{

struct SplatMapMaterial
{
  std::filesystem::path texture;
  std::filesystem::path normalMap;
};

struct SplatMap
{
  std::filesystem::path splatMap;
  std::array<SplatMapMaterial, 4> materials;
};

void createWorld(const std::filesystem::path& heightMap, const SplatMap& splatMap,
  uint32_t gridWidth, uint32_t gridHeight, float cellWidth, float cellHeight, float minElevation,
  float maxElevation, float waterLevel, const std::filesystem::path& outputDir);

} // namespace tools
} // namespace lithic3d
