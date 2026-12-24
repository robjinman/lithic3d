#include "map_panel.hpp"
#include "editor_core.hpp"
#include "scene_edit_mode.hpp"
#include <wx/wx.h>
#include <wx/bitmap.h>
#include <wx/generic/statbmpg.h>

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
    wxPanel* m_panel;
    int m_tileW = 16;
    int m_tileH = 16;
    wxImage m_baseImage;
    wxGenericStaticBitmap* m_bitmap;

    wxImage constructTile(const lithic3d::render::Texture& heightMap);
    void constructMap();
    void onClick(wxMouseEvent& e);
};

MapPanelImpl::MapPanelImpl(wxWindow* parent, EditorCore& core, SceneEditMode& mode)
  : m_core(core)
  , m_mode(mode)
{
  m_panel = new wxPanel(parent, wxID_ANY);

  auto vbox = new wxBoxSizer(wxVERTICAL);

  m_worldInfo = m_core.engine().worldLoader().worldInfo();

  constructMap();
  m_bitmap = new wxGenericStaticBitmap(m_panel, wxID_ANY, m_baseImage);

  m_bitmap->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { onClick(e); });

  vbox->Add(m_bitmap);

  m_panel->SetSizer(vbox);

  update();
}

void MapPanelImpl::onClick(wxMouseEvent& e)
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

void MapPanelImpl::constructMap()
{
  int w = m_worldInfo.gridWidth;
  int h = m_worldInfo.gridHeight;

  m_baseImage = wxImage{w * m_tileW, h * m_tileH};

  for (int j = 0; j < h; ++j) {
    for (int i = 0; i < w; ++i) {
      auto cellPath = std::filesystem::path{"world"} / cellName(i, j);

      auto pngData = m_core.engine().dataPaths().worldsDir->readFile(cellPath / "height_map.png");
      auto heightMap = render::loadGreyscalePngTexture(pngData);

      auto tile = constructTile(*heightMap);
      tile = tile.Rescale(wxSize{m_tileW, m_tileH});

      m_baseImage.Paste(tile, i * m_tileW, j * m_tileH);
    }
  }
}

void MapPanelImpl::update()
{
  auto& sysRender3d = m_core.engine().ecs().system<SysRender3d>();
  auto& cameraPos = sysRender3d.camera().getPosition();

  float worldW = m_worldInfo.gridWidth * m_worldInfo.cellWidth;
  float worldH = m_worldInfo.gridHeight * m_worldInfo.cellHeight;

  float mapWPx = m_tileW * m_worldInfo.gridWidth;
  float mapHPx = m_tileH * m_worldInfo.gridHeight;

  float xWorld = worldUnitsToMetres(cameraPos[0]);
  float zWorld = worldUnitsToMetres(cameraPos[2]);

  float xPx = mapWPx * xWorld / worldW;
  float zPx = mapHPx * zWorld / worldH;

  wxImage image = m_baseImage.Copy();
  wxBitmap bitmap = image;

  wxMemoryDC dc{bitmap};
  dc.SetPen(wxPen(wxColour{255, 255, 0}, 1));
  dc.SetBrush(wxBrush(wxColour{255, 0, 0}));
  dc.DrawCircle(static_cast<wxCoord>(xPx), static_cast<wxCoord>(zPx), 3);

  m_bitmap->SetBitmap(bitmap);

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
