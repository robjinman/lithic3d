#include <wx/wx.h>
#ifdef PLATFORM_LINUX
#include <X11/Xlib.h>
#endif

wxFrame* createMainWindow(const wxString& title);

class Application : public wxApp
{
  public:
    virtual bool OnInit() override;
    virtual void HandleEvent(wxEvtHandler* handler, wxEventFunction func,
      wxEvent& event) const override;

  private:
    wxFrame* m_mainWindow = nullptr;
};

bool Application::OnInit()
{
  //wxImage::AddHandler(new wxPNGHandler);

  m_mainWindow = createMainWindow("Lithic3D World Editor");
  m_mainWindow->Show();

  return true;
}

void Application::HandleEvent(wxEvtHandler* handler, wxEventFunction func, wxEvent& event) const
{
  try {
    wxApp::HandleEvent(handler, func, event);
  }
  catch (const std::runtime_error& e) {
    std::cerr << "A fatal exception occurred: " << std::endl;
    std::cerr << e.what() << std::endl;
    exit(1);
  }
}

#ifdef PLATFORM_LINUX
wxIMPLEMENT_APP_NO_MAIN(Application);

int main(int argc, char** argv)
{
  XInitThreads();
  return ::wxEntry(argc, argv);
}
#else
wxIMPLEMENT_APP(Application);
#endif
