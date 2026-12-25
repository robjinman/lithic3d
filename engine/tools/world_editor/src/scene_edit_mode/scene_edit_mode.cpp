#include "scene_edit_mode/scene_edit_mode.hpp"
#include "editor_core.hpp"
#include <lithic3d/lithic3d.hpp>

using namespace lithic3d;
namespace fs = std::filesystem;

namespace
{

const Vec4f GHOST_ENTITY_COLOUR = { 0.5f, 1.f, 0.5f, 0.5f };
const Vec4f SELECTED_ENTITY_COLOUR = { 3.f, 2.f, 2.f, 1.f };

struct SliceState
{
  SliceState()
    : handle{}
    , entities{}
    , dirty(false)
  {}

  SliceState(ResourceHandle handle, std::vector<EntityInfo>&& entities, bool dirty)
    : handle(handle)
    , entities(std::move(entities))
    , dirty(dirty)
  {}

  SliceState(const SliceState&) = delete;
  SliceState(SliceState&&) = default;

  SliceState& operator=(SliceState&& rhs)
  {
    handle = rhs.handle;
    entities = std::move(rhs.entities);
    dirty = rhs.dirty;

    return *this;
  }

  ResourceHandle handle;
  std::vector<EntityInfo> entities;
  bool dirty = false;
};

struct CellState
{
  std::array<SliceState, 6> slices;
};

struct WorldState
{
  std::map<Vec2u, CellState> cells;
};

enum class State
{
  None,
  PrefabSelected,
  EntitySelected
};

using Callback = std::function<void()>;

struct SuspendResumeState
{
  Vec3f cameraPosition;
  Vec3f cameraDirection;
  Mat3x3f cursorRotationScale;
  float cursorDistance;
};

class SceneEditModeImpl : public SceneEditMode
{
  public:
    explicit SceneEditModeImpl(EditorCore& core);

    void activate() override;
    void deactivate() override;

    void goToPosition(float x, float z) override;

    std::vector<EntityIdAndType> getEntities() const override;
    void setActivePrefab(const std::string& name) override;
    const std::string& getActivePrefab() const override;

    std::vector<WorldCell> loadedCells() const override;

    void selectEntity(EntityId id) override;
    EntityId selectedEntity() const override;

    void showEntity(EntityId id) override;
    void hideEntity(EntityId id) override;

    void applyTransform() override;
    void cancelTransform() override;

    void update() override;

    void onKeyDown(KeyboardKey key) override;
    void onKeyUp(KeyboardKey key) override;
    void onMouseLeftBtnDown() override;
    void onMouseLeftBtnUp() override;
    void onMouseMove(float x, float y) override;

    EventHandle listen(Event event, const EventHandler& handler) override;

    void saveChanges() override;

  private:
    void positionCursorEntity();
    Vec2i cellFromPosition(const Vec3f& pos) const;
    void saveChangesToSlice(const Vec3u& index, const SliceState& slice,
      std::map<std::string, EntityId>&);
    XmlNodePtr writeEntitiesXml(const SliceState& slice, std::map<std::string, EntityId>& prefabs);
    XmlNodePtr writeTerrainXml(const SliceState& slice);
    void loadCell(Vec2i cell);
    void loadTerrain(const Vec3f& pos);
    void instantiateActivePrefab();
    void cancelActivePrefab();
    void applyCurrentTransformToEntity();
    void cancelCurrentEntityTransform();
    void setEntityColour(EntityId id, const Vec4f& colour);
    float elevationAtPoint(float x, float z) const;

    EditorCore& m_core;
    State m_state = State::None;
    EventEmitterPtr m_eventEmitter;
    Vec2f m_prevMousePos;
    EntityId m_cursorEntityId = NULL_ENTITY_ID;
    std::string m_cursorEntityType;
    EntityId m_selectedEntityId = NULL_ENTITY_ID;
    WorldState m_worldState;

    SuspendResumeState m_suspendResumeState;
};

SceneEditModeImpl::SceneEditModeImpl(EditorCore& core)
  : m_core(core)
{
  m_eventEmitter = createEventEmitter();

  auto initialPos = metresToWorldUnits(Vec3f{ 11305.0, 30.0, 9199.0 });
  m_core.engine().ecs().system<SysRender3d>().camera().setPosition(initialPos);

  auto& camera = m_core.engine().ecs().system<SysRender3d>().camera();

  m_suspendResumeState = {
    .cameraPosition = camera.getPosition(),
    .cameraDirection = camera.getDirection(),
    .cursorRotationScale = get3x3submatrix(m_core.getCursorTransform()),
    .cursorDistance = m_core.getCursorDistance()
  };

  loadTerrain(initialPos);
}

void SceneEditModeImpl::activate()
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();
  sysSpatial.setEnabled(m_core.engine().worldLoader().root(), true);

  auto& camera = m_core.engine().ecs().system<SysRender3d>().camera();

  camera.setPosition(m_suspendResumeState.cameraPosition);
  camera.setDirection(m_suspendResumeState.cameraDirection);

  if (m_cursorEntityId == NULL_ENTITY_ID) {
    m_core.showCursor();
  }
  else {
    m_core.hideCursor();
  }
  m_core.setCursorRotationScale(m_suspendResumeState.cursorRotationScale);
  m_core.setCursorDistance(m_suspendResumeState.cursorDistance);
}

void SceneEditModeImpl::deactivate()
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();
  sysSpatial.setEnabled(m_core.engine().worldLoader().root(), false);

  auto& camera = m_core.engine().ecs().system<SysRender3d>().camera();

  m_suspendResumeState = {
    .cameraPosition = camera.getPosition(),
    .cameraDirection = camera.getDirection(),
    .cursorRotationScale = get3x3submatrix(m_core.getCursorTransform()),
    .cursorDistance = m_core.getCursorDistance()
  };
}

EventHandle SceneEditModeImpl::listen(Event event, const EventHandler& handler)
{
  return m_eventEmitter->subscribe(static_cast<EventId>(event), handler);
}

Vec2i SceneEditModeImpl::cellFromPosition(const Vec3f& pos) const
{
  float cellW = metresToWorldUnits(m_core.engine().worldLoader().worldInfo().cellWidth);
  float cellH = metresToWorldUnits(m_core.engine().worldLoader().worldInfo().cellHeight);

  return {
    static_cast<int>(pos[0] / cellW),
    static_cast<int>(pos[2] / cellH)
  };
}

std::vector<WorldCell> SceneEditModeImpl::loadedCells() const
{
  auto hasDirtySlices = [](const CellState& cell) {
    for (auto& slice : cell.slices) {
      if (slice.dirty) {
        return true;
      }
    }
    return false;
  };

  std::vector<WorldCell> cells;

  for (auto& entry : m_worldState.cells) {
    cells.push_back(WorldCell{
      .x = entry.first[0],
      .z = entry.first[1],
      .dirty = hasDirtySlices(entry.second)
    });
  }

  return cells;
}

// TODO: Move to TerrainBuilder or WorldLoader?
float SceneEditModeImpl::elevationAtPoint(float x, float z) const
{
  auto& worldLoader = m_core.engine().worldLoader();

  auto cell = cellFromPosition({ x, 0.f, z });

  auto cellSliceId = m_worldState.cells.at(cell).slices[0].handle.id();
  auto terrainRegionId = worldLoader.getTerrain(cellSliceId).id();
  assert(terrainRegionId != NULL_RESOURCE_ID);

  auto& terrainRegion = worldLoader.terrainBuilder().getTerrainRegion(terrainRegionId);
  assert(terrainRegion.land.size() > 0);
  auto& terrainPiece = terrainRegion.land.at(0);

  auto toPieceSpace = inverse(terrainPiece.transform);
  Vec4f p = toPieceSpace * Vec4f{x, 0.f, z, 1.f};

  for (auto& chunk : terrainPiece.chunks) {
    if (inRange(p[0], chunk.offset[0], chunk.offset[0] + chunk.dimensions[0])
      && inRange(p[2], chunk.offset[2], chunk.offset[2] + chunk.dimensions[2])) {

      Mat4x4f t = translationMatrix4x4(chunk.offset);
      HeightMapSampler sampler{chunk.heightMap, t};

      auto triangle = sampler.triangle({ p[0], p[2] });

      if (triangle.has_value()) {
        auto tri = triangle.value();
        Vec4f A = terrainPiece.transform * Vec4f{tri[0][0], tri[0][1], tri[0][2], 1.f};
        Vec4f B = terrainPiece.transform * Vec4f{tri[1][0], tri[1][1], tri[1][2], 1.f};
        Vec4f C = terrainPiece.transform * Vec4f{tri[2][0], tri[2][1], tri[2][2], 1.f};

        return (A[1] + B[1] + C[1]) / 3.f;
      }
    }
  }

  return 0.f;
}

void SceneEditModeImpl::goToPosition(float x, float z)
{
  cancelTransform();

  loadTerrain({ x, 0.f, z });

  auto& sysRender3d = m_core.engine().ecs().system<SysRender3d>();
  auto& camera = sysRender3d.camera();

  auto cameraPos = camera.getPosition();
  float heightAboveGround = cameraPos[1] - elevationAtPoint(cameraPos[0], cameraPos[2]);

  float y = elevationAtPoint(x, z) + heightAboveGround;

  m_core.goToPosition({ x, y, z });
}

std::vector<EntityIdAndType> SceneEditModeImpl::getEntities() const
{
  std::vector<EntityIdAndType> entities;

  for (auto& i : m_worldState.cells) {
    auto& cell = i.second;

    for (auto& slice : cell.slices) {
      for (auto& entity : slice.entities) {
        entities.push_back({ entity.id, entity.type });
      }
    }
  }

  return entities;
}

void SceneEditModeImpl::onKeyDown(KeyboardKey key)
{
  m_core.onKeyDown(key);

  bool shift = m_core.inputState().keysPressed.contains(KeyboardKey::ShiftLeft);

  switch (key) {
    case KeyboardKey::R: {
      auto& camera = m_core.engine().ecs().system<SysRender3d>().camera();
      Vec2i cell = cellFromPosition(camera.getPosition());
      auto sliceId = m_worldState.cells.at(cell).slices[0].handle.id();
      m_core.engine().worldLoader().reloadTerrain(sliceId);

      break;
    }
    case KeyboardKey::Up: {
      m_core.lookAt(m_selectedEntityId, { 0.f, shift ? -1.f : 1.f, 0.f });
      break;
    }
    case KeyboardKey::Down: {
      m_core.lookAt(m_selectedEntityId, { 0.f, 0.f, shift ? -1.f : 1.f });
      break;
    }
    case KeyboardKey::Right: {
      m_core.lookAt(m_selectedEntityId, { shift ? -1.f : 1.f, 0.f, 0.f });
      break;
    }
    default: break;
  }
}

void SceneEditModeImpl::onKeyUp(KeyboardKey key)
{
  m_core.onKeyUp(key);
}

void SceneEditModeImpl::onMouseLeftBtnDown()
{

}

void SceneEditModeImpl::onMouseLeftBtnUp()
{

}

void SceneEditModeImpl::onMouseMove(float x, float y)
{
  auto& inputState = m_core.inputState();

  float dx = x - m_prevMousePos[0];
  float dy = y - m_prevMousePos[1];

  if (inputState.mouseButtonsPressed.contains(MouseButton::Left)) {
    if (inputState.keysPressed.contains(KeyboardKey::CtrlLeft)) {
      m_core.displaceCursor(Vec2f{ dx, -dy }.normalise());
    }
    else {
      float speed = 3.f;

      auto& camera = m_core.engine().ecs().system<SysRender3d>().camera();
      camera.rotate(-dy * speed, dx * speed);

      m_core.recentreCursor();
      m_core.onCameraMove();
    }
  }

  m_prevMousePos = { x, y };
}

const std::string& SceneEditModeImpl::getActivePrefab() const
{
  return m_cursorEntityType;
}

void SceneEditModeImpl::setActivePrefab(const std::string& name)
{
  switch (m_state) {
    case State::EntitySelected: {
      if (m_selectedEntityId != NULL_ENTITY_ID) {
        setEntityColour(m_selectedEntityId, { 1.f, 1.f, 1.f, 1.f });
        m_selectedEntityId = NULL_ENTITY_ID;
      }
      if (m_cursorEntityId != NULL_ENTITY_ID) {
        m_core.engine().ecs().removeEntity(m_cursorEntityId);
        m_cursorEntityId = NULL_ENTITY_ID;
      }
      break;
    }
    case State::PrefabSelected: {
      cancelActivePrefab();
      break;
    }
    case State::None: break;
  }

  m_state = State::PrefabSelected;
  m_core.hideCursor();

  m_core.loadPrefab(name);

  auto& factory = m_core.engine().entityFactory();

  auto transform = m_core.getCursorTransform();
  m_cursorEntityId = factory.constructGhostEntity(m_core.engine().worldGrid().root(), name,
   transform, GHOST_ENTITY_COLOUR);
  m_cursorEntityType = name;
}

void SceneEditModeImpl::instantiateActivePrefab()
{
  ASSERT(m_state == State::PrefabSelected, "Bad state transition");
  cancelActivePrefab();

  auto& factory = m_core.engine().entityFactory();
  auto transform = m_core.getCursorTransform();
  auto pos = getTranslation(transform);
  auto cell = cellFromPosition(pos);

  int sliceIdx = 1; // TODO
  auto& slice = m_worldState.cells[cell].slices[sliceIdx];
  assert(slice.handle.id() != NULL_RESOURCE_ID);
  EntityInfo info;
  info.id = factory.constructEntity(m_core.engine().worldGrid().root(), m_cursorEntityType,
    transform);
  info.type = m_cursorEntityType;
  info.changedFromPrefab[Systems::Spatial] = true;
  slice.entities.push_back(std::move(info));
  slice.dirty = true;

  m_eventEmitter->raise(static_cast<EventId>(Event::AddOrRemoveEntity));
  m_eventEmitter->raise(static_cast<EventId>(Event::CellStateChange));
}

void SceneEditModeImpl::selectEntity(EntityId id)
{
  auto& factory = m_core.engine().entityFactory();

  auto& sysRender3d = m_core.engine().ecs().system<SysRender3d>();

  switch (m_state) {
    case State::EntitySelected: {
      if (m_cursorEntityId != NULL_ENTITY_ID) {
        m_core.engine().ecs().removeEntity(m_cursorEntityId);
        m_cursorEntityId = NULL_ENTITY_ID;
      }
      if (m_selectedEntityId != NULL_ENTITY_ID) {
        setEntityColour(m_selectedEntityId, { 1.f, 1.f, 1.f, 1.f });
      }
      break;
    }
    case State::PrefabSelected: {
      cancelActivePrefab();
      break;
    }
    case State::None: break;
  }

  m_state = State::EntitySelected;
  m_core.hideCursor();

  auto& camera = sysRender3d.camera();
  auto& camDir = camera.getDirection();
  auto& entityTransform = m_core.engine().ecs().system<SysSpatial>().getGlobalTransform(id);
  Vec3f entityPos = getTranslation(entityTransform);

  camera.setPosition(entityPos - camDir * m_core.getCursorDistance());

  m_core.setCursorRotationScale(get3x3submatrix(entityTransform));

  m_selectedEntityId = id;

  setEntityColour(id, SELECTED_ENTITY_COLOUR);

  m_cursorEntityId = factory.constructGhostEntity(m_core.engine().worldGrid().root(), id,
    GHOST_ENTITY_COLOUR);

  //m_cursorEntityType = type;

  m_eventEmitter->raise(static_cast<EventId>(Event::EntitySelect));
}

void SceneEditModeImpl::showEntity(EntityId id)
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();
  sysSpatial.setEnabled(id, true);
}

void SceneEditModeImpl::hideEntity(EntityId id)
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();
  sysSpatial.setEnabled(id, false);
}

void SceneEditModeImpl::setEntityColour(EntityId id, const Vec4f& colour)
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();
  auto& sysRender3d = m_core.engine().ecs().system<SysRender3d>();

  auto descendents = sysSpatial.getDescendents(id);
  sysRender3d.setEntityColour(id, colour);
  for (auto descendent : descendents) {
    sysRender3d.setEntityColour(descendent, colour);
  }
}

EntityId SceneEditModeImpl::selectedEntity() const
{
  return m_cursorEntityId;
}

void SceneEditModeImpl::applyTransform()
{
  switch (m_state) {
    case State::EntitySelected: {
      applyCurrentTransformToEntity();
      break;
    }
    case State::PrefabSelected: {
      instantiateActivePrefab();
      break;
    }
    default: break;
  }
}

void SceneEditModeImpl::cancelTransform()
{
  switch (m_state) {
    case State::EntitySelected: {
      cancelCurrentEntityTransform();
      break;
    }
    case State::PrefabSelected: {
      cancelActivePrefab();
      break;
    }
    default: break;
  }
}

void SceneEditModeImpl::applyCurrentTransformToEntity()
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();

  // TODO: Entity hierarchies?
  auto& transform = sysSpatial.getGlobalTransform(m_cursorEntityId);
  sysSpatial.setLocalTransform(m_selectedEntityId, transform);

  Vec3f pos = getTranslation(transform);
  auto cell = cellFromPosition(pos);

  bool stateChanged = false;
  bool found = false;
  for (int sliceIdx = 0; sliceIdx < 6; ++sliceIdx) {
    auto& slice = m_worldState.cells[cell].slices[sliceIdx];

    auto i = std::find_if(slice.entities.begin(), slice.entities.end(),
      [this](const EntityInfo& info) { return info.id == m_selectedEntityId; });

    if (i != slice.entities.end()) {
      i->changedFromPrefab[Systems::Spatial] = true;
      stateChanged = !slice.dirty; // Was clean, now dirty
      slice.dirty = true;
      found = true;
    }
  }

  ASSERT(found, "Error applying transform; Entity not found on world slice");

  if (stateChanged) {
    m_eventEmitter->raise(static_cast<EventId>(Event::CellStateChange));
  }
}

void SceneEditModeImpl::cancelCurrentEntityTransform()
{
  m_state = State::None;
  m_core.showCursor();

  if (m_selectedEntityId != NULL_ENTITY_ID) {
    setEntityColour(m_selectedEntityId, { 1.f, 1.f, 1.f, 1.f });
    m_selectedEntityId = NULL_ENTITY_ID;
    m_eventEmitter->raise(static_cast<EventId>(Event::EntitySelect));
  }
  if (m_cursorEntityId != NULL_ENTITY_ID) {
    m_core.engine().ecs().removeEntity(m_cursorEntityId);
    m_cursorEntityId = NULL_ENTITY_ID;
  }
}

void SceneEditModeImpl::saveChanges()
{
  std::map<std::string, EntityId> prefabs;

  bool didSave = false;

  for (auto& [ index, cell ] : m_worldState.cells) {
    for (uint32_t i = 0; i < 6; ++i) {
      auto& slice = cell.slices[i];

      if (slice.dirty) {
        saveChangesToSlice({ index[0], index[1], i }, slice, prefabs);
        slice.dirty = false;
        didSave = true;
      }
    }
  }

  for (auto& entry : prefabs) {
    m_core.engine().eventSystem().raiseEvent(ERequestDeletion{entry.second});
  }

  if (didSave) {
    m_eventEmitter->raise(static_cast<EventId>(Event::CellStateChange));
  }
}

XmlNodePtr SceneEditModeImpl::writeTerrainXml(const SliceState& slice)
{
  auto xmlTerrain = createXmlNode("terrain");
  float waterLevel = 20.f; // TODO
  xmlTerrain->setAttribute("water_level", std::to_string(waterLevel));

  for (auto& entity : slice.entities) {
    if (entity.type != "terrain") {
      continue;
    }

    auto& piece = m_core.engine().worldLoader().terrainBuilder().getTerrainPiece(entity.id);

    auto xmlTerrainPiece = createXmlNode("terrain_piece");
    xmlTerrainPiece->setAttribute("height_map", piece.heightMapFile.string());
    xmlTerrainPiece->setAttribute("inverted", piece.inverted ? "true" : "false");

    auto xmlSplatMap = createXmlNode("splat_map");
    xmlSplatMap->setAttribute("file", piece.splatMapFile.string());

    for (uint32_t i = 0; i < 4; ++i) {
      auto& texture = piece.splatTextures[i];
      auto& normalMap = piece.splatNormalMaps[i];

      auto xmlMaterial = createXmlNode("material");
      xmlMaterial->setAttribute("colour", texture.string());
      xmlMaterial->setAttribute("normal", normalMap.string());

      xmlSplatMap->addChild(std::move(xmlMaterial));
    }

    auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();
/*
    auto pos = worldUnitsToMetres(getTranslation(sysSpatial.getLocalTransform(entity.id)));

    Vec3f dim = worldUnitsToMetres(piece.dimensions);

    auto xmlPos = createXmlNode("pos");
    xmlPos->setAttribute("x", std::to_string(pos[0]));
    xmlPos->setAttribute("y", std::to_string(pos[1]));
    xmlPos->setAttribute("z", std::to_string(pos[2]));

    auto xmlDim = createXmlNode("dim");
    xmlDim->setAttribute("x", std::to_string(dim[0]));
    xmlDim->setAttribute("y", std::to_string(dim[1]));
    xmlDim->setAttribute("z", std::to_string(dim[2]));*/

    auto xmlTransform = createXmlNode("transform");
    xmlTransform->addChild(toXml(sysSpatial.getLocalTransform(entity.id)));

    xmlTerrainPiece->addChild(std::move(xmlSplatMap));
    //xmlTerrainPiece->addChild(std::move(xmlPos));
    //xmlTerrainPiece->addChild(std::move(xmlDim));
    xmlTerrainPiece->addChild(std::move(xmlTransform));

    xmlTerrain->addChild(std::move(xmlTerrainPiece));
  }

  return xmlTerrain;
}

XmlNodePtr SceneEditModeImpl::writeEntitiesXml(const SliceState& slice,
  std::map<std::string, EntityId>& prefabs)
{
  auto xmlEntities = createXmlNode("entities");
  for (auto& entity : slice.entities) {
    if (entity.type == "terrain" || entity.type == "water") {
      continue;
    }

    auto iPrefab = prefabs.find(entity.type);
    EntityId prefabId = NULL_ENTITY_ID;
    if (iPrefab == prefabs.end()) {
      auto& factory = m_core.engine().entityFactory();
      auto rootId = m_core.engine().worldGrid().root();
      prefabId = factory.constructEntity(rootId, entity.type, identityMatrix<4>());
      prefabs[entity.type] = prefabId;
    }
    else {
      prefabId = iPrefab->second;
    }

    auto xmlEntity = createXmlNode("entity");
    xmlEntity->setAttribute("type", entity.type);
    if (isHashedString(entity.id)) {
      xmlEntity->setAttribute("id", getHashedString(entity.id));
    }

    for (SystemId systemId = 0; systemId < m_core.engine().ecs().numSystems(); ++systemId) {
      if (entity.changedFromPrefab[systemId]) {
        auto& system = m_core.engine().ecs().getSystem(systemId);
        auto node = system.componentToXml(entity.id, prefabId);
        if (node != nullptr) {
          xmlEntity->addChild(std::move(node));
        }
      }
    }

    for (auto& xmlUnknownSystem : entity.unused) {
      xmlEntity->addChild(xmlUnknownSystem->clone());
    }

    xmlEntities->addChild(std::move(xmlEntity));
  }

  return xmlEntities;
}

void SceneEditModeImpl::saveChangesToSlice(const Vec3u& index, const SliceState& slice,
  std::map<std::string, EntityId>& prefabs)
{
  std::stringstream ss;
  ss << std::setw(3) << std::setfill('0') << index[0]
    << std::setw(3) << std::setfill('0') << index[1];
  auto cellDirName = ss.str();
  ss.str("");
  ss << std::setw(3) << std::setfill('0') << index[2] << ".xml";
  auto sliceFileName = ss.str();

  auto cellDir = m_core.config().paths.worldsDir->subdirectory(fs::path{"world"} / cellDirName);

  ASSERT(cellDir->fileExists(sliceFileName), "File " << sliceFileName << " doesn't exist");

  auto xmlCellSlice = createXmlNode("cell-slice");
  xmlCellSlice->addChild(writeTerrainXml(slice));
  xmlCellSlice->addChild(writeEntitiesXml(slice, prefabs));

  std::stringstream stream;
  xmlCellSlice->write(stream);

  auto xmlString = stream.str();
  cellDir->writeFile(sliceFileName, xmlString.data(), xmlString.size());
}

void SceneEditModeImpl::cancelActivePrefab()
{
  ASSERT(m_state == State::PrefabSelected, "Bad state transition");
  m_state = State::None;
  m_core.showCursor();

  if (m_cursorEntityId != NULL_ENTITY_ID) {
    m_core.engine().ecs().removeEntity(m_cursorEntityId);
  }
  m_cursorEntityId = NULL_ENTITY_ID;
}

void SceneEditModeImpl::loadTerrain(const Vec3f& pos)
{
  auto cell = cellFromPosition(pos);

  auto& info = m_core.engine().worldLoader().worldInfo();
  int w = info.gridWidth;
  int h = info.gridHeight;

  for (int i = -1; i <= 1; ++i) {
    for (int j = -1; j <= 1; ++j) {
      Vec2i c = cell + Vec2i{ i, j };

      if (c[0] >= 0 && c[0] < w && c[1] >= 0 && c[1] < h) {
        if (!m_worldState.cells.contains(c)) {
          loadCell(c);
        }
      }
    }
  }
}

void SceneEditModeImpl::loadCell(Vec2i cell)
{
  auto& worldLoader = m_core.engine().worldLoader();

  auto [ it, success ] = m_worldState.cells.insert_or_assign(cell, CellState{});
  assert(success);
  auto& cellState = it->second;

  for (int i = 0; i < 6; ++i) {
    auto slice = worldLoader.loadCellSliceAsync(cell[0], cell[1], i).wait();
    cellState.slices[i] = SliceState{slice, worldLoader.createEntities(slice.id()), false};
  }

  m_eventEmitter->raise(static_cast<EventId>(Event::CellStateChange));
}

void SceneEditModeImpl::positionCursorEntity()
{
  auto& sysSpatial = m_core.engine().ecs().system<SysSpatial>();

  if (m_cursorEntityId != NULL_ENTITY_ID) {
    sysSpatial.setLocalTransform(m_cursorEntityId, m_core.getCursorTransform());
  }
}

void SceneEditModeImpl::update()
{
  positionCursorEntity();
}

} // namespace

SceneEditModePtr createSceneEditMode(EditorCore& core)
{
  return std::make_unique<SceneEditModeImpl>(core);
}
