#pragma once

#include <memory>

class EditorCore;
class SceneEditMode;
class wxWindow;

class MapPanel
{
  public:
    virtual wxWindow* getWxPtr() = 0;
    virtual void update() = 0;

    virtual ~MapPanel() = default;
};

using MapPanelPtr = std::unique_ptr<MapPanel>;

MapPanelPtr createMapPanel(wxWindow* parent, EditorCore& core, SceneEditMode& mode);
