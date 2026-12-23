#include "map_panel.hpp"
#include "editor_core.hpp"
#include "scene_edit_mode.hpp"
#include <wx/bitmap.h>
#include <wx/generic/statbmpg.h>

using namespace lithic3d;

std::string cellName(uint32_t x, uint32_t y)
{
  std::stringstream ss;
  ss << std::setw(3) << std::setfill('0') << x << std::setw(3) << std::setfill('0') << y;
  return ss.str();
}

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
