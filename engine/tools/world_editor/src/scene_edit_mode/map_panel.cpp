#include "map_panel.hpp"
#include "editor_core.hpp"
#include "scene_edit_mode.hpp"
#include <wx/wx.h>
#include <wx/bitmap.h>
#include <wx/generic/statbmpg.h>
#include <wx/notebook.h>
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

class MapPanelImpl : public MapPanel
{
  public:
    MapPanelImpl(wxWindow* parent, EditorCore& core, SceneEditMode& mode);

    wxWindow* getWxPtr() override;
    void update() override;

  private:
    EditorCore& m_core;
    SceneEditMode& m_mode;
    lithic3d::WorldInfo m_worldInfo;
    wxNotebook* m_notebook;
    wxPanel* m_panel;
    int m_tileW = 16;
    int m_tileH = 16;
    wxImage m_worldMapBaseImage;
    wxImage m_localMapBaseImage;
    wxGenericStaticBitmap* m_worldMap;
    wxGenericStaticBitmap* m_localMap;
    Vec2i m_currentCell;

    Vec2i cellFromPosition(const Vec3f& pos) const;
    wxImage constructTile(const lithic3d::render::Texture& heightMap);
    void constructWorldMap();
    void constructLocalMap();
    void onClickWorld(wxMouseEvent& e);
    void onClickLocal(wxMouseEvent& e);
    void updateWorldMap(const Vec3f& cameraPos, const Vec3f& cameraDir);
    void updateLocalMap(const Vec3f& cameraPos, const Vec3f& cameraDir);
    Vec2i mapSizePx() const;
    void renderPositionOnWorldMap(wxBitmap& bitmap, const Vec3f& cameraPos, const Vec3f& cameraDir);
    void renderLoadedCellsOnWorldMap(wxBitmap& bitmap, const std::vector<WorldCell>& cells);
};

MapPanelImpl::MapPanelImpl(wxWindow* parent, EditorCore& core, SceneEditMode& mode)
  : m_core(core)
  , m_mode(mode)
{
  m_panel = new wxPanel(parent, wxID_ANY);

  m_worldInfo = m_core.engine().worldLoader().worldInfo();

  m_notebook = new wxNotebook(m_panel, wxID_ANY);

  constructWorldMap();
  constructLocalMap();

  m_notebook->AddPage(m_worldMap, "World");
  m_notebook->AddPage(m_localMap, "Local");

  auto vbox = new wxBoxSizer(wxVERTICAL);
  vbox->Add(m_notebook);
  m_panel->SetSizer(vbox);

  update();
}

Vec2i MapPanelImpl::mapSizePx() const
{
  return {
    static_cast<int>(m_worldInfo.gridWidth * m_tileW),
    static_cast<int>(m_worldInfo.gridHeight * m_tileH)
  };
}

Vec2i MapPanelImpl::cellFromPosition(const Vec3f& pos) const
{
  float cellW = metresToWorldUnits(m_worldInfo.cellWidth);
  float cellH = metresToWorldUnits(m_worldInfo.cellHeight);

  return {
    static_cast<int>(pos[0] / cellW),
    static_cast<int>(pos[2] / cellH)
  };
}

void MapPanelImpl::onClickWorld(wxMouseEvent& e)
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

void MapPanelImpl::onClickLocal(wxMouseEvent& e)
{
  auto& sysRender3d = m_core.engine().ecs().system<SysRender3d>();
  auto& cameraPos = sysRender3d.camera().getPosition();

  auto cell = cellFromPosition(cameraPos);

  float cellX = cell[0] * m_worldInfo.cellWidth;
  float cellZ = cell[1] * m_worldInfo.cellHeight;

  auto mapSize = mapSizePx();

  float xPx = e.GetPosition().x;
  float zPx = e.GetPosition().y;

  float x = metresToWorldUnits(cellX + m_worldInfo.cellWidth * xPx / mapSize[0]);
  float z = metresToWorldUnits(cellZ + m_worldInfo.cellHeight * zPx / mapSize[1]);

  m_mode.goToPosition(x, z);
}

wxImage MapPanelImpl::constructTile(const render::Texture& heightMap)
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

void MapPanelImpl::constructWorldMap()
{
  int w = m_worldInfo.gridWidth;
  int h = m_worldInfo.gridHeight;

  auto mapSize = mapSizePx();
  m_worldMapBaseImage = wxImage{mapSize[0], mapSize[1]};

  for (int j = 0; j < h; ++j) {
    for (int i = 0; i < w; ++i) {
      auto cellPath = std::filesystem::path{"world"} / cellName(i, j);

      auto pngData = m_core.engine().dataPaths().worldsDir->readFile(cellPath / "height_map.png");
      auto heightMap = render::loadGreyscalePngTexture(pngData);

      // Technically, we should ignore the last row/column as height map tiles overlap by 1 pixel
      // in both directions, but after scaling down this is not noticeable

      auto tile = constructTile(*heightMap);
      tile = tile.Rescale(wxSize{m_tileW, m_tileH});

      m_worldMapBaseImage.Paste(tile, i * m_tileW, j * m_tileH);
    }
  }

  m_worldMap = new wxGenericStaticBitmap(m_notebook, wxID_ANY, m_worldMapBaseImage);
  m_worldMap->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { onClickWorld(e); });
}

void MapPanelImpl::constructLocalMap()
{
  auto mapSize = mapSizePx();
  m_localMapBaseImage = wxImage{mapSize[0], mapSize[1]};

  m_localMap = new wxGenericStaticBitmap(m_notebook, wxID_ANY, m_localMapBaseImage);
  m_localMap->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { onClickLocal(e); });
}

int round(float x)
{
  return static_cast<int>(x + 0.5f);
}

void drawPositionIndicator(wxMemoryDC& dc, float x, float y, Vec2f dir)
{
  dir = dir.normalise();

  dc.SetPen(wxPen(wxColour{255, 255, 0}, 1));
  dc.SetBrush(wxBrush(wxColour{255, 0, 0}));

  float centreToLeadPointDistance = 6.f;
  float totalLength = 12.f;
  float baseWidth = 7.f;

  Vec2f P{ x, y };
  Vec2f leadPoint = P + dir * centreToLeadPointDistance;
  Vec2f basePoint = P - dir * (totalLength - centreToLeadPointDistance);
  Vec2f A = basePoint + Vec2f{ -dir[1], dir[0] } * 0.5f * baseWidth;
  Vec2f B = basePoint + Vec2f{ dir[1], -dir[0] } * 0.5f * baseWidth;

  std::array<wxPoint, 3> points = {
    wxPoint{ round(leadPoint[0]), round(leadPoint[1]) },
    wxPoint{ round(A[0]), round(A[1]) },
    wxPoint{ round(B[0]), round(B[1]) }
  };

  dc.DrawPolygon(points.size(), points.data());
}

void MapPanelImpl::renderPositionOnWorldMap(wxBitmap& bitmap, const Vec3f& cameraPos,
  const Vec3f& cameraDir)
{
  float worldW = m_worldInfo.gridWidth * m_worldInfo.cellWidth;
  float worldH = m_worldInfo.gridHeight * m_worldInfo.cellHeight;

  float mapWPx = m_tileW * m_worldInfo.gridWidth;
  float mapHPx = m_tileH * m_worldInfo.gridHeight;

  float xWorld = worldUnitsToMetres(cameraPos[0]);
  float zWorld = worldUnitsToMetres(cameraPos[2]);

  float xPx = mapWPx * xWorld / worldW;
  float zPx = mapHPx * zWorld / worldH;

  wxMemoryDC dc{bitmap};
  drawPositionIndicator(dc, xPx, zPx, { cameraDir[0], cameraDir[2] });

  dc.SelectObject(wxNullBitmap);
}

void MapPanelImpl::updateWorldMap(const Vec3f& cameraPos, const Vec3f& cameraDir)
{
  auto cells = m_mode.loadedCells();

  wxImage image = m_worldMapBaseImage.Copy();
  wxBitmap bitmap = image;

  renderLoadedCellsOnWorldMap(bitmap, cells);
  renderPositionOnWorldMap(bitmap, cameraPos, cameraDir);

  m_worldMap->SetBitmap(bitmap);
}

void MapPanelImpl::updateLocalMap(const Vec3f& cameraPos, const Vec3f& cameraDir)
{
  auto cell = cellFromPosition(cameraPos);
  auto mapSize = mapSizePx();

  if (m_currentCell != cell) {
    auto cellPath = std::filesystem::path{"world"} / cellName(cell[0], cell[1]);

    auto pngData = m_core.engine().dataPaths().worldsDir->readFile(cellPath / "height_map.png");
    auto heightMap = render::loadGreyscalePngTexture(pngData);

    m_localMapBaseImage = constructTile(*heightMap);
    m_localMapBaseImage = m_localMapBaseImage.Rescale(wxSize{mapSize[0], mapSize[1]});

    m_currentCell = cell;
  }

  wxImage image = m_localMapBaseImage.Copy();
  wxBitmap bitmap = image;

  float xWorld = worldUnitsToMetres(cameraPos[0]);
  float zWorld = worldUnitsToMetres(cameraPos[2]);

  float cellX = cell[0] * m_worldInfo.cellWidth;
  float cellZ = cell[1] * m_worldInfo.cellHeight;

  float dx = (xWorld - cellX) / m_worldInfo.cellWidth;
  float dz = (zWorld - cellZ) / m_worldInfo.cellHeight;

  float xPx = dx * mapSize[0];
  float zPx = dz * mapSize[1];

  wxMemoryDC dc{bitmap};
  drawPositionIndicator(dc, xPx, zPx, { cameraDir[0], cameraDir[2] });

  m_localMap->SetBitmap(bitmap);

  dc.SelectObject(wxNullBitmap);
}

void MapPanelImpl::update()
{
  auto& sysRender3d = m_core.engine().ecs().system<SysRender3d>();
  auto& cameraPos = sysRender3d.camera().getPosition();
  auto& cameraDir = sysRender3d.camera().getDirection();

  updateWorldMap(cameraPos, cameraDir);
  updateLocalMap(cameraPos, cameraDir);
}

void MapPanelImpl::renderLoadedCellsOnWorldMap(wxBitmap& bitmap,
  const std::vector<WorldCell>& cells)
{
  wxMemoryDC dc{bitmap};
  dc.SetBrush(wxBrush(wxColour{0, 0, 0}, wxBrushStyle::wxBRUSHSTYLE_TRANSPARENT));

  for (auto& cell : cells) {
    int xPx = cell.x * m_tileW;
    int zPx = cell.z * m_tileH;

    if (cell.dirty) {
      dc.SetPen(wxPen(wxColour{255, 0, 0}, 1));
    }
    else {
      dc.SetPen(wxPen(wxColour{255, 255, 255}, 1));
    }

    dc.DrawRectangle(xPx, zPx, m_tileW, m_tileH);
  }

  dc.SelectObject(wxNullBitmap);
}

wxWindow* MapPanelImpl::getWxPtr()
{
  return m_panel;
}

} // namespace

MapPanelPtr createMapPanel(wxWindow* parent, EditorCore& core, SceneEditMode& mode)
{
  return std::make_unique<MapPanelImpl>(parent, core, mode);
}
