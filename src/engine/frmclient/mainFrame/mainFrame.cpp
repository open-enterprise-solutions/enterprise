////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko, wxwidgets community
//	Description : main frame window
////////////////////////////////////////////////////////////////////////////

#include "mainFrame.h"
#include "mainFrameChild.h"

#include <chrono>
#include <functional>
#include <set>

#include "deskgui/univ/choiceDialog.h"   // ibSingleChoiceDialog, ibMultiChoiceDialog — the theme, a server's choice
#include "deskgui/univ/topLevel.h"   // ibWindowShowLocker — the window on the screen whole; ibMSWPaintPending (CallPosted)
#include <wx/config.h>
#include <wx/file.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/wupdlock.h>   // wxWindowUpdateLocker — a tab and its view come up as one (Draw)
#include <wx/evtloop.h>   // wxGUIEventLoop — a server's question waits for the calculator or the calendar; the main loop the client goes from (OnIdle)

#include "output/outputWindow.h"
#include "objinspect/objinspect.h"
#include "welcome/welcomeWindow.h"
#include "settings/settingsxml.h"
#include "settings/settingsdialog.h"
#include "settings/keybinderpanel.h"
#include "settings/fontcolorsettingspanel.h"
#include "settings/editorsettingspanel.h"
#include "settings/mcpsettingspanel.h"


#include "core/core_exception.h"   // ibCoreException — the engine's exception a fetch was refused with
#include "frmclient/backend/appData.h"
#include "frmclient/backend/mcp/mcpServer.h"   // the assistant's port, up and down with the window
#include "deskgui/docview/docManager.h"
#include "frmclient/docView/templates/docViewFile.h"
#include "deskgui/artProvider.h"
#include "frmclient/visualView/visualHostClient.h"
#include "frmclient/win/picture.h"
#include "frmclient/win/dlgs/about.h"
#include "frmclient/win/dlgs/activeUser.h"
#include "frmclient/win/dlgs/fullTextSearch.h"
#include "frmclient/win/dlgs/authorization.h"
#include "frmclient/win/dlgs/errorDialog.h"
#include "frmclient/win/dlgs/formEditor.h"
#include "frmclient/win/dlgs/search.h"
#include "frmclient/win/dlgs/selectData.h"   // ibDialogSelectDataType — the server's choice of one, with pictures
#include "frmclient/win/dlgs/typeSelector.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibProperties — how the types offered are named (Classes)
#include "frmclient/win/dlgs/jobSchedule/jobScheduleSettings.h"
#include "frmclient/win/editor/gridEditor/gridPrintout.h"   // a script's sheet printed — in the print window or straight
#include "frmclient/win/dlgs/settings/savedSettings.h"
#include "frmclient/win/dlgs/settings/list/listSettings.h"
#include "frmclient/win/dlgs/settings/composer/composerSettings.h"
#include "frmclient/win/dlgs/settings/settingsFieldTree.h"                  // ibSettingsFieldTree — the field picker, alone
#include "frmclient/backend/metaCollection/partial/reference/reference.h"   // ibValueReferenceDataObject — which fields are references
#include "frmclient/backend/serialize/dataProtocol.h"   // a value as the server's question carries it
#include "frmclient/backend/metaCollection/metaObject.h"  // the inspector's rows an answer brought, kept for their object
#include "frmclient/backend/backend_localization.h"     // the session's language — the frame says it
#include "frmclient/visualView/ctrl/typeControl.h"      // ibTypeControlFactory::ChooseValue — the calculator, the calendar, the list
#include "frmclient/visualView/ctrl/frame.h"            // ibControlFrame — what they are drawn over
#include "deskgui/univ/ctrl/textCtrl.h"                   // ibTextCtrl — the field they drop under
#include "frmclient/backend/composition/dataComposer.h"
#include "frmclient/win/ctrls/tableView.h"
#include "deskgui/univ/ctrl/floatingNotebook.h"
#include "deskgui/univ/aui/auibook.h"
#include "deskgui/univ/aui/aui.h"
#include "deskgui/univ/messageDialog.h"
#include "deskgui/univ/dialog.h"   // ibIsModalShown — a close waits for the window asking
#include "deskgui/univ/menu.h"   // ibMenu — a server's popup menu, the theme's
#include "deskgui/univ/stockItem.h"   // ibGetStockLabel — File, Edit and Help, in the base's language

namespace {

// The wx ids the server's menus take — a range of their own: a command's by its number, a schema's by its own past the
// commands', a schema's command by both past those, so an item has the same id each run and a key the person gave it
// holds (UpdateHotKeys).
constexpr int kFirstMenuId              = wxID_HIGHEST + 5000;
constexpr int kFirstSchemaMenuId        = wxID_HIGHEST + 5500;
constexpr int kFirstSchemaCommandMenuId = wxID_HIGHEST + 6000;
constexpr int kSchemaCommandMenuIds     = 32;   // the ids a schema's commands take — past the most a schema has
constexpr int kLastMenuId               = wxID_HIGHEST + 6999;

// The Window menu's Close All — ibAuiMDIParentFrame's own id, which tabmdi.cpp keeps to itself (the desktop designer's
// mainFrameStudioMenu.cpp names it as well).
constexpr int kWindowCloseAllId = 4002;

// The Window menu out of a bar BY THE MENU — wx's RemoveWindowMenu looks for it by `_("&Window")` as said at that moment.
// ⚠ THE WORD CHANGES WITH THE THREAD'S LANGUAGE: put in as "Окно" under a base's, it is looked for as "Window" at the
// exit, stays in the bar, and goes twice — by ~ibAuiMDIParentFrame, then by the bar (a fall at every such exit, 2026-10-30).
void RemoveWindowMenuOf(wxMenuBar* bar, wxMenu* windowMenu)
{
	if (bar == nullptr || windowMenu == nullptr)
		return;
	for (size_t pos = 0; pos < bar->GetMenuCount(); pos++) {
		if (bar->GetMenu(pos) == windowMenu) {
			bar->Remove(pos);
			return;
		}
	}
}

// The person's options files, beside the desktop designer's options.xml: the thin client's commands go by other ids.
// One for each mode: a font or a key set in the application does not move the studio's.
constexpr const wxChar* kOptionsFile = wxT("options-thin.xml");
constexpr const wxChar* kApplicationOptionsFile = wxT("options-thin-application.xml");

// THE THEME, the client's own (ibProtocol::ibSchema::ibKind::Style — the server keeps nothing of it): wx's appearance by
// its number — 0 as the machine is set, 1 light, 2 dark (wxApp::Appearance), in the order Tools → Theme... lists them.
// None chosen: the machine's. The program's own (Max, 2026-11-24): wxConfig is the program's, so the application and
// the studio each keep theirs; the window is built in it as it starts (the frame's constructor).
constexpr const wxChar* kThemeEntry = wxT("Theme");

wxFileName GetOptionsFile(ibProtocol::ibLogin::ibMode mode)
{
	wxFileName fileName(wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir::Dir_Cache),
		mode == ibProtocol::ibLogin::ibMode::Studio ? kOptionsFile : kApplicationOptionsFile);
	fileName.AppendDir(wxT("OES"));
	return fileName;
}

// A file goes up in parts of at most this — what the server keeps one part as (ibTempStorage::kPartSize).
constexpr std::size_t kUploadPartSize = 1024 * 1024;

// The wx command of an edit the server asks back. wxID_NONE: none.
int EditCommandOf(long long command)
{
	switch (static_cast<ibProtocol::ibFrame::ibCommand>(command)) {
	case ibProtocol::ibFrame::ibCommand::Cut:       return wxID_CUT;
	case ibProtocol::ibFrame::ibCommand::Copy:      return wxID_COPY;
	case ibProtocol::ibFrame::ibCommand::Paste:     return wxID_PASTE;
	case ibProtocol::ibFrame::ibCommand::Delete:    return wxID_DELETE;
	case ibProtocol::ibFrame::ibCommand::SelectAll: return wxID_SELECTALL;
	default:                           break;
	}
	return wxID_NONE;
}

// THE FIELD UNDER THE FOCUS DOES IT — wx's own command, which a text field answers (wxTextCtrl's EVT_MENU; its Delete is
// wxID_CLEAR). To the field alone: not sent on up to the window, which is where an Edit menu's command came from — nor
// to the window itself, holding the focus with no field in it (just opened): it would hand the command to itself again.
void EditFocused(int command)
{
	wxWindow* const focus = wxWindow::FindFocus();
	if (focus == nullptr || focus->IsTopLevel() || command == wxID_NONE)
		return;

	wxCommandEvent event(wxEVT_MENU, command == wxID_DELETE ? wxID_CLEAR : command);
	event.SetEventObject(focus);
	focus->GetEventHandler()->ProcessEventLocally(event);
}

ibProtocol::ibFrame::ibMessage::ibLevel LevelOf(long long level)
{
	if (level == static_cast<long long>(ibProtocol::ibFrame::ibMessage::ibLevel::Warning))
		return ibProtocol::ibFrame::ibMessage::ibLevel::Warning;
	if (level == static_cast<long long>(ibProtocol::ibFrame::ibMessage::ibLevel::Error))
		return ibProtocol::ibFrame::ibMessage::ibLevel::Error;
	return ibProtocol::ibFrame::ibMessage::ibLevel::Information;
}

// A menu of the frame, as a list of what it is made of — the titles, the keys, what each item does — less whether an
// item is enabled: two menus of one shape differ only in what may be pressed, and that is set, not built.
void ShapeOf(const ibProtocolNode& menu, ibString& shape)
{
	for (const ibProtocolNode& item : menu.Children()) {
		shape << wxT('[');
		if (item.GetBool(ibProtocol::ibFrame::ibMenu::Separator))
			shape << wxT('-');
		shape << item.GetString(ibProtocol::ibFrame::ibMenu::Title) << wxT('|')
			<< item.GetString(ibProtocol::ibFrame::ibMenu::Shortcut) << wxT('|')
			<< item.GetInt(ibProtocol::ibFrame::ibMenu::Command, -1) << wxT('|')
			<< item.GetInt(ibProtocol::ibFrame::ibMenu::Schema, -1) << wxT('|')
			<< item.GetString(ibProtocol::ibFrame::ibMenu::Picture);
		ShapeOf(item, shape);
		shape << wxT(']');
	}
}

// The wx id of a command or a schema of the server's menu — by its number in the protocol.
int MenuIdOf(const ibProtocolNode& item)
{
	if (item.Has(ibProtocol::ibFrame::ibMenu::Schema) && item.Has(ibProtocol::ibFrame::ibMenu::Command))
		return kFirstSchemaCommandMenuId + static_cast<int>(item.GetInt(ibProtocol::ibFrame::ibMenu::Schema)) * kSchemaCommandMenuIds
			+ static_cast<int>(item.GetInt(ibProtocol::ibFrame::ibMenu::Command));
	if (item.Has(ibProtocol::ibFrame::ibMenu::Schema))
		return kFirstSchemaMenuId + static_cast<int>(item.GetInt(ibProtocol::ibFrame::ibMenu::Schema));
	return kFirstMenuId + static_cast<int>(item.GetInt(ibProtocol::ibFrame::ibMenu::Command));
}

// A MENU REQUEST'S ITEMS, put into a popup menu as the desktop built it: an item with items of its own is a submenu,
// the others are commands — ticked, greyed as they say. The server's ids may be any number and a wx id may not, so each
// command takes the next id of the menu's own, and `ids` keeps the server's in that order.
void AppendMenuItems(ibMenu& menu, const std::vector<ibProtocolNode>& items, std::vector<long long>& ids)
{
	for (const ibProtocolNode& item : items) {
		const wxString caption = item.GetString(ibProtocol::ibRequest::ibMenu::Caption);
		const std::vector<ibProtocolNode> subItems = item.Children();
		if (!subItems.empty()) {
			ibMenu* const submenu = new ibMenu;
			AppendMenuItems(*submenu, subItems, ids);
			menu.AppendSubMenu(submenu, caption)->Enable(item.GetBool(ibProtocol::ibRequest::ibMenu::Enabled, true));
			continue;
		}
		const int id = wxID_HIGHEST + 1 + static_cast<int>(ids.size());
		ids.push_back(item.GetInt(ibProtocol::ibRequest::ibMenu::Id));
		const bool checked = item.GetBool(ibProtocol::ibRequest::ibMenu::Checked);
		wxMenuItem* const added = checked ? menu.AppendCheckItem(id, caption) : menu.Append(id, caption);
		if (checked)
			added->Check(true);
		added->Enable(item.GetBool(ibProtocol::ibRequest::ibMenu::Enabled, true));
	}
}

// A VIEW'S OWN MENUS TAKEN OUT of the window's bar, as its toolbar is emptied (ClearTools): each found where it stands,
// by itself - the bar is the window's, the view's menus come and go in it (ActivateView). Taken out before the bar is
// deleted (the bar built anew), so none is looked for again at an address a new menu may have taken. The keys it wrote
// in them go with them (AddShortcutsFromMenu).
void ClearMenus(wxMenuBar* bar, std::vector<wxMenu*>& menus, std::map<int, wxString>& shortcuts)
{
	for (wxMenu* const menu : menus)
		for (size_t pos = 0; bar != nullptr && pos < bar->GetMenuCount(); ++pos)
			if (bar->GetMenu(pos) == menu) {
				delete bar->Remove(pos);
				break;
			}
	menus.clear();
	shortcuts.clear();
}

// THE KEYS A VIEW WROTE IN ITS MENU ("Test form\tCtrl+R"), its submenus' too, by their items' ids: its commands' defaults,
// as the window's own are its code's (SetDefaultHotKeys). Read as the view built the menu, before the binder writes its
// own keys into the labels (ibKeyBinder::UpdateMenuBar).
void AddShortcutsFromMenu(wxMenu* menu, std::map<int, wxString>& shortcuts)
{
	for (wxMenuItem* item : menu->GetMenuItems()) {
		if (item->IsSubMenu()) {
			if (item->GetSubMenu() != nullptr)
				AddShortcutsFromMenu(item->GetSubMenu(), shortcuts);
		}
		else if (!item->IsSeparator()) {
			const wxString shortcut = item->GetItemLabel().AfterFirst(wxT('\t'));
			if (!shortcut.empty())
				shortcuts[item->GetId()] = shortcut;
		}
	}
}

// A FIELD'S VALUE FOR THE SERVER'S QUESTION — what the desktop's SimpleChoice and QuickChoice are drawn over: the value the
// question carries, the one chosen kept, and the wait ended when the calculator, the calendar or the list goes
// (ibProtocol::ibRequest::ibKind::SimpleChoice; a Choice asked Quick).
class ibChoiceHolder : public ibControlFrame {
public:

	explicit ibChoiceHolder(const ibValue& value) : m_value(value) {}

	virtual bool GetControlValue(ibValue& pvarControlVal) const override { pvarControlVal = m_value; return true; }
	virtual bool SetControlValue(const ibValue& varControlVal = ibValue()) override {
		m_chosen = varControlVal;
		m_hasChosen = true;
		return true;
	}

	virtual void ControlIncrRef() override {}
	virtual void ControlDecrRef() override {}

	virtual bool HasQuickChoice() const override { return true; }
	virtual void ChoiceProcessing(ibValue& vSelected) override { SetControlValue(vSelected); }
	virtual void ChoiceDismissed() override {
		m_dismissed = true;
		if (m_loop != nullptr)
			m_loop->Exit();
	}

	bool HasChosen() const { return m_hasChosen; }
	const ibValue& GetChosen() const { return m_chosen; }

	// Until the window goes — it may have gone already.
	void Wait() {
		if (m_dismissed)
			return;
		wxGUIEventLoop loop;
		m_loop = &loop;
		loop.Run();
		m_loop = nullptr;
	}

private:

	ibValue        m_value;
	ibValue        m_chosen;
	bool           m_hasChosen = false;
	bool           m_dismissed = false;
	wxGUIEventLoop* m_loop = nullptr;
};

// The field the person pressed Select on — where the window drops down from, as the desktop's drops under its editor.
wxWindow* FocusedEditor(wxWindow* otherwise)
{
	for (wxWindow* window = wxWindow::FindFocus(); window != nullptr; window = window->GetParent()) {
		if (wxDynamicCast(window, ibTextCtrl) != nullptr)
			return window;
	}
	return wxWindow::FindFocus() != nullptr ? wxWindow::FindFocus() : otherwise;
}

// A SETTINGS WINDOW'S QUESTION — a list's or a report's, and a table's advanced search, a settings window over one
// condition: the one a value of the server's choosing is chosen for on the way
// (ibProtocol::ibRequest::ibListSettings::ibAct::Choose), and asked again with it.
bool IsSettingsRequest(const ibProtocolNode& request)
{
	const ibProtocol::ibRequest::ibKind kind = static_cast<ibProtocol::ibRequest::ibKind>(request.GetInt(ibProtocol::ibRequest::Kind));
	return kind == ibProtocol::ibRequest::ibKind::ListSettings || kind == ibProtocol::ibRequest::ibKind::ComposerSettings
		|| kind == ibProtocol::ibRequest::ibKind::Search;
}

// THE PLACES THE PERSON CHOSE for files still to be made (ibProtocol::ibRequest::ibFile::Place): the id handed to the
// server → the path, each taken once. Read and written by the frame's requests alone, on the UI thread.
std::map<wxString, wxString>& ChosenPlaces()
{
	static std::map<wxString, wxString> s_places;
	return s_places;
}

} // namespace

//***********************************************************************************
//*                                 mainFrame                                       *
//***********************************************************************************

ibFrontendMainFrame* ibFrontendMainFrame::s_instance = nullptr;

ibFrontendMainFrame::ibFrontendMainFrame(std::unique_ptr<ibCommunicator> communicator, ibProtocol::ibLogin::ibMode mode,
	const wxString& user, const wxString& password, const wxString& title,
	const wxPoint& pos, const wxSize& size, long style, const wxString& name)
	: ibDocParentFrameAnyBase(this),
	m_communicator(std::move(communicator)), m_mode(mode), m_user(user), m_password(password)
{
	// THE LOOK IT IS BUILT IN, before anything of it is made — its parts take their colours as they are made (the
	// workspace its own as Create makes it, the panes in CreateGUI): the theme chosen on this machine (kThemeEntry), as
	// the machine is set until one is (Max, 2026-11-24: "the client decides as it starts"). The desktop's theme paints in
	// wx's appearance (deskgui/univ/theme/lunaTheme.cpp, IsDark); the program starts as the machine is set
	// (ibWxApp::OnInit), so only a theme chosen is set over it.
	const long theme = wxConfig::Get()->ReadLong(kThemeEntry, static_cast<long>(wxApp::Appearance::System));
	if (theme == static_cast<long>(wxApp::Appearance::Light) || theme == static_cast<long>(wxApp::Appearance::Dark))
		wxTheApp->SetAppearance(static_cast<wxApp::Appearance>(theme));

	ibAuiMDIParentFrame::Create(nullptr, wxID_ANY, title, pos, size, style | wxNO_FULL_REPAINT_ON_RESIZE, name);

	// Claim the process's main-window slot.
	if (s_instance == nullptr) {
		s_instance = this;
		wxTheApp->SetTopWindow(this);
	}

	// Its templates are the server's — a mode's own among them, the studio's metaobjects', the runtime's external data
	// tool and report (DrawTemplates).
	SetDocumentManager(new ibFrontendDocManager);

	Bind(wxEVT_CLOSE_WINDOW, &ibFrontendMainFrame::OnCloseWindow, this);
	Bind(wxEVT_IDLE, &ibFrontendMainFrame::OnIdle, this);
	Bind(wxEVT_MENU, &ibFrontendMainFrame::OnExit, this, wxID_EXIT);
	Bind(wxEVT_MENU, &ibFrontendMainFrame::OnCloseAll, this, kWindowCloseAllId);
	Bind(wxEVT_MENU, &ibFrontendMainFrame::OnMenu, this, kFirstMenuId, kLastMenuId);
	for (const int edit : { wxID_CUT, wxID_COPY, wxID_PASTE, wxID_DELETE, wxID_SELECTALL })
		Bind(wxEVT_MENU, &ibFrontendMainFrame::OnEditCommand, this, edit);
	Bind(wxEVT_SYS_COLOUR_CHANGED, &ibFrontendMainFrame::OnSysColourChanged, this);

	// A tab chosen is told the server, which draws it; a tab closed is its document's close (ibTabDocument::Close).
	if (ibAuiMDIClientWindow* const client = GetClientWindow())
		client->Bind(ibEVT_AUINOTEBOOK_PAGE_CHANGED, &ibFrontendMainFrame::OnTabChanged, this);

	// notify wxAUI which valueForm to use
	m_mgr.SetManagedWindow(this);

	// Disable live pane-border resize — ibAUI_MGR_LIVE_RESIZE is part of ibAUI_MGR_DEFAULT and triggers a full Layout
	// pass through every pane on every mouse-move during border drag. Ghost-rect drag + commit on mouse-up stays lag-free.
	m_mgr.SetFlags(m_mgr.GetFlags() & ~ibAUI_MGR_LIVE_RESIZE);

#ifdef __WXMSW__
	SetIcon(wxICON(oes));
#endif
}

ibFrontendMainFrame::~ibFrontendMainFrame()
{
	if (s_instance == this)
		s_instance = nullptr;

	// ⚠ THE SLOT GOES BEFORE THE CHILDREN: they die after this body (~wxWindow), the inspector among them and in any
	// order — a metaobject the studio's tree holds asks the slot as it dies (~ibPropertyObject → GetProperty), and met
	// an inspector already freed (an exit, 2026-10-14). Unhooked, the two settle it between them (the notifier).
	m_objectInspector = nullptr;

	wxDELETE(m_docManager);

	// deinitialize the valueForm manager
	m_mgr.UnInit();

	// ~ibAuiMDIParentFrame deletes the Window menu itself: it leaves no bar still holding it. While a view's bar is shown,
	// the window's own holds it (SetMenuBar).
	RemoveWindowMenuOf(m_pMyMenuBar != nullptr ? m_pMyMenuBar : GetMenuBar(), GetWindowMenu());
}

#ifndef __WXOSX__
// bring window to front
void ibFrontendMainFrame::Raise()
{
#if __WXMSW__
	// Simulate a key press
	::keybd_event((BYTE)0, 0, 0 /* key press */, 0);
	::keybd_event((BYTE)0, 0, KEYEVENTF_KEYUP, 0);
#endif

	ibAuiMDIParentFrame::Raise();
}
#endif

void ibFrontendMainFrame::RaiseFrame()
{
	if (!m_callRaiseFrame && ibFrontendMainFrame::IsFocusable()) {
		CallAfter([&]() {
			ibFrontendMainFrame::Raise();
			m_callRaiseFrame = false;
			}
		);
		m_callRaiseFrame = true;
	}
}

#if wxUSE_MENUS
void ibFrontendMainFrame::SetMenuBar(wxMenuBar* pMenuBar)
{
	if (m_pMyMenuBar == nullptr) {

		//Remove the Window menu from the old menu bar
		RemoveWindowMenuOf(GetMenuBar(), GetWindowMenu());

		//Add the Window menu to the new menu bar.
		AddWindowMenu(pMenuBar);
	}

	wxFrame::SetMenuBar(pMenuBar);
}
#endif // wxUSE_MENUS

void ibFrontendMainFrame::CreatePropertyPane()
{
	if (m_mgr.GetPane(ibAUI_PANE_PROPERTY).IsOk())
		return;

	m_objectInspector = new ibObjectInspector(this, wxID_ANY);

	ibAuiPaneInfo paneInfo;
	paneInfo.Name(ibAUI_PANE_PROPERTY);
	paneInfo.CloseButton(true);
	paneInfo.MinimizeButton(false);
	paneInfo.MaximizeButton(false);
	paneInfo.DestroyOnClose(false);
	paneInfo.Caption(_("Properties"));
	paneInfo.MinSize(300, 0);
	paneInfo.Right();
	paneInfo.Show(false);

	m_mgr.AddPane(m_objectInspector, paneInfo);
}

void ibFrontendMainFrame::CreateBottomPane()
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
	// no caption: it had no title and no button, and the theme drew it as an empty bar over the tabs, a splitter of
	// nobody's (2026-11-12, Max: "the splitter here is not the theme's") - the pane is sized by its sash, the theme's,
	// while a page is open (ibFloatingNotebook)
	paneInfo.CaptionVisible(false);
	// framed by its book, as the documents' pane is (ibAuiManager::SetManagedWindow, the MDI client's): the pane's border
	// round the book's own frame was a second line beside it - three under the tabs with the status bar's (2026-11-12,
	// Max: "some stripes at the bottom"). On GTK3/Cocoa the same - the docking is the engine's there too
	paneInfo.PaneBorder(false);

	ibFloatingNotebook* auiNotebook = new ibFloatingNotebook(&m_mgr, paneInfo.name,
		wxID_ANY,
		wxDefaultPosition,
		wxDefaultSize,
		ibAUI_NB_BOTTOM | ibAUI_NB_TAB_MOVE | ibAUI_NB_SCROLL_BUTTONS);

	auiNotebook->AddPage(m_outputWindow, _("Messages"), false, wxArtProvider::GetBitmapBundle(wxART_MESSAGE, wxART_SERVICE, wxSize(16, 16)));
	auiNotebook->SetNullSelection();

	m_mgr.AddPane(auiNotebook, paneInfo);
}

ibWelcomeWindow* ibFrontendMainFrame::OnCreateWelcome(wxWindow* parent)
{
	return new ibWelcomeWindow(parent, m_fullName);
}

bool ibFrontendMainFrame::IsShownInspector()
{
	const ibAuiPaneInfo propertyPane = m_mgr.GetPane(ibAUI_PANE_PROPERTY);
	if (!propertyPane.IsOk()) return false;
	return propertyPane.IsShown();
}

void ibFrontendMainFrame::ShowInspector()
{
	ibAuiPaneInfo& propertyPane = m_mgr.GetPane(ibAUI_PANE_PROPERTY);
	if (!propertyPane.IsOk())
		return;
	if (!propertyPane.IsShown()) {
		propertyPane.Show();
		m_objectInspector->SetFocus();
		m_objectInspector->Raise();
		m_mgr.Update();
	}
}

ibPropertyObject* ibFrontendMainFrame::GetProperty() const
{
	if (m_objectInspector != nullptr)
		return m_objectInspector->GetSelectedObject();

	return nullptr;
}

bool ibFrontendMainFrame::SetProperty(ibPropertyObject* prop)
{
	if (m_objectInspector != nullptr) {
		m_objectInspector->SelectObject(prop);
		return true;
	}

	return false;
}

void ibFrontendMainFrame::CreateGUI()
{
	// The person's options first: the panes below show code and messages in their font, the menu takes their keys.
	LoadOptions();

	// The toolbar under the menu — the desktop's main toolbar (CreateWideGui): the doc manager's commands, enabled as it
	// answers.
	m_mainFrameToolbar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_LAYOUT | ibAUI_TB_OVERFLOW);
	m_mainFrameToolbar->SetToolBitmapSize(wxSize(16, 16));

	m_mainFrameToolbar->AddTool(wxID_NEW, _("New"), wxArtProvider::GetBitmapBundle(wxART_NEW, wxART_FRAME_ICON, wxSize(16, 16)), _("New"), wxItemKind::wxITEM_NORMAL);
	m_mainFrameToolbar->AddTool(wxID_OPEN, _("Open"), wxArtProvider::GetBitmapBundle(wxART_FILE_OPEN, wxART_FRAME_ICON, wxSize(16, 16)), _("Open"), wxItemKind::wxITEM_NORMAL);
	m_mainFrameToolbar->AddTool(wxID_SAVE, _("Save"), wxArtProvider::GetBitmapBundle(wxART_FILE_SAVE, wxART_FRAME_ICON, wxSize(16, 16)), _("Save"), wxItemKind::wxITEM_NORMAL);
	m_mainFrameToolbar->AddTool(wxID_SAVEAS, _("Save as"), wxArtProvider::GetBitmapBundle(wxART_FILE_SAVE_AS, wxART_FRAME_ICON, wxSize(16, 16)), _("Save as"), wxItemKind::wxITEM_NORMAL);
	m_mainFrameToolbar->AddSeparator();
	m_mainFrameToolbar->AddTool(wxID_FIND, _("Find"), wxArtProvider::GetBitmapBundle(wxART_FIND, wxART_FRAME_ICON, wxSize(16, 16)), _("Find"), wxItemKind::wxITEM_NORMAL);
	m_mainFrameToolbar->AddSeparator();
	m_mainFrameToolbar->AddTool(wxID_UNDO, _("Undo"), wxArtProvider::GetBitmapBundle(wxART_UNDO, wxART_FRAME_ICON, wxSize(16, 16)), _("Undo"), wxItemKind::wxITEM_NORMAL);
	m_mainFrameToolbar->AddTool(wxID_REDO, _("Redo"), wxArtProvider::GetBitmapBundle(wxART_REDO, wxART_FRAME_ICON, wxSize(16, 16)), _("Redo"), wxItemKind::wxITEM_NORMAL);

	m_mainFrameToolbar->Realize();

	ibAuiPaneInfo m_infoDefault;
	m_infoDefault.Name(wxT("mainTool"));
	m_infoDefault.Caption(wxT("Default"));
	m_infoDefault.ToolbarPane();
	m_infoDefault.Top();
	m_infoDefault.Row(1);
	m_infoDefault.Position(1);
	m_infoDefault.CloseButton(false);
	m_infoDefault.DestroyOnClose(false);

	m_mgr.AddPane(m_mainFrameToolbar, m_infoDefault);

	// …and the toolbar of the active view, beside it — shown while that view has tools (ActivateView).
	m_docToolbar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_LAYOUT | ibAUI_TB_OVERFLOW);
	m_docToolbar->SetToolBitmapSize(wxSize(16, 16));

	ibAuiPaneInfo m_infoAdditional;
	m_infoAdditional.Name(wxT("additional"));
	m_infoAdditional.Caption(wxT("Additional"));
	m_infoAdditional.ToolbarPane();
	m_infoAdditional.Top();
	m_infoAdditional.Row(1);
	m_infoAdditional.Position(1);
	m_infoAdditional.CloseButton(false);
	m_infoAdditional.DestroyOnClose(false);
	m_infoAdditional.Hide();

	m_mgr.AddPane(m_docToolbar, m_infoAdditional);

	CreatePropertyPane();

	InitializeDefaultMenu();

	// The messages — every mode's: a tab along the bottom, as the desktop's.
	m_outputWindow = new ibOutputWindow(this);
	CreateBottomPane();

	// The bar along the bottom — the desktop's.
	SetStatusBar(new ibDocBottomStatusBar(this));

	SetMinSize(wxSize(400, 380));

	// tell the manager to "commit" all the changes just made
	m_mgr.Update();
}

void ibFrontendMainFrame::LoadOptions()
{
	// Disable logging since it's ok if the options file is not there.
	wxLogNull logNo;

	// The person's directory, where the desktop designer keeps its options.xml — this mode's file beside it, written by
	// SaveOptions. A file that is not well-formed is as none.
	const wxString path = GetOptionsFile(m_mode).GetFullPath();
	wxFile file;
	wxString text;
	if (!file.Open(path) || !file.ReadAll(&text, wxConvUTF8))
		return;

	// …kept as read: the keys go over the defaults each time the menu is built (UpdateHotKeys).
	try {
		m_options.Load(text, path);
	}
	catch (const ibCoreException&) {
		return;
	}

	const ibXmlNode* const root = m_options.GetRoot();
	if (root == nullptr || root->GetName() != wxT("options"))
		return;

	for (const ibXmlNode* node = root->GetChildren(); node != nullptr; node = node->GetNext()) {
		if (node->GetName() == wxT("editor"))
			m_editorSettings.Load(node);
		else if (node->GetName() == wxT("fontcolor"))
			m_fontColorSettings.Load(node);
	}
}

void ibFrontendMainFrame::SaveOptions()
{
	// Disable logging since it's ok if the options file saving isn't successful.
	wxLogNull logNo;

	ibXmlWriter writer(ibT("options.xml"), ibCodePage::Of(ibCodePage::kUtf8));
	writer.SetIndent(true);
	writer.WriteXmlDeclaration(ibT("UTF-8"));
	writer.WriteStartElement(wxT("options"), ibString());
	m_fontColorSettings.Save(writer, wxT("fontcolor"));
	m_editorSettings.Save(writer, wxT("editor"));
	m_keyBinder.Save(writer, wxT("shortcuts"));
	writer.WriteEndElement();
	writer.Finish();
	const ibString text = writer.Take();

	// Make sure the directory exists.
	const wxFileName fileName = GetOptionsFile(m_mode);
	fileName.Mkdir(wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
	wxFile file(fileName.GetFullPath(), wxFile::write);
	if (file.IsOpened())
		file.Write(text, wxConvUTF8);

	// Kept as written: the keys go over the defaults each time the menu is built (UpdateHotKeys).
	m_options.Load(text);
}

void ibFrontendMainFrame::InitializeDefaultMenu()
{
	// ONE COMMAND, ONE PICTURE, wherever it is pressed from — wx's own stock pictures, and wx's own stock labels and keys.
	const auto stockPicture = [](wxMenuItem* item, const wxArtID& art) {
		item->SetBitmap(wxArtProvider::GetBitmapBundle(art, wxART_MENU, wxSize(16, 16)));
		return item;
	};

	m_menuFile = new ibMenu();
	stockPicture(m_menuFile->Append(wxID_NEW), wxART_NEW);
	stockPicture(m_menuFile->Append(wxID_OPEN), wxART_FILE_OPEN);

	stockPicture(m_menuFile->Append(wxID_CLOSE), wxART_CLOSE);
	stockPicture(m_menuFile->Append(wxID_SAVE), wxART_FILE_SAVE);
	stockPicture(m_menuFile->Append(wxID_SAVEAS), wxART_FILE_SAVE_AS);
	m_menuFile->Append(wxID_REVERT, _("Re&vert..."));

	m_menuFile->AppendSeparator();
	stockPicture(m_menuFile->Append(wxID_PRINT), wxART_PRINT);
	m_menuFile->Append(wxID_PREVIEW);

	m_menuFile->AppendSeparator();
	stockPicture(m_menuFile->Append(wxID_EXIT), wxART_QUIT);

	// A history of files visited — the person's, kept on this computer: the server knows nothing of it.
	m_docManager->FileHistoryUseMenu(m_menuFile);
#if wxUSE_CONFIG
	m_docManager->FileHistoryLoad(*wxConfig::Get());
#endif // wxUSE_CONFIG

	m_menuEdit = new ibMenu();
	stockPicture(m_menuEdit->Append(wxID_UNDO), wxART_UNDO);
	stockPicture(m_menuEdit->Append(wxID_REDO), wxART_REDO);
	m_menuEdit->AppendSeparator();
	stockPicture(m_menuEdit->Append(wxID_CUT), wxART_CUT);
	stockPicture(m_menuEdit->Append(wxID_COPY), wxART_COPY);
	stockPicture(m_menuEdit->Append(wxID_PASTE), wxART_PASTE);
	stockPicture(m_menuEdit->Append(wxID_DELETE), wxART_DELETE);
	m_menuEdit->Append(wxID_SELECTALL);
	m_menuEdit->AppendSeparator();
	stockPicture(m_menuEdit->Append(wxID_FIND), wxART_FIND);

	wxMenuBar* const bar = new ibMenuBar();
	bar->Append(m_menuFile, ibGetStockLabel(wxID_FILE));
	bar->Append(m_menuEdit, ibGetStockLabel(wxID_EDIT));
	if (m_menuApplication != nullptr)
		bar->Append(m_menuApplication, _("Application"));
	if (m_menuDebug != nullptr)
		bar->Append(m_menuDebug, _("Debug"));
	if (m_menuHelp != nullptr)
		bar->Append(m_menuHelp, ibGetStockLabel(wxID_HELP, wxSTOCK_NOFLAGS));
	SetMenuBar(bar);
	UpdateHotKeys();
}

void ibFrontendMainFrame::SetDefaultHotKeys()
{
	// Setup the hotkeys.
	m_keyBinder.SetShortcut(wxID_NEW, wxT("Ctrl+N"));
	m_keyBinder.SetShortcut(wxID_SAVE, wxT("Ctrl+S"));
	m_keyBinder.SetShortcut(wxID_UNDO, wxT("Ctrl+Z"));
	m_keyBinder.SetShortcut(wxID_REDO, wxT("Ctrl+Y"));

	m_keyBinder.SetShortcut(wxID_CUT, wxT("Ctrl+X"));
	m_keyBinder.SetShortcut(wxID_COPY, wxT("Ctrl+C"));
	m_keyBinder.SetShortcut(wxID_PASTE, wxT("Ctrl+V"));
	m_keyBinder.SetShortcut(wxID_SELECTALL, wxT("Ctrl+A"));
	m_keyBinder.SetShortcut(wxID_FIND, wxT("Ctrl+F"));
}

void ibFrontendMainFrame::UpdateHotKeys()
{
	wxMenuBar* const bar = GetMenuBar();
	if (bar == nullptr)
		return;

	// Built anew with the bar: its commands, every default — and then the person's keys over them, as the desktop
	// designer's LoadOptions puts them (a command they changed takes theirs, the rest keep the default).
	m_keyBinder.ClearCommands();
	m_keyBinder.AddCommandsFromMenuBar(bar);

	SetDefaultHotKeys();
	for (const auto& item : m_menuItems) {
		if (!item.second.shortcut.IsEmpty())
			m_keyBinder.SetShortcut(item.first, item.second.shortcut);
	}
	for (const auto& item : m_viewShortcuts)
		m_keyBinder.SetShortcut(item.first, item.second);

	const ibXmlNode* const root = m_options.GetRoot();
	const ibXmlNode* const shortcuts = root != nullptr ? FindChildNode(root, wxT("shortcuts")) : nullptr;
	if (shortcuts != nullptr)
		m_keyBinder.Load(shortcuts);

	m_keyBinder.UpdateWindow(this);
	m_keyBinder.UpdateMenuBar(bar);
}

bool ibFrontendMainFrame::Show(bool show)
{
	if (!show)
		return ibAuiMDIParentFrame::Show(false);

	// Already up — nothing to build, nothing to ask.
	if (IsShown())
		return true;

	// GUI FIRST, then the login: the start runs there (BeforeStart, OnStart), and what it says and asks is drawn into
	// the panes the GUI builds.
	CreateGUI();

	ibProtocolNode answer;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;

	// ⭐ CONNECTED, THEN LET IN (protocol 11) — the client made with its session anonymous, the names the login window offers
	// read in it, and a person let in once. A base with users and no name given asks first: no login is made only to be
	// refused. A refused name or password asks again, on a client connected anew — the refused one went with it — until
	// the login goes through or the person cancels it.
	bool loggedIn = false;
	bool cancelled = false;
	std::vector<ibString> users;
	if (m_communicator->Connect(m_mode, users, refusal, error)) {
		for (bool asking = m_user.IsEmpty() && !users.empty();; asking = true) {
			if (asking) {
				// …asked no more once the client is going: a close nobody can refuse ended the window up (OnCloseWindow).
				ibDialogAuthentication dlg(users);
				dlg.SetLogin(m_user);
				if (m_exitGranted || dlg.ShowModal() == wxID_CANCEL) {
					cancelled = true;
					break;
				}
				m_user = dlg.GetLogin();
				m_password = dlg.GetPassword();
			}
			loggedIn = m_communicator->Login(m_user, m_password, answer, refusal, error, GetStartSchemas());
			if (loggedIn || refusal != ibProtocol::ibRefusal::LoginRefused)
				break;
			ibMessageBox(error, GetTitle(), wxOK | wxICON_ERROR);
			if (!m_communicator->Connect(m_mode, users, refusal, error))
				break;
		}
	}
	// ⭐ WHOEVER GOT IN IS WHO A LAUNCH CARRIES — the studio's debug run and a program started beside it
	// (ibApplicationData::RunApplication). Asked in the login window, the name and the password stayed here and went with
	// it: every debug run asked for the login again (2026-12-18). Running as another user is a launch of its own, not this one.
	if (loggedIn) {
		appData->m_strIBUser = m_user;
		appData->m_strIBPassword = m_password;
	}
	m_password.clear();
	if (!loggedIn) {
		// The client connected and nobody let in — the login window cancelled — goes now, not by the server's limit.
		m_communicator->Logout();
		// A start that ended the run itself (its BeforeStart cancelled it, a debugger's Stop in it) is no failure to say:
		// the person ended it, or saw what it said — the desktop's start goes as quietly (enterprise/mainApp.cpp, Cancelled).
		// Nor is a login window the person cancelled. ⭐ Anything else is ONE road, said as what it is: not let in, and not
		// for the name or the password — those the login window asked again (2026-12-14).
		if (!cancelled && refusal != ibProtocol::ibRefusal::StartRefused)
			ibMessageBox(ibString::Format(_("Could not log in: %s"), !error.IsEmpty() ? error : ibString(_("The start was refused."))),
				GetTitle(), wxOK | wxICON_ERROR);
		return false;
	}

	// THE WORKSPACE WHILE NO TAB IS OPEN — greeting the person the login named, in the client window, kept to its size less
	// a margin of the docking's ground round it; shown while the window holds no tab (Draw).
	m_fullName = answer.GetString(ibProtocol::ibLogin::FullName);
	if (ibAuiMDIClientWindow* const client = GetClientWindow()) {
		m_welcome = OnCreateWelcome(client);
		const auto place = [this, client]() {
			m_welcome->SetSize(wxRect(client->GetClientSize()).Deflate(client->FromDIP(2)));
		};
		place();
		client->Bind(wxEVT_SIZE, [place](wxSizeEvent& event) {
			event.Skip();
			place();
		});
		m_welcome->Show(client->GetPageCount() == 0);
	}

	// WHAT THE SERVER SAYS UNASKED — the frame changed by itself (a report composed, a question asked by work nobody
	// called): the frame read beside the window and drawn once it is here (PostFrame); told on another thread.
	m_communicator->Listen([this]() { CallAfter(&ibFrontendMainFrame::PostFrame); });

	SetClientSize(FromDIP(wxSize(800, 600)));
	Center();
	Settle(answer);

	// EXIT ALREADY — the start went no further (a debugger's Stop at a breakpoint in it): the window is not shown at all,
	// as the desktop's is not when its start ends the run, and whoever showed it takes it down. Shown, it flashed up and
	// went with the Exit the same answer carried.
	if (m_exitGranted)
		return false;

	// The window's own parts, once the start has run and nothing of it is pending.
	CreateStartupPage();

	// THE ASSISTANT'S PORT, when the person's settings ask for it. Nothing starts that the settings did not ask for, and a
	// person whose roles do not give it is refused the schema: GetMcpServer answers none.
	if (ibMcpServer* const assistant = ibApplicationInstance::GetMcpServer(); assistant != nullptr && assistant->GetSettings().m_enabled) {
		ibString assistantRefusal;
		if (!assistant->Start(assistantRefusal) && !assistantRefusal.IsEmpty())
			wxLogWarning(wxT("%s"), wxString(assistantRefusal));
	}

	// …LAID OUT AND LET GO BEFORE IT IS SHOWN — a view activated as the start was drawn froze the window and left its panes
	// to the next turn (UpdateManager), which came after the window was on the screen: the cloak let out an empty window,
	// and its parts were painted one after another, laid out last (2026-12-03, frame by frame).
	if (m_callUpdateFrameManager)
		UpdateFrameManager();

	{
		// …on the screen whole, the panes and the start page painted: a white window first, its parts after, otherwise
		const ibWindowShowLocker locker(this);
		if (!ibAuiMDIParentFrame::Show(true))
			return false;
	}
	SetFocus();
	Raise();
	// …and the messages its start said, opened below — the desktop's (ibFrontendMainFrameWorkspace::Show): drawn before
	// the window was shown, they took no focus (ibOutputWindow::Output).
	if (m_outputWindow != nullptr && !m_outputWindow->IsEmpty())
		m_outputWindow->SetFocus();

	// …and what the login read beside the frame (GetStartSchemas), each shown as a call of its own would have been.
	for (const ibProtocolNode& read : answer.FindChild(ibProtocol::ibLogin::Read).Children())
		ShowSchema(static_cast<ibProtocol::ibSchema::ibKind>(read.GetInt(ibProtocol::ibLogin::Schema)), read);
	return true;
}

bool ibFrontendMainFrame::Destroy()
{
	// The client goes with the window: its session is torn down by the server, with whatever it still had open.
	m_closingWindow = true;
	// The assistant's port goes first: it carries over the connection the logout closes.
	ibApplicationInstance::StopMcpServer();
	if (m_frameAnswer.valid())
		m_frameAnswer.wait();   // its thread tells this window
	m_communicator->Logout();

	// …and the tabs' documents here with it: the frame has no tab any more, so none of them asks the server
	// (ibTabDocument::Close). The files opened last stay for the next run.
	if (m_docManager != nullptr) {
		m_docManager->CloseDocuments(true);
#if wxUSE_CONFIG
		m_docManager->FileHistorySave(*wxConfig::Get());
#endif // wxUSE_CONFIG
		m_docManager->FileHistoryRemoveMenu(m_menuFile);
	}

	return ibAuiMDIParentFrame::Destroy();
}

// ⭐ WHAT CHANGED BY ITSELF IS READ BESIDE THE WINDOW. Asked for as the window's own call, the frame was waited for on the
// window's thread, behind the work its session was at; and the news that came meanwhile put the next call among the events
// due, which wx runs until none is left (wxAppConsoleBase::ProcessPendingEvents) — with an assistant at work there always
// was one, and the window answered nobody until it stopped: 7.9 s of the 8 measured (2026-12-26).
void ibFrontendMainFrame::PostFrame()
{
	if (!m_communicator->IsLoggedIn())
		return;
	// One at a time: said again while one is out, it is read again once that one is drawn.
	m_frameChanged = m_frameAnswer.valid();
	if (m_frameChanged)
		return;

	const unsigned int number = ++m_framePostCount;
	m_frameAnswer = std::async(std::launch::async, [this, number]() {
		ibFrameAnswer frame;
		frame.called = m_communicator->Frame(frame.answer, frame.refusal, frame.error);
		CallAfter([this, number]() {
			if (number == m_framePostCount)   // …else a call waited for it, and another is out
				SettleFrame();
		});
		return frame;
	});
}

void ibFrontendMainFrame::SettleFrame()
{
	// None out, or a call under way — it is settled as that one is (CallSettled).
	if (!m_frameAnswer.valid() || m_calling != m_asking.size())
		return;

	const ibFrameAnswer frame = m_frameAnswer.get();
	++m_calling;
	if (frame.called) {
		m_communicator->Take(frame.answer);
		Settle(frame.answer);
	}
	else {
		Refused(frame.refusal, frame.error);
	}
	--m_calling;

	CallSettled();
	if (m_frameChanged)
		PostFrame();
}

bool ibFrontendMainFrame::Call(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& answer)
{
	SettleFrame();   // the frame out first: this call would wait for the connection all the same, and names the frame it holds
	// Under way until it has settled — its questions asked, its refusal said: a call posted meanwhile waits for it.
	++m_calling;
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	const bool called = m_communicator->Call(method, params, answer, refusal, error);
	if (called)
		Settle(answer);
	else
		Refused(refusal, error);
	--m_calling;

	CallSettled();
	return called;
}

bool ibFrontendMainFrame::ListenMcp(std::function<void(const ibProtocolNode& news)> told, ibProtocol::ibRefusal& refusal,
	ibString& error)
{
	return m_communicator->ListenMcp(std::move(told), refusal, error);
}

bool ibFrontendMainFrame::Mcp(const ibProtocolNode& params, ibProtocolNode& result, ibProtocol::ibRefusal& refusal,
	ibString& error)
{
	return m_communicator->Mcp(params, result, refusal, error);
}

bool ibFrontendMainFrame::Call(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& answer,
	ibProtocol::ibRefusal& refusal, ibString& error)
{
	SettleFrame();
	++m_calling;
	const bool called = m_communicator->Call(method, params, answer, refusal, error);
	if (called)
		Settle(answer);
	else if (refusal == ibProtocol::ibRefusal::NoSession)
		Refused(refusal, error);
	--m_calling;

	CallSettled();
	return called;
}

void ibFrontendMainFrame::CallSettled()
{
	// Exit done, the client goes from the main loop's idle (OnIdle), not from here: posted from here, the close was made in
	// whatever loop came round first — a modal's, over a call still on the stack (#715).
	if (m_calling != m_asking.size())
		return;
	if (!m_posted.empty())
		CallAfter(&ibFrontendMainFrame::CallPosted);
	if (m_frameAnswer.valid() && m_frameAnswer.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		CallAfter(&ibFrontendMainFrame::SettleFrame);
}

void ibFrontendMainFrame::Post(ibProtocol::ibMethod method, const ibProtocolNode& params)
{
	m_posted.push_back(ibPostedCall{ method, params });
	CallAfter(&ibFrontendMainFrame::CallPosted);
}

bool ibFrontendMainFrame::Hold(const ibProtocolNode& event)
{
	// A call posted and not made yet goes first — a text committed as the focus leaves its field: the focus is held once
	// that call is made (CallPosted).
	if (!m_posted.empty()) {
		m_posted.back().held.push_back(event);
		return true;
	}
	return m_communicator->Hold(event);
}

void ibFrontendMainFrame::CloseTab(long long tabId)
{
	// Once — a key held, a second Escape, the button pressed while the first close asks about what is unsaved: the
	// tab is closing until that close has been answered.
	if (!m_tabsClosing.insert(tabId).second)
		return;

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibFrame::Tab, tabId);
	Post(ibProtocol::ibMethod::Close, params);
}

bool ibFrontendMainFrame::Fetch(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& answer)
{
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	const bool done = method == ibProtocol::ibMethod::Fetch
		? m_communicator->Fetch(params, answer, refusal, error)
		: m_communicator->Call(method, params, answer, refusal, error);
	if (done)
		return true;
	// ⭐ THE ENGINE'S EXCEPTION IS THE CLIENT'S — a read that failed came back as false, and a table took it for no rows:
	// a folder read anew showed empty, and nobody was told why (2026-10-29).
	if (refusal == ibProtocol::ibRefusal::Exception)
		ibCoreException::Error(ibT("%s"), error);
	return false;
}

void ibFrontendMainFrame::ShowSchema(ibProtocol::ibSchema::ibKind schema, const ibProtocolNode& shown)
{
	if (schema == ibProtocol::ibSchema::ibKind::ActiveUser) {
		ibDialogActiveUser dialog(this, shown);
		dialog.ShowModal();
	}
	else if (schema == ibProtocol::ibSchema::ibKind::About) {
		ibDialogAbout dialog(this, shown);
		dialog.ShowModal();
	}
	else if (schema == ibProtocol::ibSchema::ibKind::FullTextSearch) {
		ibDialogFullTextSearch dialog(this, shown);
		dialog.ShowModal();
	}
	else if (schema == ibProtocol::ibSchema::ibKind::Search) {
		// Not modal: what is found opens beside it. Switched off - said, and nothing to search in.
		if (!shown.GetBool(ibProtocol::ibSchema::ibFullTextSearch::Enabled)) {
			wxMessageBox(_("Full-text search is switched off in this base. It is switched on in Administration - Full-text search index."),
				_("Find in data"), wxOK | wxICON_INFORMATION, this);
			return;
		}
		(new ibDialogFullTextFind(this))->Show();
	}
	else if (schema == ibProtocol::ibSchema::ibKind::Debugging || schema == ibProtocol::ibSchema::ibKind::McpServer) {
		ShowOptions(schema, shown);
	}
	else if (schema == ibProtocol::ibSchema::ibKind::Style) {
		// The theme - the three, the one chosen on this machine marked; another chosen is kept here (kThemeEntry) and is
		// in force AT ONCE (Max, 2026-11-24: "I switch and nothing happens"): wx sets the look and tells the main window,
		// whose windows each take their colours anew (wxEVT_SYS_COLOUR_CHANGED - OnSysColourChanged here and the
		// windows' own); the next start builds the window in it (the frame's constructor).
		const wxString choices[] = { _("As the system is set"), _("Light"), _("Dark") };
		ibSingleChoiceDialog dialog(this, _("The theme the interface is painted in:"), _("Theme"), WXSIZEOF(choices), choices);
		const long theme = wxConfig::Get()->ReadLong(kThemeEntry, static_cast<long>(wxApp::Appearance::System));
		dialog.SetSelection(theme >= 0 && theme < static_cast<long>(WXSIZEOF(choices)) ? static_cast<int>(theme) : 0);
		if (dialog.ShowModal() == wxID_OK && dialog.GetSelection() != theme) {
			wxConfig::Get()->Write(kThemeEntry, static_cast<long>(dialog.GetSelection()));
			wxTheApp->SetAppearance(static_cast<wxApp::Appearance>(dialog.GetSelection()));
#ifdef __WXMSW__
			// …and the program's other windows: wx on MSW tells its top window alone (MSWEnableDarkMode) - a pane floated
			// off stayed in the look before. The system's own switch tells each, as GTK and Cocoa do.
			for (wxWindow* const window : wxTopLevelWindows) {
				if (window != wxTheApp->GetTopWindow())
					window->SendSysColourChangedEvents();
			}
#endif
		}
	}
}

void ibFrontendMainFrame::ShowOptions(ibProtocol::ibSchema::ibKind schema, const ibProtocolNode& shown)
{
	// The pages edit copies; the frame takes them back only on OK.
	ibDialogSettings dialog(this);
	dialog.GetKeyBinderPanel()->SetSettings(m_keyBinder);
	dialog.GetFontColorSettingsPanel()->SetSettings(m_fontColorSettings);
	dialog.GetEditorSettingsPanel()->SetSettings(m_editorSettings);

	// ASSISTANT ACCESS, for whom it is given: the studio's item is its schema, shown already; the application's item is
	// Debugging, so it is asked there. Its settings lie on this machine.
	ibMcpServer* const mcpServer = schema == ibProtocol::ibSchema::ibKind::McpServer
		? ibApplicationInstance::GetMcpServer(shown) : ibApplicationInstance::GetMcpServer();
	ibPanelMcpSettings* const mcpSettings = mcpServer != nullptr ? dialog.AddMcpSettingsPanel() : nullptr;
	if (mcpServer != nullptr) {
		mcpSettings->SetSettings(mcpServer->GetSettings());
		mcpSettings->SetEndpoint(mcpServer->GetEndpoint());
	}

	if (schema == ibProtocol::ibSchema::ibKind::Debugging)
		dialog.AddDebugSettingsPanel(shown);

	if (dialog.ShowModal() == wxID_OK)
	{
		if (mcpServer != nullptr) {
			// A running port is NOT moved by this: it keeps the address it took
			// until somebody stops and starts it, which is the only way a page can
			// say one thing while a client talks to another and be caught at it.
			mcpServer->SaveSettings(mcpSettings->GetSettings());
		}

		// The keys chosen, onto the bar's commands; what the profile holds for a command not on the bar now (a view's, its
		// tab not the active one) stays, to be written back (ibKeyBinder::Load)
		const ibKeyBinder chosen = dialog.GetKeyBinderPanel()->GetSettings();
		m_keyBinder.ClearCommands();
		for (unsigned int i = 0; i < chosen.GetNumCommands(); ++i)
			m_keyBinder.AddCommand(chosen.GetCommand(i));
		m_keyBinder.UpdateWindow(this);
#if wxUSE_MENUBAR
		m_keyBinder.UpdateMenuBar(GetMenuBar());
#endif

		m_fontColorSettings = dialog.GetFontColorSettingsPanel()->GetSettings();
		m_editorSettings = dialog.GetEditorSettingsPanel()->GetSettings();
		UpdateEditorOptions();
	}

	SaveOptions();
}

void ibFrontendMainFrame::UpdateEditorOptions()
{
	// Every document's views told — a module's sets its editor anew, a form's its Module page, a text's and the
	// assistant's their own (OnUpdate) — and the output window.
	for (ibFrontendDocument* const doc : m_docManager->GetDocumentsVector())
		doc->UpdateAllViews();
	if (m_outputWindow != nullptr)
		m_outputWindow->SetFontColorSettings(m_fontColorSettings);
}

bool ibFrontendMainFrame::AllowClose()
{
	// The road the menu's Exit takes — the server closes each tab but the start page, asking about what is unsaved, and
	// says Exit when every one closed (Draw). A session already gone has nothing to keep.
	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibFrame::Command, static_cast<long long>(ibProtocol::ibFrame::ibCommand::Exit));
	Call(ibProtocol::ibMethod::Command, params, answer);
	return m_exitGranted || !m_communicator->IsLoggedIn();
}

void ibFrontendMainFrame::Draw(const ibProtocolNode& answer)
{
	// ⭐ AN ANSWER THAT IS NOT A FRAME — a schema's tree, a fetch's rows — CHANGED NOTHING IN THE WINDOW: the frame held
	// stays (ibCommunicator::Take asks the same). Drawn whole, it rebuilt the inspector under the property window that
	// asked it (Synonym's "..." → its languages) — the grid's rows freed under the button still dispatching (2026-10-14).
	if (!answer.Has(ibProtocol::ibFrame::Frame))
		return;

	// THE INSPECTOR'S ROWS OF WHAT A DOOR ACTED ON (an edit, a new object, a tab opened over one) — received for the
	// object before anything is drawn: the tree drawn below may select it, and its object takes them in instead of asking.
	for (const ibProtocolNode& rows : answer.FindChild(ibProtocol::ibFrame::Properties).Children())
		ibValueMetaObject::Receive(rows.GetInt(ibProtocol::ibFrame::Tab), rows.GetId(), rows);

	const ibProtocolNode& frame = m_communicator->GetFrame();

	// ⭐ WHAT THE ANSWER CHANGED IS DRAWN — its patch names it, and a part it does not name is as it was; a frame sent
	// whole is drawn whole.
	const ibProtocolNode patch = answer.FindChild(ibProtocol::ibFrame::Patch);
	const bool whole = !patch.IsNode();

	// THE LANGUAGE TEXT IS READ IN — the session's, as the server says it, before anything is drawn: a caption held
	// whole (a property's Synonym) reads in it, as the desktop's read in its application's.
	if (whole || patch.Has(ibProtocol::ibFrame::Language))
		ibBackendLocalization::SetUserLanguage(frame.GetString(ibProtocol::ibFrame::Language));

	if (whole || patch.Has(ibProtocol::ibFrame::Title)) {
		const wxString title = frame.GetString(ibProtocol::ibFrame::Title);
		if (!title.IsEmpty() && title != GetTitle())
			SetTitle(title);
	}
	if (GetStatusBar() != nullptr && (whole || patch.Has(ibProtocol::ibFrame::Status)))
		SetStatusText(frame.GetString(ibProtocol::ibFrame::Status));
	if (GetStatusBar() != nullptr && (whole || patch.Has(ibProtocol::ibFrame::Version) || patch.Has(ibProtocol::ibFrame::Platform))) {
		// The application's version, then the platform's that serves it.
		wxString versions = frame.GetString(ibProtocol::ibFrame::Version);
		const wxString platform = frame.GetString(ibProtocol::ibFrame::Platform);
		if (!platform.IsEmpty())
			versions += (versions.IsEmpty() ? wxString() : wxString(wxT(" \u00B7 "))) + wxT("OES ") + platform;
		SetStatusText(versions, ibDocBottomStatusBar::FieldVersions);
	}

	if (whole || patch.Has(ibProtocol::ibFrame::Menu))
		DrawMenu(frame.FindChild(ibProtocol::ibFrame::Menu));
	if (whole || patch.Has(ibProtocol::ibFrame::Templates))
		DrawTemplates(frame.FindChild(ibProtocol::ibFrame::Templates));

	// ⭐ A TAB AND ITS VIEW COME UP AS ONE. A view is built when its first frame is drawn, after the tab: thawed between
	// the two, the person watched the composer's panel be born — a dot in the corner, then its pages, then its layout.
	// The one freeze of the answer: the tabs drawn (DrawTabs) and the tab switched to (DrawView) hold none of their own.
	{
		wxWindowUpdateLocker freeze;
		ibAuiMDIClientWindow* const client = GetClientWindow();
		if (client != nullptr && (whole || patch.Has(ibProtocol::ibFrame::Tabs) || patch.Has(ibProtocol::ibFrame::ActiveTab)))
			freeze.Lock(client);

		if (whole || patch.Has(ibProtocol::ibFrame::Tabs))
			DrawTabs(frame.FindChild(ibProtocol::ibFrame::Tabs));
		DrawFrame(frame, patch);
		DrawView(frame.GetInt(ibProtocol::ibFrame::ActiveTab), frame.FindChild(ibProtocol::ibFrame::View), patch);
		TakeChosen(frame);   // …and a value chosen for a cell no window asked for (ChooseValue)

		// …and the workspace's welcome while no tab stands in it — once more after the events now queued: a tab joins the
		// notebook when its window is shown (ibAuiMDIChildFrame::Show), which may come after the tabs are drawn.
		const auto welcome = [this]() {
			ibAuiMDIClientWindow* const shownIn = GetClientWindow();
			if (m_welcome != nullptr && shownIn != nullptr)
				m_welcome->Show(shownIn->GetPageCount() == 0);
		};
		welcome();
		CallAfter(welcome);
	}

	// THE EVENTS — what happened since the last answer: read from the answer, never kept in the frame. Exit done: the
	// client goes once its call has settled (Call, AllowClose).
	if (answer.GetBool(ibProtocol::ibFrame::Exit))
		m_exitGranted = true;
	// Closed as the person closes it: its own [X], once this call has settled — the questions it asks run a message loop.
	if (answer.GetBool(ibProtocol::ibFrame::Close))
		CallAfter([this]() { Close(); });
	// A debugger left its loop — the window raised, as the desktop's raised its own after the loop.
	if (answer.GetBool(ibProtocol::ibFrame::Raise))
		RaiseFrame();
	if (m_outputWindow != nullptr) {
		if (answer.GetBool(ibProtocol::ibFrame::Clear))
			m_outputWindow->Clear();
		const std::vector<ibProtocolNode> messages = answer.FindChild(ibProtocol::ibFrame::Messages).Children();
		for (const ibProtocolNode& message : messages) {
			const wxString text = message.GetString(ibProtocol::ibFrame::ibMessage::Text);
			const ibProtocol::ibFrame::ibMessage::ibLevel level = LevelOf(message.GetInt(ibProtocol::ibFrame::ibMessage::Level));
			// …with its place when it has one (a script's failure): its lines, double-clicked, open the module there.
			const wxString module = message.GetString(ibProtocol::ibFrame::ibMessage::Module);
			if (module.IsEmpty())
				m_outputWindow->Output(text, level);
			else
				m_outputWindow->Output(text, level, message.GetString(ibProtocol::ibFrame::ibMessage::File), module,
					static_cast<int>(message.GetInt(ibProtocol::ibFrame::ibMessage::Line)));
		}
	}
}

void ibFrontendMainFrame::DrawMenu(const ibProtocolNode& menu)
{
	// One of the same shape — only what may be pressed is set.
	ibString shape;
	ShapeOf(menu, shape);
	if (shape == m_menuShape) {
		std::function<void(const ibProtocolNode&)> enable = [this, &enable](const ibProtocolNode& items) {
			for (const ibProtocolNode& item : items.Children()) {
				if (item.GetBool(ibProtocol::ibFrame::ibMenu::Separator))
					continue;
				if (item.Has(ibProtocol::ibFrame::ibMenu::Command) || item.Has(ibProtocol::ibFrame::ibMenu::Schema))
					GetMenuBar()->Enable(MenuIdOf(item), item.GetBool(ibProtocol::ibFrame::ibMenu::Enabled));
				else
					enable(item);
			}
		};
		enable(menu);
		return;
	}

	// Built anew — the window's own bar, never a view's merged one: that one is merged again from it below.
	if (m_pMyMenuBar != nullptr)
		SetChildMenuBar(nullptr);

	// Each command and schema under its id of the menu's range (MenuIdOf), its picture the art provider's (the
	// desktop's stockPicture) or its own by its id (the desktop's SetBitmap — an engine's, kept here); its key is put on
	// once the bar is up (UpdateHotKeys).
	m_menuShape = shape;
	m_menuItems.clear();
	std::function<void(wxMenu*, const ibProtocolNode&)> fill = [this, &fill](wxMenu* into, const ibProtocolNode& items) {
		for (const ibProtocolNode& item : items.Children()) {
			if (item.GetBool(ibProtocol::ibFrame::ibMenu::Separator)) {
				into->AppendSeparator();
				continue;
			}
			const wxString title = item.GetString(ibProtocol::ibFrame::ibMenu::Title);
			if (item.Has(ibProtocol::ibFrame::ibMenu::Command) || item.Has(ibProtocol::ibFrame::ibMenu::Schema)) {
				const int id = MenuIdOf(item);
				wxMenuItem* const added = into->Append(id, title);
				if (item.Has(ibProtocol::ibFrame::ibMenu::Picture)) {
					const wxBitmap picture = ibProtocolPicture(item, ibProtocol::ibFrame::ibMenu::Picture);
					if (picture.IsOk())
						added->SetBitmap(picture);
				}
				added->Enable(item.GetBool(ibProtocol::ibFrame::ibMenu::Enabled));
				m_menuItems[id] = MenuItemOf(item);
				continue;
			}
			wxMenu* const submenu = new ibMenu();
			fill(submenu, item);
			into->AppendSubMenu(submenu, title);
		}
	};

	// File and Edit first — the window's own, moved over as they are: the files opened last are kept in File's. A mode's
	// Application and Debug go over with them, after Edit; its Help, last.
	wxMenuBar* const previous = GetMenuBar();
	for (wxMenu* const own : { m_menuFile, m_menuEdit, m_menuApplication, m_menuDebug, m_menuHelp }) {
		for (size_t pos = 0; previous != nullptr && pos < previous->GetMenuCount(); ++pos) {
			if (previous->GetMenu(pos) == own) {
				previous->Remove(pos);
				break;
			}
		}
	}
	// …the active view's own taken out of it and let go of - built again into the new bar below (ActivateView)
	ClearMenus(previous, m_viewMenus, m_viewShortcuts);

	wxMenuBar* const bar = new ibMenuBar();
	bar->Append(m_menuFile, ibGetStockLabel(wxID_FILE));
	bar->Append(m_menuEdit, ibGetStockLabel(wxID_EDIT));
	if (m_menuApplication != nullptr)
		bar->Append(m_menuApplication, _("Application"));
	if (m_menuDebug != nullptr)
		bar->Append(m_menuDebug, _("Debug"));
	for (const ibProtocolNode& top : menu.Children()) {
		wxMenu* const submenu = new ibMenu();
		fill(submenu, top);
		bar->Append(submenu, top.GetString(ibProtocol::ibFrame::ibMenu::Title));
	}
	if (m_menuHelp != nullptr)
		bar->Append(m_menuHelp, ibGetStockLabel(wxID_HELP, wxSTOCK_NOFLAGS));
	SetMenuBar(bar);
	delete previous;
	UpdateHotKeys();

	// The active view's own menu, merged into the new bar.
	if (ibFrontendView* const view = m_docManager->GetCurrentView())
		ActivateView(view, true);
}

ibFrontendMainFrame::ibMenuItem ibFrontendMainFrame::MenuItemOf(const ibProtocolNode& item)
{
	ibMenuItem what;
	what.schema = item.Has(ibProtocol::ibFrame::ibMenu::Schema);
	what.number = static_cast<int>(what.schema ? item.GetInt(ibProtocol::ibFrame::ibMenu::Schema) : item.GetInt(ibProtocol::ibFrame::ibMenu::Command));
	what.command = what.schema ? static_cast<int>(item.GetInt(ibProtocol::ibFrame::ibMenu::Command)) : 0;
	what.shortcut = item.GetString(ibProtocol::ibFrame::ibMenu::Shortcut);
	return what;
}

void ibFrontendMainFrame::DrawTemplates(const ibProtocolNode& templates)
{
	// THE SERVER'S TEMPLATES, AND NO OTHERS — each opens its file on the server, or has the server make a new one; its
	// picture by its id, the pictures of all asked for at once.
	for (ibFrontendDocTemplate* const temp : m_docManager->GetTemplatesVector())
		delete temp;
	const std::vector<ibProtocolNode> items = templates.Children();
	ibProtocolPictureReceive(templates);
	for (const ibProtocolNode& item : items) {
		const wxString title = item.GetString(ibProtocol::ibFile::Title);
		const long flags = ibTEMPLATE_VISIBLE | (item.GetBool(ibProtocol::ibFile::OnlyOpen) ? ibTEMPLATE_ONLY_OPEN : 0);
		ibFrontendDocTemplate* const temp = new ibFrontendDocTemplate(m_docManager, title, item.GetString(ibProtocol::ibFile::Mask),
			wxEmptyString, item.GetString(ibProtocol::ibFile::Extension), title, title, CLASSINFO(ibFrontendFileDocument), nullptr, flags);
		const wxBitmap picture = ibProtocolPicture(item, ibProtocol::ibFile::Picture);
		if (picture.IsOk()) {
			wxIcon icon;
			icon.CopyFromBitmap(picture);
			temp->SetClassIcon(icon);
		}
	}
}

void ibFrontendMainFrame::DrawTabs(const ibProtocolNode& tabs)
{
	ibAuiMDIClientWindow* const client = GetClientWindow();
	if (client == nullptr)
		return;

	// The drawing changes pages, and wx says so as if the person had: those are not theirs to answer.
	m_drawing = true;

	// EACH TAB A DOCUMENT THE SERVER RAISED — made here, with no template, by the tab's Kind (ibTabDocument::Make): a form,
	// or a view of its own; its view in a tab of the window (CreateChildFrame).
	std::set<long long> drawn;
	for (const ibProtocolNode& tab : tabs.Children()) {
		const long long id = tab.GetId();
		drawn.insert(id);
		const wxString title = tab.GetString(ibProtocol::ibFrame::ibTab::Title);

		ibTabDocument* const document = FindDocument(id);
		if (document != nullptr) {
			if (document->GetTitle() != title) {
				document->SetTitle(title);
				document->OnChangeFilename(true);
			}
			continue;
		}
		// …and a tab closing is not opened again — its form went with the window it was shown in (ibDialogDocChildFrame).
		if (m_tabsClosing.contains(id))
			continue;
		ibTabDocument* const opened = ibTabDocument::Make(static_cast<ibProtocol::ibView::ibKind>(tab.GetInt(ibProtocol::ibFrame::ibTab::Kind)), id);
		m_documents[id] = opened;
		opened->SetTitle(title);
		const wxBitmap icon = ibProtocolPicture(tab, ibProtocol::ibFrame::ibTab::Icon);
		if (icon.IsOk()) {
			wxIcon picture;
			picture.CopyFromBitmap(icon);
			opened->SetIcon(picture);
		}
		// Under the form that owns it, when the server says it is owned — it goes with that one; the doc manager's
		// otherwise.
		if (ibTabDocument* const owner = FindDocument(tab.GetInt(ibProtocol::ibFrame::ibTab::Parent)))
			opened->SetDocParent(owner);
		else
			m_docManager->AddDocument(opened);

		// Not made — its view was not. Made with the State the frame drew it in, when it is the tab the frame shows.
		const ibProtocolNode& frame = m_communicator->GetFrame();
		if (id == frame.GetInt(ibProtocol::ibFrame::ActiveTab))
			opened->SetOpeningState(frame.FindChild(ibProtocol::ibFrame::View).FindChild(ibProtocol::ibView::State));
		const bool made = opened->OnCreate(wxEmptyString, ibDOC_NEW);
		opened->SetOpeningState(ibProtocolNode());
		if (!made) {
			m_documents.erase(id);
			opened->DeleteAllViews();
			continue;
		}
		// The command processor after the views, as the template's documents get theirs (InitDocument): a view's own
		// undo (the code editor's) needs the view built.
		opened->SetCommandProcessor(opened->OnCreateCommandProcessor());

		// The start page — first, and never closed: a locked tab, which wx keeps ahead of the others.
		if (tab.GetBool(ibProtocol::ibFrame::ibTab::Locked)) {
			const int page = client->GetPageIndex(opened->GetDocumentWindow());
			if (page != wxNOT_FOUND)
				client->SetPageKind(static_cast<size_t>(page), ibAuiTabKind::Locked);
		}
	}

	// The tabs the frame no longer has — closed by the server: their documents go here (ibTabDocument::Close), each
	// once. Looked for afresh before each: a form closed takes the forms it owns with it.
	std::vector<long long> gone;
	for (const auto& kept : m_documents) {
		if (!drawn.contains(kept.first))
			gone.push_back(kept.first);
	}
	for (const long long id : gone) {
		if (ibTabDocument* const document = FindDocument(id)) {
			document->Close();
			document->DeleteAllViews();
		}
	}

	m_drawing = false;
}

void ibFrontendMainFrame::DrawView(long long active, const ibProtocolNode& view, const ibProtocolNode& patch)
{
	ibAuiMDIClientWindow* const client = GetClientWindow();
	ibTabDocument* const chosen = FindDocument(active);
	ibFrontendView* const shown = chosen != nullptr ? chosen->GetFirstView() : nullptr;
	if (client == nullptr || shown == nullptr)
		return;

	// The drawing changes pages, and wx says so as if the person had: those are not theirs to answer.
	m_drawing = true;

	// The page the notebook shows already is left as it is (ibAuiNotebook::DoModifySelection) — a tab just opened was
	// selected as it was added, and a choice form opened by a cell's "..." leaves the cell's editor its focus, as the
	// desktop's did.
	if (ibAuiMDIChildFrame* const child = dynamic_cast<ibAuiMDIChildFrame*>(shown->GetFrame()))
		child->Activate();

	chosen->ShowInTab();

	// …and its view the doc manager's current one when the active tab is another — the patch names ActiveTab: a tab
	// closed picks the page after it with the notebook's events off (ibAuiDocChildFrame::Destroy), so that page's view is
	// never told it became active. Not on any other answer, nor on a frame drawn whole: the person may be in a view that is
	// no tab (the application's tree), and the answer to their edit must leave them there.
	if (patch.Has(ibProtocol::ibFrame::ActiveTab) && m_docManager->GetCurrentView() != shown)
		shown->Activate(true);

	// The active tab's view — the one the frame carries, drawn by what the patch changed in it: none in a frame sent
	// whole; a patch that leaves it as it was changes nothing (a node with no entries) — and a view not built yet is built
	// all the same: a tab just opened is patched from the view the client kept, another tab's, and two alike leave no View
	// in the patch. The other tabs keep what was drawn in them last — and the view they were drawn with.
	chosen->SetDrawnView(view);
	chosen->DrawView(view,!patch.IsNode() || patch.Has(ibProtocol::ibFrame::View) ? patch.FindChild(ibProtocol::ibFrame::View) : ibProtocolNode());

	m_drawing = false;
}

void ibFrontendMainFrame::Settle(const ibProtocolNode& answer)
{
	// The client's part of a call, beside its exchange (the communicator's line): the window drawn from the answer.
	const wxLongLong began = wxGetUTCTimeMillis();
	// The pictures it names asked for at once, before a part of the window asks for its own: the studio's start was two
	// picture exchanges, the templates' and the tree's.
	ibProtocolPictureReceive(answer);
	Draw(answer);
	ibJournalInfo(wxT("call"), wxT("  drawn in %lld ms"), (wxGetUTCTimeMillis() - began).GetValue());
	Ask();
}

void ibFrontendMainFrame::Ask()
{
	// THE SERVER'S CODE WAITS WHERE IT ASKED. Each question is put to the person and answered back; the work goes on
	// from there and may ask again — until nothing is pending, or the client is going (m_exitGranted): nobody is asked.
	for (;;) {
		const ibProtocolNode request = GetRequest();
		if (!request.IsNode() || m_exitGranted)
			return;

		// THE WINDOW UP ALREADY — a call made while it is up (a choice form's, over it) settles to its question: the window
		// answers it itself; what was chosen for its cell is handed over. Another question is another window (the choice
		// form's own settings), put up over it.
		const wxString id = request.GetString(ibProtocol::ibRequest::Id);
		if (!m_asking.empty() && m_asking.back() == id) {
			TakeChosen(request);
			return;
		}

		ibProtocolNode response;
		m_asking.push_back(id);
		ShowRequest(request, response);
		m_asking.pop_back();
		// …and a choice asked from inside it ends with it.
		if (m_choosing.depth > m_asking.size())
			m_choosing = ibChoosing();

		// …the answer to the question pending NOW: a window that answered along the way (Respond) was asked again.
		if (!Respond(response))
			return;
	}
}

void ibFrontendMainFrame::TakeChosen(const ibProtocolNode& asked)
{
	const ibProtocolNode chosen = asked.FindChild(ibProtocol::ibRequest::ibListSettings::Chosen);
	if (m_choosing.owner == nullptr || !chosen.IsNode() || chosen.GetInt(ibProtocol::ibRequest::ibListSettings::Choice) != m_choosing.choice)
		return;
	ibControlFrame* const owner = m_choosing.owner;
	m_choosing = ibChoosing();
	ibDataNode node;
	ibReadProtocolNode(chosen.FindChild(ibProtocol::ibRequest::ibListSettings::Value), node);
	ibValue value = ibValue::FromNode(node);
	owner->ChoiceProcessing(value);
}

bool ibFrontendMainFrame::ChooseValue(ibControlFrame* owner, const ibTypeDescription& type, const ibValue& current)
{
	// ⭐ NO WINDOW ASKS — the cell is on the active tab (a studio's composer panel; 2026-10-29: a parameter's "..." and a
	// condition's opened nothing), or in a window over the application's tree, which is no tab: the same act goes to the
	// frame (event Select), which chooses through the tab's application, or the session's.
	const bool asking = !m_asking.empty() && IsSettingsRequest(GetRequest());
	const long long tab = asking ? 0 : GetActiveTab();
	if (owner == nullptr)
		return false;

	m_choosing = ibChoosing{ owner, ++m_choice, m_asking.size() };

	// The type the cell stands on, written as a field's — the server puts it to the user when it admits several (or a
	// family) and the cell holds none (ibTypeControlFactory::ChooseValue there), its application naming the classes;
	// and the value in the cell — the server's own node, given back — which says its type when it holds one.
	ibProtocolNode act;
	act.SetValue(ibProtocol::ibRequest::ibListSettings::Act, static_cast<long long>(ibProtocol::ibRequest::ibListSettings::ibAct::Choose))
		.SetValue(ibProtocol::ibRequest::ibListSettings::Choice, m_choice);
	ibDataValue written;
	ibTypeDescriptionMemory::WriteNode(written, type);
	if (const std::optional<ibDataNode> node = written.AsChild())
		ibWriteProtocolNode(*node, act.Child(ibProtocol::ibRequest::ibListSettings::Type));
	if (current.GetType() != ibValueTypes::TYPE_EMPTY) {
		ibDataNode node;
		current.Serialize(node);
		ibWriteProtocolNode(node, act.Child(ibProtocol::ibRequest::ibListSettings::Value));
	}

	// …to the frame: the value comes back in it (Chosen), taken as the frame is settled.
	if (!asking) {
		ibProtocolNode params, answer;
		params.SetValue(ibProtocol::ibEvent::Tab, tab)
			.SetValue(ibProtocol::ibEvent::Event, static_cast<int>(ibProtocol::ibEvent::ibKind::Select))
			.SetValue(ibProtocol::ibEvent::Args, act);
		return Call(ibProtocol::ibMethod::Event, params, answer);
	}

	if (!Respond(act))
		return false;

	// Its quick choice asked on the way — put up and answered — or its choice form opened: either way the window's
	// question comes back, with the value when it was chosen at once.
	for (;;) {
		const ibProtocolNode asked = GetRequest();
		if (!asked.IsNode() || m_exitGranted)
			return true;
		if (IsSettingsRequest(asked)) {
			TakeChosen(asked);
			return true;
		}
		ibProtocolNode response;
		ShowRequest(asked, response);
		if (!Respond(response))
			return true;
	}
}

ibProtocolNode ibFrontendMainFrame::GetRequest() const
{
	return m_communicator->GetFrame().FindChild(ibProtocol::ibFrame::Request);
}

bool ibFrontendMainFrame::Respond(const ibProtocolNode& response)
{
	const ibProtocolNode request = GetRequest();
	if (!request.IsNode())
		return false;

	const wxString id = request.GetString(ibProtocol::ibRequest::Id);
	ibProtocolNode params, next;
	params.SetValue(ibProtocol::ibRequest::Id, id).SetValue(ibProtocol::ibRequest::Response, response);
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	if (!m_communicator->Call(ibProtocol::ibMethod::Respond, params, next, refusal, error)) {
		Refused(refusal, error);
		return false;
	}
	Draw(next);

	// …a window up answering along the way is asked again: the question pending now is its own.
	if (!m_asking.empty() && m_asking.back() == id)
		m_asking.back() = GetRequest().GetString(ibProtocol::ibRequest::Id);
	return true;
}

void ibFrontendMainFrame::ShowRequest(const ibProtocolNode& request, ibProtocolNode& response)
{
	// Over the window of the form it is asked from — the desktop's: a table's settings over the table's own window — the
	// active tab's: the main window for a tab, the dialog for a form opened over a modal one (CreateChildFrame).
	wxWindow* parent = IsShown() ? static_cast<wxWindow*>(this) : nullptr;
	if (ibTabDocument* const document = FindDocument(GetActiveTab())) {
		if (wxWindow* const window = document->GetDocumentWindow())
			parent = wxGetTopLevelParent(window);
	}

	switch (static_cast<ibProtocol::ibRequest::ibKind>(request.GetInt(ibProtocol::ibRequest::Kind))) {
	case ibProtocol::ibRequest::ibKind::Message: {
		// wx's own flags and codes travel — this client is wx. A message with no caption takes the client's — the window's
		// title, as its own messages have it: the server's asks to save a document leave it to the client.
		const ibString caption = request.GetString(ibProtocol::ibRequest::ibMessage::Caption);
		const int button = ibMessageBox(request.GetString(ibProtocol::ibRequest::ibMessage::Text), !caption.IsEmpty() ? caption : ibString(GetTitle()),
			static_cast<int>(request.GetInt(ibProtocol::ibRequest::ibMessage::Style, wxOK)), parent);
		response.SetValue(ibProtocol::ibRequest::ibMessage::Button, button);
		break;
	}
	case ibProtocol::ibRequest::ibKind::Error: {
		// THE DESKTOP'S ERROR WINDOW over a script's failure — the act chosen is the answer (ibProtocol::ibRequest::ibError::ibAct); closed —
		// answered with no Act, which the server takes for Close window.
		ibDialogError dialog(this);
		dialog.SetErrorMessage(request.GetString(ibProtocol::ibRequest::ibError::Text));
		const int act = dialog.ShowModal();
		if (act == static_cast<int>(ibProtocol::ibRequest::ibError::ibAct::CloseWindow) || act == static_cast<int>(ibProtocol::ibRequest::ibError::ibAct::GotoStudio)
			|| act == static_cast<int>(ibProtocol::ibRequest::ibError::ibAct::CloseProgram))
			response.SetValue(ibProtocol::ibRequest::ibError::Act, act);
		break;
	}
	case ibProtocol::ibRequest::ibKind::Print: {
		// THE DESKTOP'S PrintSpreadsheetDocument over a script's sheet, read into a document of its own as a spreadsheet's
		// fetch is (ibValueGridBox): on the paper, at the margins and the scale the document says.
		auto document = std::make_shared<ibSpreadsheetObject>();
		auto sheet = std::make_shared<ibDataNode>();
		ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibPrint::Sheet), *sheet);
		ibSpreadsheetDescriptionMemory::ReadNode(ibDataValue::Child(sheet), document->GetSpreadsheetDesc());
		auto paper = std::make_shared<ibDataNode>();
		ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibPrint::PrintParameters), *paper);
		ibPrintParameters printParams;
		ibPrintParametersMemory::ReadNode(ibDataValue::Child(paper), printParams);
		document->SetPrintParameters(printParams);

		wxPrintDialogData printDialogData(m_docManager->GetPageSetupDialogData().GetPrintData());
		const ibString printerName = request.GetString(ibProtocol::ibRequest::ibPrint::PrinterName);
		if (!printerName.IsEmpty())
			printDialogData.GetPrintData().SetPrinterName(printerName.ToWxString());

		// ⭐ PRINT PRINTS, as File → Print does (Max, 2026-12-16): Print() — the system's printer dialog first, the
		// printer, the copies, the pages; Print(False) — straight to the printer. On the paper the document says, either
		// way; the pages to look at are a sheet's Show and its print window's.
		wxScopedPtr<ibGridEditorPrintout> printout(new ibGridEditorPrintout(document));
		printout->ApplyPrintParameters(printDialogData.GetPrintData());
		wxPrinter printer(&printDialogData);
		response.SetValue(ibProtocol::ibRequest::ibPrint::Done, printer.Print(parent, printout.get(),
			request.GetBool(ibProtocol::ibRequest::ibPrint::ShowPrintDlg)));
		break;
	}
	case ibProtocol::ibRequest::ibKind::Schedule: {
		// THE DESKTOP'S ibDialogJobSchedule — it edits a buffer, the schedule as it came; OK answers the one edited,
		// cancelled — none.
		ibDataNode stored;
		ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibSchedule::Schedule), stored);
		ibJobScheduleDescription schedule;
		ibJobScheduleDescriptionMemory::ReadNode(ibDataValue::Child(std::make_shared<ibDataNode>(stored)), schedule);

		ibDialogJobSchedule dialog(parent, schedule);
		if (dialog.ShowModal() != wxID_OK)
			break;
		ibDataValue edited;
		if (ibJobScheduleDescriptionMemory::WriteNode(edited, dialog.GetSchedule()) && edited.Kind() == ibDataKind::Child)
			ibWriteProtocolNode(*edited.AsChild(), response.Child(ibProtocol::ibRequest::ibSchedule::Schedule));
		break;
	}
	case ibProtocol::ibRequest::ibKind::Choice: {
		const std::vector<ibProtocolNode> items = request.Children();
		wxArrayString captions;
		int selected = 0;
		wxArrayInt ticked;
		for (std::size_t i = 0; i < items.size(); ++i) {
			captions.Add(items[i].GetString(ibProtocol::ibRequest::ibChoice::Caption));
			if (items[i].GetBool(ibProtocol::ibRequest::ibChoice::Selected)) {
				selected = static_cast<int>(i);
				ticked.Add(static_cast<int>(i));
			}
		}
		// QUICK — the desktop's ibTypeControlFactory::QuickChoice, no window: the items dropped under the field pressed, each
		// standing for its order; the one picked answered by its Id, a list dismissed with none.
		if (request.GetBool(ibProtocol::ibRequest::ibChoice::Quick)) {
			ibChooseValueRequest offered;
			for (std::size_t i = 0; i < items.size(); ++i)
				offered.m_values.emplace_back(static_cast<int>(i));
			offered.m_captions = captions;
			offered.m_selected = ticked.IsEmpty() ? wxNOT_FOUND : selected;
			ibChoiceHolder holder{ ibValue() };
			if (ibTypeControlFactory::ChooseValue(&holder, offered, FocusedEditor(this)))
				holder.Wait();
			const int picked = holder.HasChosen() ? holder.GetChosen().GetInteger() : -1;
			if (picked >= 0 && picked < static_cast<int>(items.size()))
				response.SetValue(ibProtocol::ibRequest::ibChoice::Id, items[picked].GetInt(ibProtocol::ibRequest::ibChoice::Id));
			break;
		}
		// SEVERAL — the desktop's ibMultiChoiceDialog, those Selected ticked; cancelled — answered with no Ids.
		if (request.GetBool(ibProtocol::ibRequest::ibChoice::Multiple)) {
			ibMultiChoiceDialog dialog(parent, request.GetString(ibProtocol::ibRequest::ibChoice::Caption), request.GetString(ibProtocol::ibRequest::ibChoice::Caption),
				captions);
			dialog.SetSelections(ticked);
			if (dialog.ShowModal() == wxID_OK) {
				for (const int index : dialog.GetSelections()) {
					if (index >= 0 && index < static_cast<int>(items.size()))
						response.AddItem(ibProtocol::ibRequest::ibChoice::Ids, items[index].GetInt(ibProtocol::ibRequest::ibChoice::Id));
				}
			}
			break;
		}
		// ONE — the desktop's type list (ibDialogSelectDataType), each item with the picture the server named for it.
		std::vector<wxBitmap> pictures;
		for (const ibProtocolNode& item : items)
			pictures.push_back(ibProtocolPicture(item, ibProtocol::ibRequest::ibChoice::Picture));
		ibDialogSelectDataType dialog(parent, request.GetString(ibProtocol::ibRequest::ibChoice::Caption), captions, pictures);
		// Cancelled — answered with no Id: the server takes that for no choice.
		int chosen = wxNOT_FOUND;
		if (dialog.ShowModal(chosen) && chosen >= 0 && chosen < static_cast<int>(items.size()))
			response.SetValue(ibProtocol::ibRequest::ibChoice::Id, items[chosen].GetInt(ibProtocol::ibRequest::ibChoice::Id));
		break;
	}
	case ibProtocol::ibRequest::ibKind::Edit:
		// Answered with nothing: a field changed sends its Change as it does when typed into.
		EditFocused(EditCommandOf(request.GetInt(ibProtocol::ibRequest::ibEdit::Command)));
		break;
	case ibProtocol::ibRequest::ibKind::File: {
		// What may be chosen, as the desktop's doc manager filtered its File → Open: "Title (Mask)|Mask" each.
		wxString wildcard;
		for (const ibProtocolNode& item : request.Children()) {
			const wxString mask = item.GetString(ibProtocol::ibRequest::ibFile::Mask);
			if (!wildcard.IsEmpty())
				wildcard += wxT("|");
			wildcard += item.GetString(ibProtocol::ibRequest::ibFile::Title) + wxT(" (") + mask + wxT(")|") + mask;
		}
		// A file of the server's named — taken down where the person chooses (the desktop's save dialog); none — one of
		// the person's chosen and uploaded (its open dialog).
		const wxString taken = request.GetString(ibProtocol::ibRequest::ibFile::File);
		// …to the place the person chose before it was made, no dialog: one this client handed out, once — any other
		// takes nothing down (a server does not name where a file of the person's goes).
		const wxString place = request.GetString(ibProtocol::ibRequest::ibFile::Place);
		if (!taken.IsEmpty() && !place.IsEmpty()) {
			const auto chosen = ChosenPlaces().find(place);
			if (chosen != ChosenPlaces().end()) {
				const wxString path = chosen->second;
				ChosenPlaces().erase(chosen);
				if (DownloadFile(taken, path))
					response.SetValue(ibProtocol::ibRequest::ibFile::Done, true);
			}
			break;
		}
		// …offered under the name the request gives it: with the file, or alone — the place asked before it is made.
		const wxString offered = request.GetString(ibProtocol::ibRequest::ibFile::Name);
		const bool saving = !taken.IsEmpty() || !offered.IsEmpty();
		wxFileDialog dialog(parent, request.GetString(ibProtocol::ibRequest::ibFile::Caption), wxEmptyString, offered,
			!wildcard.IsEmpty() ? wildcard : wxString(wxFileSelectorDefaultWildcardStr),
			saving ? (wxFD_SAVE | wxFD_OVERWRITE_PROMPT) : (wxFD_OPEN | wxFD_FILE_MUST_EXIST));
		if (!taken.IsEmpty()) {
			// Cancelled, or not taken down — answered with no Done.
			if (dialog.ShowModal() == wxID_OK && DownloadFile(taken, dialog.GetPath()))
				response.SetValue(ibProtocol::ibRequest::ibFile::Done, true);
			break;
		}
		if (saving) {
			// Cancelled — answered with no Place.
			if (dialog.ShowModal() == wxID_OK) {
				static unsigned s_lastPlace = 0;
				const wxString id = wxString::Format(wxT("%u"), ++s_lastPlace);
				ChosenPlaces()[id] = dialog.GetPath();
				response.SetValue(ibProtocol::ibRequest::ibFile::Place, id);
			}
			break;
		}
		// Cancelled, or not uploaded — answered with no File: the server takes that for nothing chosen.
		wxString file;
		if (dialog.ShowModal() == wxID_OK && UploadFile(dialog.GetPath(), file))
			response.SetValue(ibProtocol::ibRequest::ibFile::File, file);
		break;
	}
	case ibProtocol::ibRequest::ibKind::ViewMode: {
		// The server's mode numbers are the data view's own (ibProtocol::ibForm::ibTable::ibViewMode); cancelled — answered with no Mode.
		wxTableViewModeDialog dialog(parent, wxID_ANY, static_cast<ibDataViewViewMode>(request.GetInt(ibProtocol::ibRequest::ibViewMode::Mode)),
			ibProtocolPicture(request, ibProtocol::ibRequest::ibViewMode::Picture));
		if (dialog.ShowModal() == wxID_OK)
			response.SetValue(ibProtocol::ibRequest::ibViewMode::Mode, static_cast<long long>(dialog.GetViewMode()));
		break;
	}
	case ibProtocol::ibRequest::ibKind::Menu: {
		// THE DESKTOP'S POPUP MENU, where the mouse is — the theme's (ibMenu). Dismissed — answered with no Id.
		ibMenu menu;
		std::vector<long long> ids;
		AppendMenuItems(menu, request.Children(), ids);
		const int picked = GetPopupMenuSelectionFromUser(menu) - (wxID_HIGHEST + 1);
		if (picked >= 0 && picked < static_cast<int>(ids.size()))
			response.SetValue(ibProtocol::ibRequest::ibMenu::Id, ids[picked]);
		break;
	}
	case ibProtocol::ibRequest::ibKind::SimpleChoice: {
		// THE DESKTOP'S ibTypeControlFactory::SimpleChoice — a number on its calculator, a date on its calendar, dropped
		// under the field pressed; the value chosen is the answer, a window closed with none — none.
		ibDataNode stored;
		ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibSimpleChoice::Value), stored);
		ibChoiceHolder holder(ibValue::FromNode(stored));
		if (ibTypeControlFactory::ChooseValue(&holder, {}, FocusedEditor(this)))
			holder.Wait();
		if (holder.HasChosen()) {
			ibDataNode chosen;
			holder.GetChosen().Serialize(chosen);
			ibWriteProtocolNode(chosen, response.Child(ibProtocol::ibRequest::ibSimpleChoice::Value));
		}
		break;
	}
	case ibProtocol::ibRequest::ibKind::TypeSelector: {
		// THE DESKTOP'S TYPE PICKER over a field holding a type description — the types it may take come named in the
		// question (Classes), the description edited is the answer; cancelled — none.
		const ibProtocolNode classes = request.FindChild(ibProtocol::ibRequest::ibTypeSelector::Classes);
		ibValue::ReadClasses(classes);
		std::vector<ibClassId> offered;
		for (const ibProtocolNode& entry : classes.Children()) {
			unsigned long long clsid = 0;
			if (entry.GetString(ibProtocol::ibSchema::ibProperties::Type).ToULongLong(&clsid) && clsid != 0)
				offered.push_back(static_cast<ibClassId>(clsid));
		}
		auto held = std::make_shared<ibDataNode>();
		ibReadProtocolNode(request.FindChild(ibProtocol::ibRequest::ibTypeSelector::Value), *held);
		ibTypeDescription type;
		ibTypeDescriptionMemory::ReadNode(ibDataValue::Child(held), type);
		if (ibShowTypeSelector(parent, ibSelectorDataType::ibSelectorDataType_reference, offered, type, nullptr)) {
			ibDataValue written;
			ibTypeDescriptionMemory::WriteNode(written, type);
			if (const std::optional<ibDataNode> node = written.AsChild())
				ibWriteProtocolNode(*node, response.Child(ibProtocol::ibRequest::ibTypeSelector::Value));
		}
		break;
	}
	case ibProtocol::ibRequest::ibKind::FieldChoice: {
		// THE SETTINGS WINDOW'S FIELD PICKER, ALONE, over a cell holding a field — the fields come in the question as a
		// settings window's (a reference opened asks the server on the way, Act Expand), the field chosen is the answer;
		// closed — none.
		ibValueReferenceDataObject::ReadReferences(request.FindChild(ibProtocol::ibRequest::ibFieldChoice::References));
		ibSettingsFieldTree fields;
		fields.SetPlainFields(ibReadSettingsFields(request.FindChild(ibProtocol::ibRequest::ibFieldChoice::Fields)), nullptr);
		const ibValuePtr<ibValueCompositionField> chosen(
			fields.ChooseField(parent, request.GetString(ibProtocol::ibRequest::ibFieldChoice::Path)));
		if (chosen) {
			ibDataNode node;
			chosen.Serialize(node);
			ibWriteProtocolNode(node, response.Child(ibProtocol::ibRequest::ibFieldChoice::Value));
		}
		break;
	}
	case ibProtocol::ibRequest::ibKind::ListSettings:
		// THE DESKTOP'S ibDialogListSettings::ShowUserSettings over a table's model — the model is the server's: the
		// setting and its fields come in the question, the edited setting is the answer; cancelled — answered with none.
		ibDialogListSettings::ShowUserSettings(parent, request, response);
		break;
	case ibProtocol::ibRequest::ibKind::ComposerSettings:
		// THE DESKTOP'S ibDialogComposerSettings::ShowUserSettings over a report's model — the same road: the setting, the
		// composition and its fields come in the question, the edited setting is the answer; cancelled — none.
		ibDialogComposerSettings::ShowUserSettings(parent, request, response);
		break;
	case ibProtocol::ibRequest::ibKind::Search:
		// A table's advanced search — where, what and how; Find answers them, closed — nothing.
		ibDialogSearch::Show(parent, request, response);
		break;
	case ibProtocol::ibRequest::ibKind::FormEditor: {
		// THE DESKTOP'S ibValueForm::ChangeForm — its editor over the form of the active tab; what a person may arrange of
		// each control comes in the question (Controls). Its acts are answered on the way (UpdateForm, the setting's
		// doors); closed — answered with no Act.
		// ⚠ Asked only of a form (ibValueForm::ChangeForm) — a form's tab, or a cell of the start page: the form the person
		// is in, its view's host (the command bar took the focus as it was pressed).
		const ibTabDocument* const document = FindDocument(GetActiveTab());
		const ibVisualHostView* const view = document != nullptr ? dynamic_cast<const ibVisualHostView*>(document->GetFirstView()) : nullptr;
		ibValueForm* const form = view != nullptr && view->GetVisualHost() != nullptr ? view->GetVisualHost()->GetValueForm() : nullptr;
		if (form == nullptr)
			break;
		ibDialogFormEditor dlg(form);
		dlg.ShowModal();
		break;
	}
	case ibProtocol::ibRequest::ibKind::SavedSettings: {
		// THE SHELF'S WINDOW IS OPEN THROUGH EVERY ACT BUT THE LAST — each one answered on the way (Respond, inside the
		// shelf's calls: settingsComposer.h), the shelf asked again in its place. Closed — answered with no Act.
		ibDataComposer composer;
		ibDialogSavedSettings::Show(parent, composer,
			request.GetInt(ibProtocol::ibRequest::ibSavedSettings::Mode) == static_cast<int>(ibProtocol::ibRequest::ibSavedSettings::ibMode::Save)
				? ibDialogSavedSettings::Mode::Save : ibDialogSavedSettings::Mode::Restore,
			ibSettingsCategory::Custom, ibGuid(request.GetString(ibProtocol::ibRequest::ibSavedSettings::Key)), nullptr);
		break;
	}
	default:
		// A kind this client does not know — answered with nothing, which the server takes for cancelled.
		break;
	}
}

bool ibFrontendMainFrame::UploadFile(const wxString& path, wxString& file)
{
	wxFile source(path);
	if (!source.IsOpened())
		return false;   // said to the person by wx's own log

	// In parts, as the server keeps them: the first names the file and is answered its id, each next one names the id.
	// An empty file is its first call with nothing in it.
	file.clear();
	for (bool first = true;; first = false) {
		ibMemoryBuffer part;
		const ssize_t read = source.Read(part.GetWriteBuf(kUploadPartSize), kUploadPartSize);
		if (read == wxInvalidOffset)
			return false;
		part.UngetWriteBuf(static_cast<std::size_t>(read));
		if (read == 0 && !first)
			return true;

		ibProtocolNode params, answer;
		if (first)
			params.SetValue(ibProtocol::ibFile::Name, wxFileName(path).GetFullName());
		else
			params.SetValue(ibProtocol::ibFile::File, file);
		params.SetValue(ibProtocol::ibFile::Data, part);

		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		if (!m_communicator->Call(ibProtocol::ibMethod::Upload, params, answer, refusal, error)) {
			Refused(refusal, error);
			return false;
		}
		file = answer.GetString(ibProtocol::ibFile::File);
		if (static_cast<std::size_t>(read) < kUploadPartSize)
			return true;
	}
}

bool ibFrontendMainFrame::DownloadFile(const wxString& file, const wxString& path)
{
	wxFile target;
	if (!target.Create(path, true))
		return false;   // said to the person by wx's own log

	// In parts, as the server keeps them — the first answer says how many; an empty file is its part 0, empty.
	for (long long part = 0, parts = 1; part < parts; ++part) {
		ibProtocolNode params, answer;
		params.SetValue(ibProtocol::ibFile::File, file).SetValue(ibProtocol::ibFile::Part, part);

		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		if (!m_communicator->Call(ibProtocol::ibMethod::Download, params, answer, refusal, error)) {
			Refused(refusal, error);
			return false;
		}
		parts = answer.GetInt(ibProtocol::ibFile::Parts);
		const ibMemoryBuffer data = answer.GetBinary(ibProtocol::ibFile::Data);
		if (data.GetDataLen() != 0 && target.Write(data.GetData(), data.GetDataLen()) != data.GetDataLen())
			return false;
	}
	return target.Close();
}

void ibFrontendMainFrame::Refused(ibProtocol::ibRefusal refusal, const wxString& error)
{
	const wxString said = !error.IsEmpty() ? error : wxString(_("The server refused it."));

	// THE SESSION IS GONE — the server's, or the connection to it: the window has nothing left to show. It is hidden FIRST
	// and says why after, ONCE. Said before, the message box ran a message loop in which every call due (a window's own
	// refresh, a timer's) met the same refusal and put up a box of its own, one after another; the client going, a refusal
	// it meets is said by nobody. Closed before the box, the window was deleted in the box's loop, and the call that met
	// the refusal went on in freed memory (#715): it goes once that call has settled (OnIdle).
	if (refusal == ibProtocol::ibRefusal::NoSession) {
		if (m_closingWindow || m_exitGranted)
			return;
		m_exitGranted = true;
		Hide();
		ibMessageBox(said, GetTitle(), wxOK | wxICON_ERROR);
		return;
	}

	ibMessageBox(said, GetTitle(), wxOK | wxICON_WARNING, IsShown() ? this : nullptr);
}

void ibFrontendMainFrame::CallPosted()
{
	// The session gone — the window is closing: there is nobody to call.
	if (!m_communicator->IsLoggedIn()) {
		m_posted.clear();
		return;
	}
	// Every call under way stands at a question — the person works in what its window lets them reach (Post).
	if (m_calling != m_asking.size() || m_posted.empty())
		return;

	const ibPostedCall posted = std::move(m_posted.front());
	m_posted.pop_front();

#ifdef __WXMSW__
	// ⭐ WHAT THE PERSON DID IS ON THE SCREEN BEFORE THE SERVER IS ASKED — the window waits for the answer on this thread, and
	// a paint comes after every other message, this call among them: a page turned, a row chosen stood unpainted, whatever
	// had been laid out on the way to it showing, for as long as the server worked (2026-12-26, Max: "for a moment a
	// scrollbar appears, and it takes time all the same").
	ibMSWPaintPending(this);
#endif
	ibProtocolNode answer;
	Call(posted.method, posted.params, answer);

	// A tab's close answered — closed, or kept by the person: it may be closed again.
	if (posted.method == ibProtocol::ibMethod::Close)
		m_tabsClosing.erase(posted.params.GetInt(ibProtocol::ibFrame::Tab));

	// What was held while it waited, held now — after it, as it was done. A server that takes none held is called with
	// each, before what was posted later.
	auto next = m_posted.begin();
	for (const ibProtocolNode& event : posted.held) {
		if (m_communicator->Hold(event))
			continue;
		next = m_posted.insert(next, ibPostedCall{ ibProtocol::ibMethod::Event, event }) + 1;
		CallAfter(&ibFrontendMainFrame::CallPosted);
	}
}

ibTabDocument* ibFrontendMainFrame::DocumentAt(int page) const
{
	ibAuiMDIClientWindow* const client = GetClientWindow();
	if (client == nullptr || page == wxNOT_FOUND)
		return nullptr;

	// The form whose window is that page — of the frame's own, an owned one among them; of a form and its pages, the one
	// the window shows.
	for (const auto& kept : m_documents) {
		if (kept.second->IsShownInTab() && client->GetPageIndex(kept.second->GetDocumentWindow()) == page)
			return kept.second;
	}
	return nullptr;
}

void ibFrontendMainFrame::RemoveDocument(const ibTabDocument* document)
{
	m_documents.erase(document->GetTabId());
}

ibProtocolNode ibFrontendMainFrame::FindTab(long long tabId) const
{
	for (const ibProtocolNode& tab : m_communicator->GetFrame().FindChild(ibProtocol::ibFrame::Tabs).Children()) {
		if (tab.GetId() == tabId)
			return tab;
	}
	return ibProtocolNode();
}

long long ibFrontendMainFrame::GetActiveTab() const
{
	return m_communicator->GetFrame().GetInt(ibProtocol::ibFrame::ActiveTab);
}

long long ibFrontendMainFrame::GetFrameNumber() const
{
	return m_communicator->GetFrameNumber();
}

ibTabDocument* ibFrontendMainFrame::FindDocument(long long tabId) const
{
	// The frame's own — a tab's, or a dialog's over a modal (CreateChildFrame).
	const auto found = m_documents.find(tabId);
	return found != m_documents.end() ? found->second : nullptr;
}

wxMenu* ibFrontendMainFrame::GetDefaultMenu(int idMenu) const
{
	if (idMenu == wxID_FILE)
		return m_menuFile;
	if (idMenu == wxID_EDIT)
		return m_menuEdit;
	return nullptr;
}

wxWindow* ibFrontendMainFrame::CreateChildFrame(ibFrontendView* view, const wxPoint& pos, const wxSize& size, long style)
{
	// The desktop's: a form opened while a modal dialog is open (wxCREATE_SDI_FRAME, the document's OnCreate) is a dialog
	// over it — a tab could not be reached until the modal closed.
	ibFrontendDocument* const document = view->GetDocument();

	if ((style & wxCREATE_SDI_FRAME) != 0) {

		wxIcon docIcon = document->GetIcon();

		// AS LARGE AS A TAB — the client window's size less a margin, when the caller names none: wx's default (400 DIP wide)
		// showed a choice form's list six rows high, and nothing grows the window to the form the server sends after it.
		wxSize frameSize = size;
		if (frameSize == wxDefaultSize) {
			if (ibAuiMDIClientWindow* const client = GetClientWindow()) {
				const wxSize tab = client->GetSize() - client->FromDIP(wxSize(64, 64));
				if (tab.x > 0 && tab.y > 0)
					frameSize = tab;
			}
		}

		// Over the INNERMOST modal, a form's dialog too — the frame, disabled under them, gives its place to the window that
		// takes the input (ibDialog::Create): over the first, a form chosen from a dialog opened by a modal window (a
		// condition's, in the list's settings) stood behind it.
		ibDialogDocChildFrame* subframe = new ibDialogDocChildFrame(document, view, wxTheApp->GetTopWindow(), wxID_ANY, document->GetTitle(), pos, frameSize, style & ~wxCREATE_SDI_FRAME);
		if (docIcon.IsOk())
			subframe->SetIcon(docIcon);
		subframe->SetExtraStyle(wxWS_EX_BLOCK_EVENTS);
		subframe->Center();
		return subframe;
	}

	wxIcon docIcon = document->GetIcon();

	ibAuiDocChildFrame* subframe = new ibAuiDocChildFrame(document, view, this, wxID_ANY, document->GetTitle(), pos, size, style);
	if (docIcon.IsOk())
		subframe->SetIcon(docIcon);
	subframe->SetExtraStyle(wxWS_EX_BLOCK_EVENTS);
	return subframe;
}

namespace {

// THE TOOLBAR EMPTIED as wxToolBar::ClearTools empties one — the windows of its controls too: ibAuiToolBar::Clear lets go
// of the items alone, and a control left behind (a sheet's Zoom) stayed on show over the next view's tools, and took
// clicks for a view no longer shown (2026-10-20).
void ClearTools(ibAuiToolBar& toolbar)
{
	for (size_t idx = 0; idx < toolbar.GetToolCount(); ++idx)
		if (wxWindow* const window = toolbar.FindToolByIndex(static_cast<int>(idx))->GetWindow())
			window->Destroy();
	toolbar.Clear();
}

} // namespace

void ibFrontendMainFrame::ActivateView(ibFrontendView* view, bool activate)
{
	if (m_docToolbar == nullptr)
		return;

	// ⭐ ASKED FIRST — THE WINDOW FROZEN BEFORE ITS MENU AND TOOLBAR CHANGE, the panes laid out when the work is done:
	// the tree taking the focus from a sheet deactivates one view and activates another, and each step stood on the
	// screen as it happened — two menus put up, the toolbar emptied and filled, then the layout (2026-11-11, Max:
	// "changing the focus, the sheet to the tree, flickers")
	UpdateManager();

	wxFrame* const viewFrame = dynamic_cast<wxFrame*>(view->GetFrame());

	if (activate) {

#if wxUSE_MENUS
		// ⭐ ONE BAR, THE WINDOW'S: the view's own menus (CreateMenuBar) put in it after Edit, where a document's menus
		// stand, the menus of the view shown before taken out. The view's frame took a bar of its own, and the window put
		// it up in place of its own - every menu of the window copied into it item by item at each activation, four or
		// five bars put up at a tab switched, each its window hidden or shown and the frame laid out: the menu flickered
		// (2026-11-12, Max). On GTK3/Cocoa the same - the bar is the engine's there too
		if (viewFrame != nullptr) {
			wxMenuBar* const bar = GetMenuBar();
			ClearMenus(bar, m_viewMenus, m_viewShortcuts);
			const std::unique_ptr<wxMenuBar> own(view->CreateMenuBar());
			if (bar != nullptr && own != nullptr) {
				const int edit = bar->FindMenu(ibGetStockLabel(wxID_EDIT));
				size_t pos = edit != wxNOT_FOUND ? edit + 1 : 0;
				while (own->GetMenuCount() > 0) {
					const wxString title = own->GetMenuLabel(0);
					wxMenu* const menu = own->Remove(0);
					AddShortcutsFromMenu(menu, m_viewShortcuts);
					bar->Insert(pos++, menu, title);
					m_viewMenus.push_back(menu);
				}
			}

			// ⭐ …AND THEIR KEYS THE WINDOW'S, with every other command's: a key pressed in the tab reaches the window's
			// accelerators - the windows from the focus up are asked for theirs, the tab's frame passing the key on - and
			// never the bar's reading of its labels: that one answers the window's wxEVT_CHAR_HOOK, and the tab's frame
			// keeps its events to itself (wxWS_EX_BLOCK_EVENTS, CreateChildFrame). "Test form  Ctrl+R" stood in the Form
			// menu, and Ctrl+R did nothing (2026-11-30, Max: "the key is there, it does not react")
			UpdateHotKeys();
		}
#endif
		if (viewFrame != nullptr) {
			ClearTools(*m_docToolbar);
			view->OnCreateToolbar(m_docToolbar);
			m_docToolbar->Realize();
		}
	}
	else {

#if wxUSE_MENUS
		// …deactivated, its menus stay in the bar, greyed until it is back - the active child's, whose menus they are
		// (its frame put up a copy of its whole bar, every item disabled)
		if (viewFrame != nullptr && GetActiveChild() == viewFrame) {
			wxMenuBar* const bar = GetMenuBar();
			for (wxMenu* const menu : m_viewMenus)
				for (size_t pos = 0; bar != nullptr && pos < bar->GetMenuCount(); ++pos)
					if (bar->GetMenu(pos) == menu) {
						bar->EnableTop(pos, false);
						break;
					}
		}
#endif
		for (size_t idx = 0; idx < m_docToolbar->GetToolCount(); idx++) {
			m_docToolbar->EnableTool(m_docToolbar->FindToolByIndex(idx)->GetId(), false);
		}
	}
}

void ibFrontendMainFrame::UpdateFrameManager()
{
	// Laid out already — by the window about to be shown (Show), before the turn UpdateManager left it to.
	if (!m_callUpdateFrameManager)
		return;

	unsigned int view_count = 0;

	if (m_docManager != nullptr) {
		for (auto& doc : m_docManager->GetDocumentsVector()) {
			view_count += (unsigned int)doc->GetViewsVector().size();
		}
	}

	// the last view gone, its toolbar and its menus go with it - and their keys
	if (view_count == 0) {
		ClearTools(*m_docToolbar);
		if (!m_viewMenus.empty()) {
			ClearMenus(GetMenuBar(), m_viewMenus, m_viewShortcuts);
			UpdateHotKeys();
		}
	}

	ibAuiPaneInfo& infoToolBar = m_mgr.GetPane(m_docToolbar);
	const bool showToolBar = m_docToolbar->GetToolCount() > 0;

	// ⭐ THE TOOLBAR THAT COMES AND GOES STANDS LAST IN ITS ROW. A toolbar row keeps its panes by PIXEL offset, and every
	// layout writes the offsets it arrived at back into them. Appearing before another toolbar, this one pushed it along;
	// hidden again, it left that one where it had been pushed to — a gap as wide as itself. Placed after everything
	// already in the row, its coming moves nothing and its going leaves nothing behind.
	if (showToolBar && !infoToolBar.IsShown()) {
		int rowEnd = 0;
		const ibAuiPaneInfoArray& panes = m_mgr.GetAllPanes();
		for (size_t i = 0; i < panes.GetCount(); ++i) {
			const ibAuiPaneInfo& pane = panes.Item(i);
			if (&pane == &infoToolBar || !pane.IsShown() || !pane.IsToolbar())
				continue;
			if (pane.dock_direction == infoToolBar.dock_direction && pane.dock_layer == infoToolBar.dock_layer
				&& pane.dock_row == infoToolBar.dock_row && pane.dock_pos + pane.rect.width > rowEnd)
				rowEnd = pane.dock_pos + pane.rect.width;
		}
		infoToolBar.Position(rowEnd);
	}
	infoToolBar.Show(showToolBar);

	infoToolBar.BestSize(m_docToolbar->GetSize());
	infoToolBar.FloatingSize(
		m_docToolbar->GetSize().x,
		m_docToolbar->GetSize().y + 25
	);

	m_mgr.Update();
	m_callUpdateFrameManager = false;

	// ...and the window painted once, as the work left it (UpdateManager froze it)
	Thaw();
}

//********************************************************************************
//*                                    Events                                    *
//********************************************************************************

void ibFrontendMainFrame::OnCloseWindow(wxCloseEvent& event)
{
	// wx carries the force flag on the event: a close that cannot be vetoed is a forced close, so nobody is asked.
	const bool force = !event.CanVeto();

	// ⭐ ONE CLOSE AT A TIME. The asking pass puts questions up ("save the changes?"), and a question runs a message
	// loop — in which a SECOND close can arrive; the close that is asking decides (the desktop's own lesson, 2026-09-16).
	// …and not under a window asking: it runs a message loop over the frame, its window on the stack of the call that
	// asks (ShowRequest) - a close let through destroyed the frame under it, and with it the window, a stack object
	// deleted (an Output list's column choice; a close from the taskbar, 2026-11-13). The window asking decides first —
	// the client's own as well: the LINQ constructor on a module's tab, a stack object, was deleted with the tab the
	// close took (an assistant's app_close, 2026-11-19).
	if ((m_closingWindow || !m_asking.empty() || ibIsModalShown()) && !force) {
		event.Veto();
		return;
	}

	// ⭐ NOR IS A FORCED ONE DESTROYED UNDER A WINDOW ASKING (#715). Nobody is asked — a signal (ibWxApp::OnStopSignal), the
	// system's end of session — but destroyed there, the frame was deleted in that window's loop (wx deletes in the idle of
	// any loop) with the call that asked still on the stack: the start's question (Show → Ask → ShowRequest) aborted the
	// process. The window asking is closed unanswered — the innermost, whose loop is running — and the client goes as from
	// the server's Exit: once nothing is under way (OnIdle), or the start has given up (Show).
	if (force && (!m_asking.empty() || ibIsModalShown())) {
		m_exitGranted = true;
		for (wxWindowList::compatibility_iterator node = wxTopLevelWindows.GetLast(); node; node = node->GetPrevious()) {
			wxDialog* const dialog = wxDynamicCast(node->GetData(), wxDialog);
			if (dialog != nullptr && dialog->IsModal()) {
				dialog->EndModal(wxID_CANCEL);
				break;
			}
		}
		return;
	}

	// Marked WHO is asking, for the whole of AllowClose — a mode's own questions before the base's too (the studio's
	// Save?): a refusal said while the window is closing does not close it a second time.
	if (!force) {
		m_closingWindow = true;
		const bool allowed = AllowClose();
		m_closingWindow = false;
		if (!allowed) {
			event.Veto();
			return;
		}
	}

	// Deliberately NOT event.Skip(): the base would run a second closing policy over the tabs (CloseAll) — the tabs
	// are the server's, and AllowClose asked it.
	Destroy();
}

void ibFrontendMainFrame::OnIdle(wxIdleEvent& event)
{
	event.Skip();

	// THE CLIENT GOES FROM THE MAIN LOOP — its exit granted (m_exitGranted), no call under way, no window asking. In
	// another loop's idle — a modal's, over a call of the frame — the frame closed there was deleted under that call
	// (#715); the main loop's runs over none.
	const wxEventLoopBase* const loop = wxEventLoopBase::GetActive();
	if (!m_exitGranted || m_closingWindow || m_calling != 0 || !m_asking.empty() || ibIsModalShown()
		|| loop == nullptr || !loop->IsMain())
		return;
	Close(true);
}

void ibFrontendMainFrame::OnExit(wxCommandEvent& WXUNUSED(event))
{
	Close();
}

void ibFrontendMainFrame::OnCloseAll(wxCommandEvent& WXUNUSED(event))
{
	// The server closes them, in one call — not the base's loop over the active child (ibAuiMDIParentFrame::CloseAll):
	// a tab's Close only posts its close, which that loop took for a refusal, and it stopped at the first.
	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibFrame::Command, static_cast<long long>(ibProtocol::ibFrame::ibCommand::CloseAll));
	Call(ibProtocol::ibMethod::Command, params, answer);
}

void ibFrontendMainFrame::OnMenu(wxCommandEvent& event)
{
	// An item of the server's menus — a command or a schema, by the wx id given it.
	const auto found = m_menuItems.find(event.GetId());
	if (found == m_menuItems.end()) {
		event.Skip();
		return;
	}

	const ibMenuItem what = found->second;
	if (what.schema && what.command != 0) {
		// The schema's command — done by the server, which asks the person what it needs to.
		ibProtocolNode params, answer;
		params.SetValue(ibProtocol::ibSchema::Schema, static_cast<long long>(what.number));
		params.SetValue(ibProtocol::ibSchema::Command, static_cast<long long>(what.command));
		Call(ibProtocol::ibMethod::Schema, params, answer);
	}
	else if (what.schema) {
		OpenSchema(static_cast<ibProtocol::ibSchema::ibKind>(what.number));
	}
	else {
		ibProtocolNode params, answer;
		params.SetValue(ibProtocol::ibSchema::Command, what.number);
		Call(ibProtocol::ibMethod::Command, params, answer);
	}
}

void ibFrontendMainFrame::OpenSchema(ibProtocol::ibSchema::ibKind schema)
{
	// The theme is the client's own, kept on this machine: the server is asked nothing of it.
	if (schema == ibProtocol::ibSchema::ibKind::Style) {
		ShowSchema(schema, ibProtocolNode());
		return;
	}

	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<long long>(schema));
	// The journal shows nothing of its own: its command opens its tab, which the frame brings.
	if (schema == ibProtocol::ibSchema::ibKind::AuditLog) {
		params.SetValue(ibProtocol::ibSchema::Command, static_cast<long long>(ibProtocol::ibSchema::ibCommand::Open));
		Call(ibProtocol::ibMethod::Schema, params, answer);
	}
	else if (Call(ibProtocol::ibMethod::Schema, params, answer))
		ShowSchema(schema, answer);
}

void ibFrontendMainFrame::OnEditCommand(wxCommandEvent& event)
{
	EditFocused(event.GetId());
}

void ibFrontendMainFrame::OnTabChanged(ibAuiNotebookEvent& event)
{
	// The MDI client keeps its active child by this event too.
	event.Skip();
	if (m_drawing)
		return;

	const ibTabDocument* const document = DocumentAt(event.GetSelection());
	if (document == nullptr || document->GetTabId() == GetActiveTab())
		return;

	// After the event: the answer redraws the tabs, which is no work for the middle of a notebook's own event.
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibFrame::Tab, document->GetTabId());
	Post(ibProtocol::ibMethod::Activate, params);
}

void ibFrontendMainFrame::OnSysColourChanged(wxSysColourChangedEvent& event)
{
	// The frame is told first and its windows after it (wxWindow::SendSysColourChangedEvents): the editors' options go
	// in once each window has taken the theme's colours anew - an editor's own set over the theme's paper, not under it;
	// and every tab shown drawn whole from the view it was drawn with last, a form's host having forgotten its shape as
	// the event reached it - built anew in the look in force (ibVisualHostClient). Every one shown, not the active one
	// alone: a book split in two shows a tab beside it, which kept the look it was built in (Max, 2026-11-25). A tab not
	// shown is built anew when it comes up. Whole is no patch at all: a node of no entries is a patch that changed
	// nothing, and a home page's cells would be passed over.
	event.Skip();
	CallAfter([this]() {
		UpdateEditorOptions();
		const ibProtocolNode whole = ibProtocolNode().FindChild(ibProtocol::ibFrame::Patch);
		m_drawing = true;
		for (const auto& [tabId, document] : m_documents) {
			const ibFrontendView* const view = document->GetFirstView();
			const wxWindow* const frame = view != nullptr ? view->GetFrame() : nullptr;
			if (frame != nullptr && frame->IsShownOnScreen() && document->IsShownInTab())
				document->DrawView(document->GetDrawnView(), whole);
		}
		m_drawing = false;
	});
}

// ---------------------------------------------------------------------------
// ibDocBottomStatusBar — the bar along the bottom.
// ---------------------------------------------------------------------------

namespace {

// The lamp. Muted rather than a signal green: it reports a steady state, and the
// bar it sits in is a quiet one.
const wxColour kAssistantLampOn(0x4F, 0x8A, 0x53);   // #4F8A53 sage

// Sized to the longest thing the field ever says, so the message beside it does
// not jump when the assistant starts.
const int kAssistantFieldWidth = 210;

} // namespace

ibDocBottomStatusBar::ibDocBottomStatusBar(wxWindow* parent, wxWindowID id, long style, const wxString& name)
	: ibStatusBar(parent, id, style, name)
{
	// -1 is "share what is left"; a positive number is a fixed width. So the message grows with the window, and the
	// fields after it take a width only once they say something (DoUpdateStatusText).
	const int widths[FieldCount] = { -1, 0, 0 };
	SetFieldsCount(FieldCount);
	SetStatusWidths(FieldCount, widths);

	// wxSB_FLAT for the lamp: a sunken border around a field that is usually empty
	// draws a box on the bar for no reason.
	const int styles[FieldCount] = { wxSB_NORMAL, wxSB_FLAT, wxSB_FLAT };
	SetStatusStyles(FieldCount, styles);
}

void ibDocBottomStatusBar::DoUpdateStatusText(int number)
{
	if (number == FieldVersions || number == FieldAssistant) {
		// The versions as wide as their text with a margin each side, the lamp its own width - each none while it says
		// nothing: with the assistant off the versions stand at the right-hand end.
		const wxString versions = GetStatusText(FieldVersions);
		const int widths[FieldCount] = { -1, versions.IsEmpty() ? 0 : GetTextExtent(versions).GetWidth() + 16,
			GetStatusText(FieldAssistant).IsEmpty() ? 0 : kAssistantFieldWidth };
		SetStatusWidths(FieldCount, widths);
	}
	ibStatusBar::DoUpdateStatusText(number);
}

void ibDocBottomStatusBar::DrawStatusField(wxDC& dc, const wxRect& rect, int n, int flags)
{
	if (n != FieldAssistant || GetStatusText(FieldAssistant).IsEmpty()) {
		ibStatusBar::DrawStatusField(dc, rect, n, flags);
		return;
	}

	// A lit lamp, then the text moved clear of it. The rectangle handed to the base is
	// narrowed rather than the text indented, so clipping still measures against the space
	// the text actually has.
	const int diameter = wxMax(6, dc.GetCharHeight() / 2);
	const int cx = rect.x + 8 + diameter / 2;
	const int cy = rect.y + rect.height / 2;

	dc.SetBrush(wxBrush(kAssistantLampOn));
	dc.SetPen(wxPen(kAssistantLampOn));
	dc.DrawCircle(cx, cy, diameter / 2);

	wxRect textRect(rect);
	const int taken = (cx + diameter / 2 + 4) - rect.x;
	textRect.x     += taken;
	textRect.width -= taken;

	ibStatusBar::DrawStatusField(dc, textRect, n, flags);
}
