////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the studio's panes
////////////////////////////////////////////////////////////////////////////

#include "mainFrameStudio.h"

#include "appstudio/mainFrame/metaTree/treeApplication.h"

void ibFrontendMainFrameStudio::CreateMetadataPane()
{
	if (m_mgr.GetPane(ibAUI_PANE_METADATA).IsOk())
		return;

	m_metaWindow = new ibApplicationTree(this);

	ibAuiPaneInfo paneInfo;
	paneInfo.Name(ibAUI_PANE_METADATA);
	paneInfo.CloseButton(false);
	paneInfo.MinimizeButton(false);
	paneInfo.MaximizeButton(false);
	paneInfo.Caption(_("Application"));
	paneInfo.MinSize(250, 0);

	m_mgr.AddPane(m_metaWindow, paneInfo);
}

#include "deskgui/artProvider.h"
#include "deskgui/univ/ctrl/floatingNotebook.h"
#include "deskgui/univ/aui/auibook.h"
#include "frmclient/mainFrame/output/outputWindow.h"
#include "appstudio/mainFrame/local/localWindow.h"
#include "appstudio/mainFrame/repository/repositoryWindow.h"
#include "appstudio/mainFrame/stack/stackWindow.h"
#include "appstudio/mainFrame/watch/watchWindow.h"
#include "appstudio/mainFrame/welcome/welcomeWindowStudio.h"

void ibFrontendMainFrameStudio::CreateBottomPane()
{
	if (m_mgr.GetPane(ibAUI_PANE_BOTTOM).IsOk())
		return;

	ibAuiPaneInfo paneInfo;
	paneInfo.Name(ibAUI_PANE_BOTTOM);
	paneInfo.Bottom();
	paneInfo.PinButton(false);
	paneInfo.CloseButton(false);
	paneInfo.Resizable(false);
	paneInfo.Movable(false);
	paneInfo.MinSize(-1, 30);
	paneInfo.CaptionVisible(false);   // no caption, as the window's (ibFrontendMainFrame::CreateBottomPane)
	paneInfo.PaneBorder(false);       // framed by its book, as the window's

	ibFloatingNotebook* auiNotebook = new ibFloatingNotebook(&m_mgr, paneInfo.name,
		wxID_ANY,
		wxDefaultPosition,
		wxDefaultSize,
		ibAUI_NB_BOTTOM | ibAUI_NB_TAB_MOVE | ibAUI_NB_SCROLL_BUTTONS);

	auiNotebook->AddPage(m_outputWindow, _("Messages"), false, wxArtProvider::GetBitmapBundle(wxART_MESSAGE, wxART_SERVICE, wxSize(16, 16)));
	auiNotebook->AddPage(m_localWindow, _("Local variable"), false, wxArtProvider::GetBitmapBundle(wxART_LOCAL_VARIABLE, wxART_SERVICE, wxSize(16, 16)));
	auiNotebook->AddPage(m_stackWindow, _("Call stack"), false, wxArtProvider::GetBitmapBundle(wxART_STACK, wxART_SERVICE, wxSize(16, 16)));
	auiNotebook->AddPage(m_watchWindow, _("Watch"), false, wxArtProvider::GetBitmapBundle(wxART_WATCH, wxART_SERVICE, wxSize(16, 16)));
	auiNotebook->SetNullSelection();

	m_mgr.AddPane(auiNotebook, paneInfo);
}

ibWelcomeWindow* ibFrontendMainFrameStudio::OnCreateWelcome(wxWindow* parent)
{
	return new ibStudioWelcomeWindow(parent, m_fullName, m_keyBinder);
}

// ⭐ THE BUTTONS ARE THE MENU'S COMMANDS, NOT COPIES OF THEM. Each carries the id of its Debug-menu item, so the
// press lands in the same handler (OnStartDebug, OnRunDebugCommand...) and the button is lit or dimmed by the same
// OnUpdateDebugCommand that lights the menu item - the frame binds those to the ids, and the toolbar's events climb to
// the frame. Nothing here decides what a command does or when it is available.
//
// What is left out on purpose: the web-client starts (they are a submenu of the two starts, and a button per
// client would double the row) - they stay in the menu.
void ibFrontendMainFrameStudio::CreateDebugToolbar()
{
	m_debugToolbar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_LAYOUT);
	m_debugToolbar->SetToolBitmapSize(wxSize(16, 16));

	const auto add = [this](int id, const wxArtID& art, const wxString& label) {
		m_debugToolbar->AddTool(id, label,
			wxArtProvider::GetBitmapBundle(art, wxART_DEBUG, wxSize(16, 16)), label, wxItemKind::wxITEM_NORMAL);
	};

	add(wxID_STUDIO_DEBUG_START, wxART_DEBUG_START, _("Start debugging"));
	add(wxID_STUDIO_DEBUG_START_WITHOUT_DEBUGGING, wxART_DEBUG_START_WITHOUT_DEBUGGING, _("Start without debugging"));
	add(wxID_STUDIO_DEBUG_ATTACH_FOR_DEBUGGING, wxART_DEBUG_ATTACH, _("Attach for debugging..."));
	m_debugToolbar->AddSeparator();
	add(wxID_STUDIO_DEBUG_NEXT_POINT, wxART_DEBUG_CONTINUE, _("Continue"));
	add(wxID_STUDIO_DEBUG_PAUSE, wxART_DEBUG_PAUSE, _("Pause"));
	add(wxID_STUDIO_DEBUG_STEP_INTO, wxART_DEBUG_STEP_INTO, _("Step into"));
	add(wxID_STUDIO_DEBUG_STEP_OVER, wxART_DEBUG_STEP_OVER, _("Step over"));
	add(wxID_STUDIO_DEBUG_STEP_OUT, wxART_DEBUG_STEP_OUT, _("Step out"));
	add(wxID_STUDIO_DEBUG_STOP_DEBUGGING, wxART_DEBUG_STOP_DEBUGGING, _("Stop debugging"));
	add(wxID_STUDIO_DEBUG_STOP_PROGRAM, wxART_DEBUG_STOP_PROGRAM, _("Stop debugging program"));
	m_debugToolbar->AddSeparator();
	add(wxID_STUDIO_DEBUG_REMOVE_ALL_DEBUGPOINTS, wxART_DEBUG_REMOVE_ALL_BREAKPOINTS, _("Remove all breakpoints"));
	m_debugToolbar->Realize();

	ibAuiPaneInfo paneInfoDebugTool;
	paneInfoDebugTool.Name(wxT("debugTool"));
	paneInfoDebugTool.Caption(_("Debug"));
	paneInfoDebugTool.ToolbarPane();
	paneInfoDebugTool.Top();
	paneInfoDebugTool.Row(1);
	paneInfoDebugTool.Position(2);
	paneInfoDebugTool.CloseButton(false);
	paneInfoDebugTool.DestroyOnClose(false);
	m_mgr.AddPane(m_debugToolbar, paneInfoDebugTool);
}

// ---------------------------------------------------------------------------
// Syntax-helper sidebar — lazy AUI pane, the desktop's (designer/mainFrame/mainFrameStudioParts.cpp). The corpus is
// the core's, read on this side: the pane holds it.
// ---------------------------------------------------------------------------

#include "appstudio/syntaxHelper/helpPaneView.h"

void ibFrontendMainFrameStudio::EnsureHelpPane()
{
	if (m_mgr.GetPane(ibAUI_PANE_HELP).IsOk()) return;

	// The corpus speaks the application's language — the desktop's process locale, here the server's (its About).
	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<long long>(ibProtocol::ibSchema::ibKind::About));
	const wxString locale = Call(ibProtocol::ibMethod::Schema, params, answer) ? answer.GetString(ibProtocol::ibSchema::ibAbout::Locale) : ibString();

	m_helpPane = new ibHelpPaneView(this, locale);

	ibAuiPaneInfo paneInfo;
	paneInfo.Name(ibAUI_PANE_HELP);
	paneInfo.Caption(_("Syntax Helper"));
	paneInfo.Right();
	paneInfo.Layer(1);
	paneInfo.MinSize(320, 480);
	paneInfo.BestSize(360, 600);
	paneInfo.CloseButton(true);
	paneInfo.MaximizeButton(false);
	paneInfo.MinimizeButton(false);
	paneInfo.Show(true);

	m_mgr.AddPane(m_helpPane, paneInfo);
	m_mgr.Update();
}

void ibFrontendMainFrameStudio::ToggleHelpPane()
{
	const bool firstCreate = !m_mgr.GetPane(ibAUI_PANE_HELP).IsOk();
	EnsureHelpPane();
	ibAuiPaneInfo& pane = m_mgr.GetPane(ibAUI_PANE_HELP);
	if (!pane.IsOk()) return;
	// EnsureHelpPane already adds the pane visible. On the first
	// invocation a naive "flip" would immediately hide it; only toggle
	// on subsequent invocations.
	if (!firstCreate) pane.Show(!pane.IsShown());
	m_mgr.Update();
}

void ibFrontendMainFrameStudio::ToggleRepositoryPane()
{
	if (m_repositoryWindow != nullptr) {
		ibAuiPaneInfo& pane = m_mgr.GetPane(m_repositoryWindow);
		pane.Show(!pane.IsShown());
		m_mgr.Update();
		return;
	}

	m_repositoryWindow = new ibRepositoryWindow(this, m_fullName);

	ibAuiPaneInfo paneInfo;
	paneInfo.Name(wxT("repositoryWindow"));
	paneInfo.Caption(_("Group development"));
	paneInfo.Right();
	paneInfo.Layer(1);
	paneInfo.MinSize(FromDIP(wxSize(320, 240)));
	paneInfo.BestSize(FromDIP(wxSize(420, 600)));
	paneInfo.CloseButton(true);
	paneInfo.MaximizeButton(false);
	paneInfo.MinimizeButton(false);

	m_mgr.AddPane(m_repositoryWindow, paneInfo);
	m_mgr.Update();

	// Asked once it is drawn: the whole application is compared with the repository's, and the pane is there meanwhile.
	m_repositoryWindow->CallAfter(&ibRepositoryWindow::RefreshRepository);
}

#include "appstudio/syntaxHelper/helpChooserDialog.h"
#include "core/syntaxHelper/helpCorpus.h"
#include "core/syntaxHelper/helpResolver.h"

// 🛑 THE DESKTOP'S (designer/mainFrame/mainFrameDesignerParts.cpp), LEFT BEHIND WHEN IT WENT (c7209f810): the editor's
// "Look up in Syntax Helper" and its Ctrl+F1 fell on nobody, and the chooser below stood unused (Max, 2026-12-02: «не
// работает первая кнопка»). The corpus is the pane's here — there is no process-wide one on this side.
void ibFrontendMainFrameStudio::OpenHelpForCursor(const wxString& identifier)
{
	EnsureHelpPane();
	ibAuiPaneInfo& pane = m_mgr.GetPane(ibAUI_PANE_HELP);
	if (pane.IsOk() && !pane.IsShown()) {
		pane.Show(true);
		m_mgr.Update();
	}

	if (identifier.IsEmpty() || m_helpPane == nullptr)
		return;
	const std::shared_ptr<const ibHelpCorpus> corpus = m_helpPane->GetCorpus();
	if (!corpus)
		return;

	const std::vector<const ibHelpEntry*> hits = ResolveByName(*corpus, identifier);
	if (hits.empty())
		return;
	if (hits.size() == 1) {
		m_helpPane->ShowEntry(hits.front()->id);
		return;
	}

	// Several — the chooser: Show drives the pane, Help opens the article on the helper itself (when the corpus has
	// one; another candidate shown in its place would mislead).
	ibHelpChooserDialog dlg(this, hits);
	if (dlg.ShowModal() != wxID_OK)
		return;
	if (dlg.HelpRequested()) {
		static const wxString s_guideId = wxT("guide.syntaxHelper");
		if (corpus->FindById(s_guideId) != nullptr)
			m_helpPane->ShowEntry(s_guideId);
		return;
	}
	if (!dlg.GetSelectedId().IsEmpty())
		m_helpPane->ShowEntry(dlg.GetSelectedId());
}
