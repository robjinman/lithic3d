#include "lithic3d/renderables.hpp"
#include "lithic3d/utils.hpp"
#include "lithic3d/exception.hpp"
#include "lithic3d/file_system.hpp"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <fstream>
#include <set>

namespace lithic3d
{

std::ostream& operator<<(std::ostream& stream, const render::MeshFeatureSet& features)
{
  stream << features.vertexLayout << std::endl;
  stream << features.flags;

  return stream;
}

std::ostream& operator<<(std::ostream& stream, const render::MaterialFeatureSet& features)
{
  stream << features.flags;

  return stream;
}

namespace render
{
namespace
{

TexturePtr loadTexture(const std::vector<char>& data, int stbPixelLayout)
{
  int width = 0;
  int height = 0;
  int channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data.data()),
    static_cast<int>(data.size()), &width, &height, &channels, stbPixelLayout);

  if (!pixels) {
    EXCEPTION("Failed to load texture image");
  }

  TexturePtr texture = std::make_unique<Texture>();
  texture->format = TextureFormat::RGBA_RAW;
  texture->width = width;
  texture->height = height;
  texture->channels = channels;
  texture->data.resize(width * height * channels);
  memcpy(texture->data.data(), pixels, width * height * channels);

  stbi_image_free(pixels);

  return texture;
}

} // namespace

TexturePtr loadRgbaPngTexture(const std::vector<char>& data)
{
  return loadTexture(data, STBI_rgb_alpha);
}

TexturePtr loadRgbaKtxTexture(const std::vector<char>& data)
{
  TexturePtr texture = std::make_unique<Texture>();
  texture->format = TextureFormat::KTX;
  texture->data.resize(data.size());
  std::memcpy(texture->data.data(), data.data(), data.size());

  return texture;
}

TexturePtr loadGreyscalePngTexture(const std::vector<char>& data)
{
  return loadTexture(data, STBI_grey);
}

// TODO: Remove duplication
const Buffer& getBuffer(const std::vector<Buffer>& buffers, BufferUsage usage)
{
  auto i = std::find_if(buffers.begin(), buffers.end(), [usage](const Buffer& buffer) {
    return buffer.usage == usage;
  });
  DBG_ASSERT(i != buffers.end(), "Mesh does not contain buffer of that type");
  return *i;
}

Buffer& getBuffer(std::vector<Buffer>& buffers, BufferUsage usage)
{
  auto i = std::find_if(buffers.begin(), buffers.end(), [usage](const Buffer& buffer) {
    return buffer.usage == usage;
  });
  DBG_ASSERT(i != buffers.end(), "Mesh does not contain buffer of that type");
  return *i;
}

// Size is in metres. Mesh data is in metres and scaled by SysRender3d when sent to the renderer.
MeshPtr cuboid(const Vec3f& size, const Vec2f& textureSize)
{
  float W = size[0];
  float H = size[1];
  float D = size[2];

  float w = W / 2.f;
  float h = H / 2.f;
  float d = D / 2.f;

  float u = textureSize[0];
  float v = textureSize[1];

  MeshPtr mesh = std::make_unique<Mesh>();
  mesh->featureSet = MeshFeatureSet{
    .vertexLayout = {
      BufferUsage::AttrPosition,
      BufferUsage::AttrNormal,
      BufferUsage::AttrTexCoord
    },
    .flags{}
  };
  // Viewed from above
  //
  // A +---+ B
  //   |   |
  // D +---+ C
  //
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{
    std::vector<Vec3f>{
      // Bottom face
      { -w, -h, -d }, // A  0
      { w, -h, -d },  // B  1
      { w, -h, d },   // C  2
      { -w, -h, d },  // D  3

      // Top face
      { -w, h, d },   // D' 4
      { w, h, d },    // C' 5
      { w, h, -d },   // B' 6
      { -w, h, -d },  // A' 7

      // Right face
      { w, -h, d },   // C  8
      { w, -h, -d },  // B  9
      { w, h, -d },   // B' 10
      { w, h, d },    // C' 11

      // Left face
      { -w, -h, -d }, // A  12
      { -w, -h, d },  // D  13
      { -w, h, d },   // D' 14
      { -w, h, -d },  // A' 15

      // Far face
      { -w, -h, -d }, // A  16
      { -w, h, -d },  // A' 17
      { w, h, -d },   // B' 18
      { w, -h, -d },  // B  19

      // Near face
      { -w, -h, d },  // D  20
      { w, -h, d },   // C  21
      { w, h, d },    // C' 22
      { -w, h, d }    // D' 23
    }}, BufferUsage::AttrPosition
  });
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{
    std::vector<Vec3f>{
      // Bottom face
      { 0, -1, 0 },   // A  0
      { 0, -1, 0 },   // B  1
      { 0, -1, 0 },   // C  2
      { 0, -1, 0 },   // D  3

      // Top face
      { 0, 1, 0 },    // D' 4
      { 0, 1, 0 },    // C' 5
      { 0, 1, 0 },    // B' 6
      { 0, 1, 0 },    // A' 7

      // Right face
      { 1, 0, 0 },    // C  8
      { 1, 0, 0 },    // B  9
      { 1, 0, 0 },    // B' 10
      { 1, 0, 0 },    // C' 11

      // Left face
      { -1, 0, 0 },   // A  12
      { -1, 0, 0 },   // D  13
      { -1, 0, 0 },   // D' 14
      { -1, 0, 0 },   // A' 15

      // Far face
      { 0, 0, -1 },   // A  16
      { 0, 0, -1 },   // A' 17
      { 0, 0, -1 },   // B' 18
      { 0, 0, -1 },   // B  19

      // Near face
      { 0, 0, 1 },    // D  20
      { 0, 0, 1 },    // C  21
      { 0, 0, 1 },    // C' 22
      { 0, 0, 1 }     // D' 23
    }}, BufferUsage::AttrNormal
  });
  mesh->attributeBuffers.emplace_back(Buffer{AlignedBytes{
    std::vector<Vec2f>{
      // Bottom face
      { 0, 0 },         // A  0
      { W / u, 0 },     // B  1
      { W / u, D / v }, // C  2
      { 0, D / v },     // D  3

      // Top face
      { 0, D / v },     // D' 4
      { W / u, D / v }, // C' 5
      { W / u, 0 },     // B' 6
      { 0, 0 },         // A' 7

      // Right face
      { D / u, 0 },     // C  8
      { 0, 0 },         // B  9
      { 0, H / v },     // B' 10
      { D / u, H / v }, // C' 11

      // Left face
      { 0, 0 },         // A  12
      { D / u, 0 },     // D  13
      { D / u, H / v }, // D' 14
      { 0, H / v },     // A' 15

      // Far face
      { 0, 0 },         // A  16
      { 0, H / v },     // A' 17
      { W / u, H / v }, // B' 18
      { W / u, 0 },     // B  19

      // Near face
      { 0, 0 },         // D  20
      { W / u, 0 },     // C  21
      { W / u, H / v }, // C' 22
      { 0, H / v }      // D' 23
    }}, BufferUsage::AttrTexCoord
  });
  mesh->indexBuffer = Buffer{AlignedBytes{
    std::vector<uint16_t>{
      0, 1, 2, 0, 2, 3,         // Bottom face
      4, 5, 6, 4, 6, 7,         // Top face
      8, 9, 10, 8, 10, 11,      // Left face
      12, 13, 14, 12, 14, 15,   // Right face
      16, 17, 18, 16, 18, 19,   // Near face
      20, 21, 22, 20, 22, 23    // Far face
    }}, BufferUsage::Index
  };

  return mesh;
}

void computeMeshTangents(Mesh& mesh)
{
  auto& posBuffer = getBuffer(mesh.attributeBuffers, BufferUsage::AttrPosition);
  auto& uvBuffer = getBuffer(mesh.attributeBuffers, BufferUsage::AttrTexCoord);

  auto positions = posBuffer.data.data<Vec3f>();
  auto texCoords = uvBuffer.data.data<Vec2f>();
  auto indices = mesh.indexBuffer.data.data<uint16_t>();

  DBG_ASSERT(positions.size() == texCoords.size(), "Expected equal number of positions and UVs");
  DBG_ASSERT(indices.size() % 3 == 0, "Expected indices buffer size to be multiple of 3");

  std::vector<Vec3f> tangents(positions.size());

  size_t n = indices.size();
  for (size_t i = 0; i < n; i += 3) {
    uint16_t aIdx = indices[i];
    uint16_t bIdx = indices[i + 1];
    uint16_t cIdx = indices[i + 2];

    auto& posA = positions[aIdx];
    auto& posB = positions[bIdx];
    auto& posC = positions[cIdx];

    auto& uvA = texCoords[aIdx];
    auto& uvB = texCoords[bIdx];
    auto& uvC = texCoords[cIdx];

    // TODO: Simplify. Don't need the bitangent

    Mat2x2f M = inverse(Mat2x2f{
      uvB[0] - uvA[0], uvC[0] - uvB[0],
      uvB[1] - uvA[1], uvC[1] - uvB[1]
    });

    Vec3f E = posB - posA;
    Vec3f F = posC - posB;

    Mat3x2f EF{
      E[0], F[0],
      E[1], F[1],
      E[2], F[2]
    };

    Mat3x2f TB = EF * M;

    Vec3f T{ TB.at(0, 0), TB.at(1, 0), TB.at(2, 0) };

    tangents[aIdx] += T;
    tangents[bIdx] += T;
    tangents[cIdx] += T;
  }

  mesh.attributeBuffers.push_back(Buffer{AlignedBytes{tangents}, BufferUsage::AttrTangent});
}

MeshPtr capsule(float height, float radius)
{
  // TODO
  return cylinder(height, radius, false);
}

MeshPtr sphere(float radius)
{
  const int numLats = 16;
  const int numLongs = 16;

  MeshPtr mesh = std::make_unique<Mesh>();
  mesh->featureSet = MeshFeatureSet{
    .vertexLayout = {
      BufferUsage::AttrPosition,
      BufferUsage::AttrNormal,
      BufferUsage::AttrTexCoord
    },
    .flags{}
  };

  std::vector<Vec3f> positions;
  std::vector<Vec3f> normals;
  std::vector<Vec2f> texCoords;
  std::vector<uint16_t> indices;

  float dThetaX = 2.f * PIf / numLongs;
  float dThetaY = PIf / numLats;

  Mat3x3f nextLat = rotationMatrix3x3({ 0.f, 0.f, dThetaY });
  Mat3x3f nextLong = rotationMatrix3x3({ 0.f, dThetaX, 0.f });

  Vec3f v{ 0.f, radius, 0.f };

  for (uint16_t j = 0; j < numLats + 1; ++j) {
    for (uint16_t i = 0; i < numLongs + 1; ++i) {
      uint16_t idx = static_cast<uint16_t>(positions.size());

      positions.push_back(v);
      normals.push_back(v.normalise());
      texCoords.push_back({
        static_cast<float>(i) / numLongs,
        static_cast<float>(j) / numLats
      });

      if (i == numLongs) {
        continue;
      }

      if (j == 1) {
        //    A     .
        //  /   \   .
        // B --- C  .

        uint16_t A = idx - numLongs - 1;
        uint16_t B = idx;
        uint16_t C = idx + 1;

        indices.push_back(A);
        indices.push_back(B);
        indices.push_back(C);
      }
      else if (j == numLats) {
        // A --- B  .
        //  \   /   .
        //    C     .

        uint16_t A = idx - numLongs - 1;
        uint16_t B = A + 1;
        uint16_t C = idx;

        indices.push_back(A);
        indices.push_back(C);
        indices.push_back(B);
      }
      else if (j > 0) {
        // A -- B   .
        // |    |   .
        // C -- D   .

        uint16_t A = idx - numLongs - 1;
        uint16_t B = A + 1;
        uint16_t C = idx;
        uint16_t D = idx + 1;

        indices.push_back(A);
        indices.push_back(C);
        indices.push_back(D);

        indices.push_back(A);
        indices.push_back(D);
        indices.push_back(B);
      }

      v = nextLong * v;
    }

    v = nextLat * v;
  }

  mesh->attributeBuffers.push_back(Buffer{AlignedBytes{positions}, BufferUsage::AttrPosition});
  mesh->attributeBuffers.push_back(Buffer{AlignedBytes{normals}, BufferUsage::AttrNormal});
  mesh->attributeBuffers.push_back(Buffer{AlignedBytes{texCoords}, BufferUsage::AttrTexCoord});
  mesh->indexBuffer = Buffer{AlignedBytes{indices}, BufferUsage::Index};

  return mesh;
}

MeshPtr cylinder(float height, float radius, bool withClosedEnds)
{
  const int sides = 16;

  MeshPtr mesh = std::make_unique<Mesh>();
  mesh->featureSet = MeshFeatureSet{
    .vertexLayout = {
      BufferUsage::AttrPosition,
      BufferUsage::AttrNormal,
      BufferUsage::AttrTexCoord
    },
    .flags{}
  };

  std::vector<Vec3f> positions;
  std::vector<Vec3f> normals;
  std::vector<Vec2f> texCoords;
  std::vector<uint16_t> indices;

  float y0 = -height * 0.5f;
  float y1 = height * 0.5;

  for (int i = 0; i < sides; ++i) {
    float theta0 = 2.f * PIf * (static_cast<float>(i) / sides);
    float theta1 = 2.f * PIf * (static_cast<float>(i + 1) / sides);

    float x0 = radius * cosf(theta0);
    float x1 = radius * cosf(theta1);

    float z0 = radius * sinf(theta0);
    float z1 = radius * sinf(theta1);

    uint16_t idx = static_cast<uint16_t>(positions.size());
    positions.push_back({ x0, y0, z0 });  // A
    positions.push_back({ x1, y0, z1 });  // B
    positions.push_back({ x1, y1, z1 });  // C
    positions.push_back({ x0, y1, z0 });  // D

    Vec3f N0 = Vec3f{ x0, 0.f, z0 }.normalise();
    Vec3f N1 = Vec3f{ x1, 0.f, z1 }.normalise();
    normals.push_back(N0);
    normals.push_back(N1);
    normals.push_back(N1);
    normals.push_back(N0);

    float u0 = static_cast<float>(i) / sides;
    float u1 = static_cast<float>(i + 1) / sides;
    float v0 = 0.f;
    float v1 = 1.f;
    texCoords.push_back(Vec2f{ u0, v0 });
    texCoords.push_back(Vec2f{ u1, v0 });
    texCoords.push_back(Vec2f{ u1, v1 });
    texCoords.push_back(Vec2f{ u0, v1 });

    indices.push_back(idx + 0);   // A
    indices.push_back(idx + 3);   // D
    indices.push_back(idx + 1);   // B

    indices.push_back(idx + 1);   // B
    indices.push_back(idx + 3);   // D
    indices.push_back(idx + 2);   // C
  }

  if (withClosedEnds) {
    for (int i = 0; i < sides; ++i) {
      float theta0 = 2.f * PIf * (static_cast<float>(i) / sides);
      float theta1 = 2.f * PIf * (static_cast<float>(i + 1) / sides);

      float cos0 = cosf(theta0);
      float cos1 = cosf(theta1);
      float sin0 = sinf(theta0);
      float sin1 = sinf(theta1);

      float x0 = radius * cos0;
      float x1 = radius * cos1;

      float z0 = radius * sin0;
      float z1 = radius * sin1;

      uint16_t idx = static_cast<uint16_t>(positions.size());
      positions.push_back({ x0, y0, z0 });    // A
      positions.push_back({ x1, y0, z1 });    // B
      positions.push_back({ x1, y1, z1 });    // C
      positions.push_back({ x0, y1, z0 });    // D
      positions.push_back({ 0.f, y0, 0.f });  // E
      positions.push_back({ 0.f, y1, 0.f });  // F

      normals.push_back({ 0.f, -1.f, 0.f });  // A
      normals.push_back({ 0.f, -1.f, 0.f });  // B
      normals.push_back({ 0.f, 1.f, 0.f });   // C
      normals.push_back({ 0.f, 1.f, 0.f });   // D
      normals.push_back({ 0.f, -1.f, 0.f });  // E
      normals.push_back({ 0.f, 1.f, 0.f });   // F

      texCoords.push_back({ 0.5f + 0.5f * cos0, 0.5f + 0.5f * sin0 });  // A
      texCoords.push_back({ 0.5f + 0.5f * cos1, 0.5f + 0.5f * sin1 });  // B
      texCoords.push_back({ 0.5f + 0.5f * cos1, 0.5f + 0.5f * sin1 });  // C
      texCoords.push_back({ 0.5f + 0.5f * cos0, 0.5f + 0.5f * sin0 });  // D
      texCoords.push_back({ 0.5f, 0.5f });                              // E
      texCoords.push_back({ 0.5f, 0.5f });                              // F

      indices.push_back(idx + 0);   // A
      indices.push_back(idx + 1);   // B
      indices.push_back(idx + 4);   // E

      indices.push_back(idx + 2);   // C
      indices.push_back(idx + 3);   // D
      indices.push_back(idx + 5);   // F
    }
  }

  mesh->attributeBuffers.push_back(Buffer{AlignedBytes{positions}, BufferUsage::AttrPosition});
  mesh->attributeBuffers.push_back(Buffer{AlignedBytes{normals}, BufferUsage::AttrNormal});
  mesh->attributeBuffers.push_back(Buffer{AlignedBytes{texCoords}, BufferUsage::AttrTexCoord});
  mesh->indexBuffer = Buffer{AlignedBytes{indices}, BufferUsage::Index};

  return mesh;
}

std::vector<char> createVertexArray(const Mesh& mesh)
{
  ASSERT(mesh.attributeBuffers.size() > 0, "Expected at least 1 attribute buffer");

  size_t numVertices = mesh.attributeBuffers[0].data.numElements();
  size_t vertexSize = 0;
  for (auto& buffer : mesh.attributeBuffers) {
    vertexSize += getAttributeSize(buffer.usage);

    ASSERT(buffer.data.numElements() == numVertices,
      "Expected all attribute buffers to have same length");
  }

  std::vector<char> array(numVertices * vertexSize);

  for (auto& buffer : mesh.attributeBuffers) {
    const char* srcPtr = buffer.data.rawBytes();
    char* destPtr = array.data();

    for (size_t i = 0; i < numVertices; ++i) {
      size_t offset = calcOffsetInVertex(mesh.featureSet.vertexLayout, buffer.usage);
      size_t attributeSize = getAttributeSize(buffer.usage);

      std::memcpy(destPtr + offset, srcPtr, attributeSize);

      srcPtr += attributeSize;
      destPtr += vertexSize;
    }
  }

  return array;
}

} // namespace render
} // namespace lithic3d
