#include "scene_edit_mode/scene_edit_mode.hpp"
#include "mode_ui.hpp"
#include "editor_core.hpp"
#include "cursor_panel.hpp"
#include <wx/wx.h>
#include <wx/notebook.h>
#include <wx/listctrl.h>
#include <wx/bitmap.h>
#include <wx/generic/statbmpg.h>
#include <iostream> // TODO

using namespace lithic3d;

namespace
{

std::string cellName(uint32_t x, uint32_t y)
{
  std::stringstream ss;
  ss << std::setw(3) << std::setfill('0') << x << std::setw(3) << std::setfill('0') << y;
  return ss.str();
}

class MapPanel
{
  public:
    MapPanel(wxWindow* parent, EditorCore& core, SceneEditMode& mode);

    wxWindow* getWxPtr();

  private:
    EditorCore& m_core;
    SceneEditMode& m_mode;
    WorldInfo m_worldInfo;
    wxPanel* m_panel;
    int m_tileW = 16;
    int m_tileH = 16;

    wxImage constructTile(const render::Texture& heightMap);
    wxImage constructMap();
    void onClick(wxMouseEvent& e);
};

using MapPanelPtr = std::unique_ptr<MapPanel>;

MapPanel::MapPanel(wxWindow* parent, EditorCore& core, SceneEditMode& mode)
  : m_core(core)
  , m_mode(mode)
{
  m_panel = new wxPanel(parent, wxID_ANY);

  auto vbox = new wxBoxSizer(wxVERTICAL);

  m_worldInfo = m_core.engine().worldLoader().worldInfo();

  auto image = constructMap();
  auto bitmap = new wxGenericStaticBitmap(m_panel, wxID_ANY, image);

  bitmap->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { onClick(e); });

  vbox->Add(bitmap);

  m_panel->SetSizer(vbox);
}

void MapPanel::onClick(wxMouseEvent& e)
{
  float worldW = m_worldInfo.gridWidth * m_worldInfo.cellWidth;
  float worldH = m_worldInfo.gridHeight * m_worldInfo.cellHeight;

  float mapWPx = m_tileW * m_worldInfo.gridWidth;
  float mapHPx = m_tileH * m_worldInfo.gridHeight;

  float xPx = e.GetPosition().x;
  float zPx = e.GetPosition().y;

  float x = metresToWorldUnits(worldW * xPx / mapWPx);
  float z = metresToWorldUnits(worldH * zPx / mapHPx);

  m_mode.goToPosition(x, z);
}

wxImage MapPanel::constructTile(const render::Texture& heightMap)
{
  const uint8_t* greyscalePixels = heightMap.data.data();
  uint8_t* rgbData = new uint8_t[heightMap.width * heightMap.height * 3];

  int w = static_cast<int>(heightMap.width);
  int h = static_cast<int>(heightMap.height);

  // TODO
  const float maxElevation = 180.f;
  const float minElevation = 0.f;
  const float waterLevel = 20.f;

  for (int i = 0; i < w * h; ++i) {
    float metres = minElevation + (maxElevation - minElevation) * greyscalePixels[i] / 256.f;
    Vec3f colour;

    if (metres <= waterLevel) {
      colour = { 0.05f, 0.05f, 0.6f };
    }
    else {
      float intensity = greyscalePixels[i] / 255.f;
      colour = { intensity, 0.5f + intensity / 2.f, intensity };
    }

    rgbData[i * 3 + 0] = static_cast<uint8_t>(colour[0] * 255.f);
    rgbData[i * 3 + 1] = static_cast<uint8_t>(colour[1] * 255.f);
    rgbData[i * 3 + 2] = static_cast<uint8_t>(colour[2] * 255.f);
  }

  return wxImage{w, h, rgbData, false};
}

wxImage MapPanel::constructMap()
{
  int w = m_worldInfo.gridWidth;
  int h = m_worldInfo.gridHeight;

  wxImage image{w * m_tileW, h * m_tileH};

  for (int j = 0; j < h; ++j) {
    for (int i = 0; i < w; ++i) {
      auto cellPath = std::filesystem::path{"world"} / cellName(i, j);

      auto pngData = m_core.engine().dataPaths().worldsDir->readFile(cellPath / "height_map.png");
      auto heightMap = render::loadGreyscalePngTexture(pngData);

      auto tile = constructTile(*heightMap);
      tile = tile.Rescale(wxSize{m_tileW, m_tileH});

      image.Paste(tile, i * m_tileW, j * m_tileH);
    }
  }

  return image;
}

wxWindow* MapPanel::getWxPtr()
{
  return m_panel;
}

class SceneEditModeUi : public ModeUi
{
  public:
    SceneEditModeUi(const Panels& panels, EditorCore& editorCore);

    void activate() override;
    void deactivate() override;

    void update() override;

    void onKeyDown(KeyboardKey key) override;
    void onKeyUp(KeyboardKey key) override;
    void onMouseLeftBtnDown() override;
    void onMouseLeftBtnUp() override;
    void onMouseMove(float x, float y) override;

    void saveChanges() override;

  private:
    Panels m_panels;
    SceneEditModePtr m_mode;
    EditorCore& m_core;
    wxPanel* m_rightSidebarContent = nullptr;
    wxNotebook* m_notebook = nullptr;
    wxListBox* m_lstPrefabs = nullptr;
    wxListView* m_lstEntities = nullptr;
    CursorPanelPtr m_cursorPanel = nullptr;
    MapPanelPtr m_mapPanel = nullptr;
    EventHandle m_onAddOrRemoveEntity;

    void populatePrefabs();
    void populateEntities();
    void onInstanceSelection();
    void onPrefabSelection();
    void onInstanceShow(wxEvent& e);
    void onInstanceHide(wxEvent& e);
};

SceneEditModeUi::SceneEditModeUi(const Panels& panels, EditorCore& editorCore)
  : m_panels(panels)
  , m_core(editorCore)
{
  m_mode = createSceneEditMode(m_core);

  m_cursorPanel = createCursorPanel(m_panels.leftSidebar, m_core);
  m_cursorPanel->getWxPtr()->Hide();

  m_cursorPanel->getWxPtr()->Bind(ECancelActiveTransform,
    [this](wxEvent&) { m_mode->cancelTransform(); });

  m_cursorPanel->getWxPtr()->Bind(EApplyActiveTransform,
    [this](wxEvent&) { m_mode->applyTransform(); });

  m_rightSidebarContent = new wxPanel(m_panels.rightSidebar, wxID_ANY);
  m_rightSidebarContent->Hide();

  auto vbox = new wxBoxSizer(wxVERTICAL);

  m_notebook = new wxNotebook(m_rightSidebarContent, wxID_ANY);

  m_lstPrefabs = new wxListBox(m_notebook, wxID_ANY);
  m_lstEntities = new wxListView(m_notebook, wxID_ANY, wxDefaultPosition, wxDefaultSize,
    wxLC_REPORT | wxLC_SINGLE_SEL);
  m_lstEntities->EnableCheckBoxes();

  m_notebook->AddPage(m_lstPrefabs, "Prefabs");
  m_notebook->AddPage(m_lstEntities, "Scene");

  m_lstPrefabs->Bind(wxEVT_COMMAND_LISTBOX_SELECTED, [this](wxEvent&) { onPrefabSelection(); });
  m_lstEntities->Bind(wxEVT_COMMAND_LIST_ITEM_SELECTED,
    [this](wxEvent&) { onInstanceSelection(); });
  m_lstEntities->Bind(wxEVT_LIST_ITEM_CHECKED, [this](wxEvent& e) { onInstanceShow(e); });
  m_lstEntities->Bind(wxEVT_LIST_ITEM_UNCHECKED, [this](wxEvent& e) { onInstanceHide(e); });

  m_onAddOrRemoveEntity = m_mode->listen(SceneEditMode::Event::AddOrRemoveEntity,
    [this]() { populateEntities(); });

  m_mapPanel = std::make_unique<MapPanel>(m_rightSidebarContent, m_core, *m_mode);

  vbox->Add(m_mapPanel->getWxPtr(), wxSizerFlags(1).Expand());
  vbox->Add(m_notebook, wxSizerFlags(1).Expand());

  m_rightSidebarContent->SetSizer(vbox);

  populatePrefabs();
  populateEntities();
}

void SceneEditModeUi::onInstanceSelection()
{
  auto index = m_lstEntities->GetFirstSelected();
  if (index == wxNOT_FOUND) {
    return;
  }

  auto& entity = *reinterpret_cast<EntityIdAndType*>(m_lstEntities->GetItemData(index));
  m_mode->selectEntity(entity.id);
}

void SceneEditModeUi::onInstanceShow(wxEvent& e)
{
  auto event = dynamic_cast<wxListEvent&>(e);
  auto index = event.GetIndex();
  if (index == wxNOT_FOUND) {
    return;
  }

  auto& entity = *reinterpret_cast<EntityIdAndType*>(m_lstEntities->GetItemData(index));
  m_mode->showEntity(entity.id);
}

void SceneEditModeUi::onInstanceHide(wxEvent& e)
{
  auto event = dynamic_cast<wxListEvent&>(e);
  auto index = event.GetIndex();
  if (index == wxNOT_FOUND) {
    return;
  }

  auto& entity = *reinterpret_cast<EntityIdAndType*>(m_lstEntities->GetItemData(index));
  m_mode->hideEntity(entity.id);
}

void SceneEditModeUi::onPrefabSelection()
{
  auto selected = m_lstPrefabs->GetStringSelection().ToStdString();

  if (!selected.empty()) {
    m_mode->setActivePrefab(selected);
  }
}

void SceneEditModeUi::populatePrefabs()
{
  auto prefabNames = m_core.listPrefabs();

  for (size_t i = 0; i < prefabNames.size(); ++i) {
     m_lstPrefabs->Insert(prefabNames[i], i);
  }
}

void SceneEditModeUi::populateEntities()
{
  m_lstEntities->ClearAll();
  m_lstEntities->AppendColumn("Entity");

  auto entities = m_mode->getEntities();

  for (size_t i = 0; i < entities.size(); ++i) {
    m_lstEntities->InsertItem(i, STR("[" << entities[i].id << "] " << entities[i].type));
    m_lstEntities->SetItemData(i, reinterpret_cast<long>(new EntityIdAndType{entities[i]}));
    m_lstEntities->CheckItem(i, true);
  }

  // Doesn't work on OS X
  //m_lstEntities->SetColumnWidth(0, m_lstEntities->GetClientSize().GetWidth())

  m_lstEntities->SetColumnWidth(0, 200); // TODO: Magic number
}

void SceneEditModeUi::onKeyDown(KeyboardKey key)
{
  m_mode->onKeyDown(key);
}

void SceneEditModeUi::onKeyUp(KeyboardKey key)
{
  m_mode->onKeyUp(key);
}

void SceneEditModeUi::onMouseLeftBtnDown()
{
  m_mode->onMouseLeftBtnDown();
}

void SceneEditModeUi::onMouseLeftBtnUp()
{
  m_mode->onMouseLeftBtnUp();
}

void SceneEditModeUi::onMouseMove(float x, float y)
{
  m_mode->onMouseMove(x, y);
}

void SceneEditModeUi::update()
{
  m_mode->update();
}

void SceneEditModeUi::saveChanges()
{
  m_mode->saveChanges();
}

void SceneEditModeUi::activate()
{
  m_panels.rightSidebar->GetSizer()->Add(m_rightSidebarContent, wxSizerFlags(1).Expand());
  m_rightSidebarContent->Show();    // TODO: Is hide/show necessary?
  m_panels.rightSidebar->Layout();

  m_panels.leftSidebar->GetSizer()->Add(m_cursorPanel->getWxPtr(),
    wxSizerFlags(1).Expand().Border(wxALL, 10));
  m_cursorPanel->getWxPtr()->Show();
  m_panels.leftSidebar->Layout();

  m_mode->activate();
}

void SceneEditModeUi::deactivate()
{
  m_mode->deactivate();

  m_rightSidebarContent->Hide();
  m_panels.rightSidebar->GetSizer()->Remove(0);

  m_cursorPanel->getWxPtr()->Hide();
  m_panels.leftSidebar->GetSizer()->Remove(0);
}

} // namespace

ModeUiPtr createSceneEditModeUi(const Panels& panels, EditorCore& editorCore)
{
  return std::make_unique<SceneEditModeUi>(panels, editorCore);
}
