#pragma once

#include "ecs.hpp"
#include "utils.hpp"
#include "math.hpp"
#include "component_types.hpp"
#include "systems.hpp"
#include "renderables.hpp"
#include "sys_spatial.hpp"

namespace lithic3d
{

const size_t DYNAMIC_TEXT_MAX_LEN = 31;
const size_t POLYGON_MAX_VERTICES = 8;

struct CRender2d
{
  Vec4f colour;
  uint32_t zIndex = 0;
  bool visible = true;
  ScissorId scissor = 0;

  static constexpr ComponentTypeId TypeId = CRender2dTypeId;
};

static_assert(std::is_trivially_copyable_v<CRender2d>);

struct CMesh2d
{
  ResourceId id = NULL_RESOURCE_ID;
  render::MeshFeatureSet features;

  static constexpr ComponentTypeId TypeId = CMesh2dTypeId;
};

static_assert(std::is_trivially_copyable_v<CMesh2d>);

struct CMaterial2d
{
  ResourceId id = NULL_RESOURCE_ID;
  render::MaterialFeatureSet features;

  static constexpr ComponentTypeId TypeId = CMaterial2dTypeId;
};

static_assert(std::is_trivially_copyable_v<CMaterial2d>);

struct CSprite
{
  Rectf textureRect;
  bool isText = false; // TODO: Remove?

  static constexpr ComponentTypeId TypeId = CSpriteTypeId;
};

static_assert(std::is_trivially_copyable_v<CSprite>);

struct CDynamicText
{
  char text[DYNAMIC_TEXT_MAX_LEN + 1];  // Null-terminated

  static constexpr ComponentTypeId TypeId = CDynamicTextTypeId;
};

static_assert(std::is_trivially_copyable_v<CDynamicText>);

struct CQuad
{
  float radius = 0.f; // For rounded corners

  static constexpr ComponentTypeId TypeId = CQuadTypeId;
};

static_assert(std::is_trivially_copyable_v<CQuad>);

struct DSprite
{
  using RequiredComponents = type_list<
    CGlobalTransform, CSpatialFlags, CRender2d, CSprite, CMaterial2d
  >;

  ScissorId scissor = 0;
  render::MaterialHandle material;
  Rectf textureRect;
  uint32_t zIndex = 0;
  Vec4f colour{ 1.f, 1.f, 1.f, 1.f };
};

using DSpritePtr = std::unique_ptr<DSprite>;

struct DQuad
{
  using RequiredComponents = type_list<CGlobalTransform, CSpatialFlags, CRender2d, CQuad>;

  ScissorId scissor = 0;
  uint32_t zIndex = 0;
  Vec4f colour{ 1.f, 1.f, 1.f, 1.f };
  float radius = 0.f;
};

using DQuadPtr = std::unique_ptr<DQuad>;

struct DVideo
{
  using RequiredComponents = type_list<
    CGlobalTransform, CSpatialFlags, CRender2d, CMaterial2d
  >;

  VideoPtr video = nullptr;
  ResourceHandle surface;
  ScissorId scissor = 0;
  uint32_t zIndex = 0;
};

using DVideoPtr = std::unique_ptr<DVideo>;

struct DText
{
  using RequiredComponents = type_list<
    CGlobalTransform, CSpatialFlags, CRender2d, CSprite, CMesh2d, CMaterial2d
  >;

  ScissorId scissor = 0;
  render::MaterialHandle material;
  Rectf textureRect;
  std::string text;
  uint32_t zIndex = 0;
  Vec4f colour{ 1.f, 1.f, 1.f, 1.f };
};

using DTextPtr = std::unique_ptr<DText>;

struct DDynamicText
{
  using RequiredComponents = type_list<
    CGlobalTransform, CSpatialFlags, CRender2d, CSprite, CMesh2d, CMaterial2d, CDynamicText
  >;

  ScissorId scissor = 0;
  render::MaterialHandle material;
  Rectf textureRect;
  std::string text;
  size_t maxLength = DYNAMIC_TEXT_MAX_LEN;
  uint32_t zIndex = 0;
  Vec4f colour{ 1.f, 1.f, 1.f, 1.f };
};

using DDynamicTextPtr = std::unique_ptr<DDynamicText>;

class Camera2d;
namespace render { class Renderer; }

class SysRender2d : public System
{
  public:
    using System::addEntity;  // Silence clang warning -Woverloaded-virtual

    virtual double frameRate() const = 0;

    virtual Camera2d& camera() = 0;
    virtual const Camera2d& camera() const = 0;

    virtual render::Renderer& renderer() = 0;

    virtual void addScissor(ScissorId id, const Recti& scissor) = 0;

    // TODO: Pass unique pointers?
    virtual void addEntity(EntityId entityId, const DSprite& data) = 0;
    virtual void addEntity(EntityId entityId, const DText& data) = 0;
    virtual void addEntity(EntityId entityId, const DDynamicText& data) = 0;
    virtual void addEntity(EntityId entityId, const DQuad& data) = 0;
    virtual void addEntity(EntityId entityId, DVideoPtr data) = 0;

    virtual void playVideo(EntityId id, bool loop) = 0;
    virtual void stopVideo(EntityId id) = 0;
    virtual void restartVideo(EntityId id) = 0;

    virtual void setZIndex(EntityId entityId, uint32_t zIndex) = 0;
    virtual void setTextureRect(EntityId entityId, const Rectf& textureRect) = 0;
    virtual void setVisible(EntityId entityId, bool visible) = 0;
    virtual void setColour(EntityId entityId, const Vec4f& colour) = 0;
    virtual void updateDynamicText(EntityId entityId, const std::string& text) = 0;

    virtual ~SysRender2d() = default;

    static const SystemId id = Systems::Render2d;
};

using SysRender2dPtr = std::unique_ptr<SysRender2d>;

class RenderResourceLoader;
class Logger;

SysRender2dPtr createSysRender2d(float gameAreaAspect, ComponentStore& componentStore,
  render::Renderer& renderer, RenderResourceLoader& renderResourceLoader, Logger& logger);

} // namespace lithic3d
