#pragma once

#include <lithic3d/lithic3d.hpp>
#include <wx/wx.h>

class EditorCore;
class SceneEditMode;

class MapPanel
{
  public:
    MapPanel(wxWindow* parent, EditorCore& core, SceneEditMode& mode);

    wxWindow* getWxPtr();

  private:
    EditorCore& m_core;
    SceneEditMode& m_mode;
    lithic3d::WorldInfo m_worldInfo;
    wxPanel* m_panel;
    int m_tileW = 16;
    int m_tileH = 16;

    wxImage constructTile(const lithic3d::render::Texture& heightMap);
    wxImage constructMap();
    void onClick(wxMouseEvent& e);
};

using MapPanelPtr = std::unique_ptr<MapPanel>;
