#include "grid_panel.hpp"
#include <wx/wx.h>
#include <wx/spinctrl.h>
#include <wx/gbsizer.h>

namespace
{

class GridPanelImpl : public GridPanel
{
  public:
    GridPanelImpl(wxWindow* parent, EditorCore& core);

    wxWindow* getWxPtr() override;

  private:
    EditorCore& m_core;
    wxPanel* m_window;
    wxSpinCtrlDouble* m_spnSize = nullptr;

    void onSizeChange(wxEvent& e);
    void onResetClick();
    void onApplyClick();
};

GridPanelImpl::GridPanelImpl(wxWindow* parent, EditorCore& code)
  : m_core(code)
{
  m_window = new wxPanel(parent, wxID_ANY);
  auto vbox = new wxBoxSizer(wxVERTICAL);

  auto staticBoxSizer = new wxStaticBoxSizer(wxVERTICAL, m_window, "Grid");
  auto staticBox = staticBoxSizer->GetStaticBox();

  auto grid = new wxGridBagSizer(5, 5);

  wxStaticText* lblSize = new wxStaticText(staticBox, wxID_ANY, "Size (metres)");

  m_spnSize = new wxSpinCtrlDouble(staticBox, wxID_ANY, wxEmptyString, wxDefaultPosition,
    wxDefaultSize, wxSP_ARROW_KEYS, 0.01, 100.00, 1.0, 0.01);

  int border = 10;

  int row = 0;
  grid->Add(lblSize, wxGBPosition(row, 0), wxDefaultSpan, wxALIGN_CENTER_VERTICAL | wxLEFT,
    border);
  grid->Add(m_spnSize, wxGBPosition(row, 1), wxDefaultSpan, wxEXPAND | wxRIGHT, border);
  ++row;

  grid->AddGrowableCol(1);

  vbox->Add(grid, wxSizerFlags().Expand());

  wxButton* btnReset = new wxButton(staticBox, wxID_ANY, "Reset");
  wxButton* btnApply = new wxButton(staticBox, wxID_ANY, "Apply");

  auto hbox = new wxBoxSizer(wxHORIZONTAL);
  hbox->Add(btnReset, wxSizerFlags(1).Expand());
  hbox->Add(btnApply, wxSizerFlags(1).Expand().Border(wxRIGHT, border));

  vbox->Add(hbox, wxSizerFlags().Expand());

  staticBox->SetSizer(vbox);

  m_window->SetSizer(staticBoxSizer);

  m_spnSize->Bind(wxEVT_SPINCTRLDOUBLE, [this](wxEvent& e) { onSizeChange(e); });

  btnReset->Bind(wxEVT_BUTTON, [this](wxEvent&) { onResetClick(); });
  btnApply->Bind(wxEVT_BUTTON, [this](wxEvent&) { onApplyClick(); });
}

wxWindow* GridPanelImpl::getWxPtr()
{
  return m_window;
}

void GridPanelImpl::onSizeChange(wxEvent& e)
{
  auto& event = dynamic_cast<wxSpinDoubleEvent&>(e);
  m_core.setGridSize(event.GetValue());
}

void GridPanelImpl::onResetClick()
{
  // TODO
}

void GridPanelImpl::onApplyClick()
{
  // TODO
}

} // namespace

GridPanelPtr createGridPanel(wxWindow* parent, EditorCore& editorCore)
{
  return std::make_unique<GridPanelImpl>(parent, editorCore);
}
