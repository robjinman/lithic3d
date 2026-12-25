#pragma once

#include "editor_core.hpp"
#include <wx/wx.h>
#include <memory>

class EditorCore;

class GridPanel
{
  public:
    virtual wxWindow* getWxPtr() = 0;

    virtual ~GridPanel() = default;
};

using GridPanelPtr = std::unique_ptr<GridPanel>;

GridPanelPtr createGridPanel(wxWindow* parent, EditorCore& editorCore);
