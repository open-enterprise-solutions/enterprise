#include "launcher.h"
#include "backend/appData.h"
#include "core/launchTicket.h"
#include "core/fileSystem.h"
#include "core/startProcess.h"   // ibStartWebServer

#include <wx/filename.h>
#include <wx/log.h>
#include "deskgui/univ/messageDialog.h"   // ibMessageBox — a start that failed is said
#include <wx/stdpaths.h>
#include <wx/utils.h>   // wxLaunchDefaultBrowser, wxYieldIfNeeded
#include <wx/file.h>    // the list's file, read and written whole

#include "core/exception.h"         // ibCoreException — a list that is not well-formed
#include "core/xml/xmlDocument.h"   // ibXmlDocument — the list as read
#include "core/xml/xmlText.h"       // ibXmlWriter — the list as written
#include "core/style/style.h"        // ibStyle::Platform — the panel's colours, the theme's tiers
#include "deskgui/typeconv.h"        // typeConv::ColourToWxColour
#include "deskgui/univ/ctrl/staticLine.h"

#include <memory>         // std::unique_ptr — the panel's smoothed DC
#include <wx/dcgraph.h>   // wxGCDC — the plate's rounded rim smoothed
#include <wx/settings.h>  // wxSystemSettings::GetAppearance — the look in force
#include <wx/control.h>   // wxControl::Ellipsize — a long address cut in the middle

namespace {

// A colour of the platform style in the look in force — the tiers the theme paints with (docs/private/ui-palette.md).
wxColour StyleColour(ibStyleItem item) {
	const ibStyleLook look = wxSystemSettings::GetAppearance().IsDark() ? ibStyleLook::Dark : ibStyleLook::Light;
	return typeConv::ColourToWxColour(std::get<ibColour>(ibStyle::Platform().Get(item, look)));
}

wxString BuildLaunchCommand(const wxString& exeName, const ibListInfo& info, ibLaunchSecrets& secrets) {
	// The program beside this one — a flat build's studio beside launcher, a bundle's studio.app beside launcher.app
	// (ibExecutablePath).
	wxString cmd = wxT("\"") + wxString(ibExecutablePath(exeName)) + wxT("\"");
	secrets = ibLaunchSecrets();

	if (info.m_connection == ibLauncherConnection::File) {
		if (!info.m_strFilePath.IsEmpty())
			cmd += wxT(" -file \"") + info.m_strFilePath + wxT("\"");
	}
	else {
		// The cluster's base and the web's publication — one road in the client, the server's protocol.
		cmd += wxT(" -address \"") + info.GetAddress() + wxT("\"");
	}

	// Pass locale from appData singleton (already read from backend.conf)
	if (appData != nullptr) {
		wxString locale = appData->GetLocale();
		if (!locale.IsEmpty())
			cmd += wxT(" -lc ") + locale;
	}

	return cmd;
}

} // anonymous namespace

wxString ibListInfo::GetAddress() const {
	switch (m_connection) {
	case ibLauncherConnection::Server:
		return wxT("oes://") + m_strServer + wxT("/") + m_strDatabase;
	case ibLauncherConnection::Web:
		return m_strAddress;
	default:
		return wxEmptyString;
	}
}

void ibDialogLauncher::LoadListIB() {

	wxLogNull logNo;

	wxString directory =
		wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir::Dir_Cache) + wxFileName::GetPathSeparator() + wxT("OES");

	// Make sure the directory exists.
	wxFileName strFileName(directory, "ib_list.xml");

	ibXmlDocument document;
	try {
		wxFile file;
		wxString text;
		if (file.Open(strFileName.GetFullPath()) && file.ReadAll(&text, wxConvUTF8))
			document.Load(text, strFileName.GetFullPath());
	}
	catch (const ibCoreException&) {
		// A list that is not well-formed is as none.
	}
	if (document.GetRoot() != nullptr) {
		const ibXmlNode* root = document.GetRoot();
		const ibXmlNode* node = root->GetChildren();
		while (node != nullptr) {
			if (node->GetName() == "item") {
				ibListInfo listInfo; wxString strNameIB;
				// A list written before the cluster and the web: filemode, 1 — a file base, 0 — a base on a DBMS server,
				// which comes back as the cluster's base of the same name on the same host (its port, the DBMS's, is not read).
				wxString strFileMode;
				bool hasConnection = false;
				const ibXmlNode* nodeItem = node->GetChildren();
				while (nodeItem != nullptr) {
					if (nodeItem->GetName() == "name" && nodeItem->GetChildren()) {
						strNameIB = nodeItem->GetChildren()->GetContent();
					}
					else if (nodeItem->GetName() == "connection" && nodeItem->GetChildren()) {
						const wxString connection = nodeItem->GetChildren()->GetContent();
						listInfo.m_connection = connection == "server" ? ibLauncherConnection::Server
							: connection == "web" ? ibLauncherConnection::Web : ibLauncherConnection::File;
						hasConnection = true;
					}
					else if (nodeItem->GetName() == "filemode" && nodeItem->GetChildren()) {
						strFileMode = nodeItem->GetChildren()->GetContent();
					}
					else if (nodeItem->GetName() == "filepath" && nodeItem->GetChildren()) {
						listInfo.m_strFilePath = nodeItem->GetChildren()->GetContent();
					}
					else if (nodeItem->GetName() == "server" && nodeItem->GetChildren()) {
						listInfo.m_strServer = nodeItem->GetChildren()->GetContent();
					}
					else if (nodeItem->GetName() == "database" && nodeItem->GetChildren()) {
						listInfo.m_strDatabase = nodeItem->GetChildren()->GetContent();
					}
					else if (nodeItem->GetName() == "address" && nodeItem->GetChildren()) {
						listInfo.m_strAddress = nodeItem->GetChildren()->GetContent();
					}
					nodeItem = nodeItem->GetNext();
				}
				if (!hasConnection && strFileMode == "0")
					listInfo.m_connection = ibLauncherConnection::Server;

				m_listInfoBase.emplace_back(strNameIB, listInfo);
				m_listIBwnd->AppendString(strNameIB);
			}
			// Past a node that is not an item too: it stood in the loop for ever.
			node = node->GetNext();
		}
	}
}

void ibDialogLauncher::SaveListIB() {

	ibXmlWriter writer(ibT("ib_list.xml"), ibCodePage::Of(ibCodePage::kUtf8));
	writer.SetIndent(true);
	writer.WriteXmlDeclaration(ibT("UTF-8"));
	writer.WriteStartElement(ibT("ib"), ibString());

	// <tag>text</tag>, inside the item.
	const auto writeText = [&writer](const ibString& tag, const ibString& text) {
		writer.WriteStartElement(tag, ibString());
		writer.WriteText(text);
		writer.WriteEndElement();
	};

	for (auto& list : m_listInfoBase) {
		writer.WriteStartElement(ibT("item"), ibString());
		writeText(ibT("name"), list.first);

		const ibLauncherConnection connection = list.second.m_connection;
		writeText(ibT("connection"),
			connection == ibLauncherConnection::Server ? ibT("server") : connection == ibLauncherConnection::Web ? ibT("web") : ibT("file"));

		writeText(ibT("filepath"), list.second.m_strFilePath);
		writeText(ibT("server"), list.second.m_strServer);
		writeText(ibT("database"), list.second.m_strDatabase);
		writeText(ibT("address"), list.second.m_strAddress);

		writer.WriteEndElement();
	}

	writer.WriteEndElement();
	writer.Finish();

	wxString directory =
		wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir::Dir_Cache) + wxFileName::GetPathSeparator() + wxT("OES");

	// Make sure the directory exists.
	wxFileName strFileName(directory, "ib_list.xml");
	strFileName.Mkdir(0777, wxPATH_MKDIR_FULL);

	wxFile file(strFileName.GetFullPath(), wxFile::write);
	if (file.IsOpened())
		file.Write(writer.Take(), wxConvUTF8);
}

ibDialogLauncher::ibDialogLauncher(wxWindow* parent, wxWindowID id, const wxString& title, const wxPoint& pos, const wxSize& size, long style) : ibDialog(parent, id, title, pos, size, style)
{
	Bind(wxEVT_CLOSE_WINDOW, &ibDialogLauncher::OnCloseWindow, this);

	this->SetSizeHints(FromDIP(wxSize(600, 480)), wxDefaultSize);

	const int edge = FromDIP(16);   // the window's margin, and the gap between the list and the buttons
	const int step = FromDIP(10);   // between two buttons of a group

	wxBoxSizer* mainSizer = new wxBoxSizer(wxHORIZONTAL);
	wxBoxSizer* sizerLeft = new wxBoxSizer(wxVERTICAL);

	m_basePanel = new ibLauncherBasePanel(this);
	m_listIBwnd = m_basePanel->GetList();
	m_listIBwnd->Bind(wxEVT_LISTBOX, &ibDialogLauncher::OnSelectedList, this);
	m_listIBwnd->Bind(wxEVT_LISTBOX_DCLICK, &ibDialogLauncher::OnSelectedDClickList, this);
	sizerLeft->Add(m_basePanel, 1, wxEXPAND);

	mainSizer->Add(sizerLeft, 1, wxALL | wxEXPAND, edge);

	// THE BUTTONS ARE TILES (ibButtonStyle): the three that start a program lead on - their picture and label at the
	// leading edge, a chevron at the trailing one; the list's own commands and Exit centred.
	const ibButtonStyle launch{ ibButtonVariant::Tile, ibButtonSize::Large, ibButtonAlign::Start, true };
	const ibButtonStyle command{ ibButtonVariant::Tile, ibButtonSize::Large, ibButtonAlign::Centre, false };
	const wxSize pictureSize(22, 22);
	const auto makeButton = [&](wxWindowID buttonId, const wxString& label, ibLauncherPicture picture,
		const ibButtonStyle& buttonStyle, void (ibDialogLauncher::*handler)(wxCommandEvent&)) {
		ibButton* button = new ibButton(this, buttonId, label);
		button->SetButtonStyle(buttonStyle);
		button->SetBitmap(ibGetLauncherPicture(picture, pictureSize));
		button->Bind(wxEVT_BUTTON, handler, this);
		return button;
	};
	const auto separator = [this]() { return new ibStaticLine(this, wxID_ANY); };

	wxBoxSizer* sizerRight = new wxBoxSizer(wxVERTICAL);

	// The workspace twice - its window and the browser - then the studio.
	m_buttonWorkspace = makeButton(wxID_ANY, _("Workspace (GUI)"), ibLauncherPicture::Workspace, launch, &ibDialogLauncher::OnButtonWorkspace);
	m_buttonWeb = makeButton(wxID_ANY, _("Workspace (Web)"), ibLauncherPicture::Web, launch, &ibDialogLauncher::OnButtonWeb);
	m_buttonStudio = makeButton(wxID_ANY, _("Studio (GUI)"), ibLauncherPicture::Studio, launch, &ibDialogLauncher::OnButtonStudio);
	sizerRight->Add(m_buttonWorkspace, 0, wxEXPAND);
	sizerRight->Add(m_buttonWeb, 0, wxTOP | wxEXPAND, step);
	sizerRight->Add(m_buttonStudio, 0, wxTOP | wxEXPAND, step);

	sizerRight->Add(separator(), 0, wxTOP | wxBOTTOM | wxEXPAND, FromDIP(22));

	// The list's own: a base added, edited, deleted.
	m_buttonAdd = makeButton(wxID_ANY, _("Add"), ibLauncherPicture::Add, command, &ibDialogLauncher::OnButtonAdd);
	m_buttonEdit = makeButton(wxID_ANY, _("Edit"), ibLauncherPicture::Edit, command, &ibDialogLauncher::OnButtonEdit);
	m_buttonDelete = makeButton(wxID_ANY, _("Delete"), ibLauncherPicture::Delete, command, &ibDialogLauncher::OnButtonDelete);
	sizerRight->Add(m_buttonAdd, 0, wxEXPAND);
	sizerRight->Add(m_buttonEdit, 0, wxTOP | wxEXPAND, step);
	sizerRight->Add(m_buttonDelete, 0, wxTOP | wxEXPAND, step);

	// Exit at the bottom, apart.
	sizerRight->AddStretchSpacer(1);
	sizerRight->Add(separator(), 0, wxTOP | wxBOTTOM | wxEXPAND, FromDIP(22));
	m_buttonExit = makeButton(wxID_EXIT, _("Exit"), ibLauncherPicture::Exit, command, &ibDialogLauncher::OnButtonClose);
	sizerRight->Add(m_buttonExit, 0, wxEXPAND);

	// the column as wide as its widest tile, and no narrower than a third of the window it was laid out for
	sizerRight->SetMinSize(wxSize(FromDIP(240), -1));
	mainSizer->Add(sizerRight, 0, wxTOP | wxBOTTOM | wxRIGHT | wxEXPAND, edge);

	this->SetSizer(mainSizer);
	this->Layout();

	this->Centre(wxBOTH);

	LoadListIB();
	m_basePanel->UpdateEmpty();
}

// THE BASES' PANEL (launcher.h). The list stands inside the plate's rim, clear of its rounded corners; its own frame
// goes - the plate's rim is the frame, and it shows the list's focus.
ibLauncherBasePanel::ibLauncherBasePanel(wxWindow* parent) : ibPanel(parent, wxID_ANY)
{
	m_welcome = ibGetLauncherPicture(ibLauncherPicture::Welcome, wxDefaultSize);
	m_list = new ibListBox(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, 0, nullptr, wxLB_SINGLE | wxBORDER_NONE);

	// the bases' names two points over the window's font, the row the theme's for that text (GetListboxItemHeight) - as
	// every list's (four over until 2026-11-13, then two - "too tall", then none - "the text is small", then one - "the
	// row is right, the font is crooked": 13 pixels of Segoe UI; then two, chosen from four sizes drawn; Max each time);
	// on GTK3/Cocoa the same
	wxFont listFont = GetFont();
	listFont.SetPointSize(listFont.GetPointSize() + 2);
	m_list->SetFont(listFont);

	// the rim follows the list's focus
	const auto rim = [this](wxFocusEvent& event) { Refresh(); event.Skip(); };
	m_list->Bind(wxEVT_SET_FOCUS, rim);
	m_list->Bind(wxEVT_KILL_FOCUS, rim);

	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(m_list, 1, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, FromDIP(8));
	sizer->Add(0, FooterHeight());   // the address's line (EraseBackground)
	SetSizer(sizer);
}

int ibLauncherBasePanel::FooterHeight() const
{
	return GetCharHeight() + FromDIP(16);
}

void ibLauncherBasePanel::SetAddress(const wxString& address)
{
	if (m_address == address)
		return;
	m_address = address;
	Refresh();
}

void ibLauncherBasePanel::UpdateEmpty()
{
	const bool empty = m_list->IsEmpty();
	if (m_list->IsShown() == !empty)
		return;
	m_list->Show(!empty);
	Layout();
	Refresh();
}

void ibLauncherBasePanel::EraseBackground(wxDC& dc, const wxRect& rect)
{
	// the ground at the plate's corners, the window's surface
	const wxColour ground = GetParent()->GetBackgroundColour();
	dc.SetPen(*wxTRANSPARENT_PEN);
	dc.SetBrush(wxBrush(ground));
	dc.DrawRectangle(rect);

	// the plate: the content's colour, the palette border round it - the accent's while the list has the focus
	const bool focused = m_list->IsShown() && m_list->HasFocus();
	wxGraphicsContext* gc = wxGraphicsContext::CreateFromUnknownDC(dc);
	std::unique_ptr<wxGCDC> owner(gc != nullptr ? new wxGCDC(gc) : nullptr);
	wxDC& paint = owner ? static_cast<wxDC&>(*owner) : dc;
	const int rimWidth = focused ? FromDIP(2) : 1;
	wxRect plate(GetClientSize());
	plate.Deflate(rimWidth / 2 + 1);
	paint.SetPen(wxPen(StyleColour(focused ? ibStyleItem::AccentPressed : ibStyleItem::Border), rimWidth));
	paint.SetBrush(wxBrush(StyleColour(ibStyleItem::FieldBackground)));
	paint.DrawRoundedRectangle(plate, FromDIP(10));

	// THE FOOT: a rule over it, the address in the alternate text, cut in the middle where it is long
	if (m_list->IsShown()) {
		const int footTop = plate.GetBottom() - FooterHeight() + FromDIP(4);
		paint.SetPen(wxPen(StyleColour(ibStyleItem::Border)));
		paint.DrawLine(plate.x + FromDIP(10), footTop, plate.GetRight() - FromDIP(10), footTop);
		if (!m_address.empty()) {
			paint.SetFont(GetFont());
			paint.SetTextForeground(StyleColour(ibStyleItem::FormText));
			const int room = plate.width - FromDIP(28);
			const wxString shown = wxControl::Ellipsize(m_address, paint, wxELLIPSIZE_MIDDLE, room);
			const int textH = paint.GetCharHeight();
			paint.DrawText(shown, plate.x + FromDIP(14), footTop + (plate.GetBottom() - footTop - textH) / 2);
		}
		return;
	}

	// THE WELCOME: the illustration, the launcher's name under it, a line under that - as one block in the middle
	const wxBitmap picture = m_welcome.GetBitmapFor(this);
	const wxSize art = picture.IsOk() ? picture.GetLogicalSize() : wxSize();

	wxFont titleFont = GetFont();
	titleFont.SetFractionalPointSize(titleFont.GetFractionalPointSize() * 2.2);
	titleFont.SetWeight(wxFONTWEIGHT_SEMIBOLD);
	wxFont lineFont = GetFont();
	lineFont.SetFractionalPointSize(lineFont.GetFractionalPointSize() + 3);

	const wxString title = _("Launch OES");
	const wxString line = _("Select a workspace to continue");
	paint.SetFont(titleFont);
	const wxSize titleSize = paint.GetTextExtent(title);
	paint.SetFont(lineFont);
	const wxSize lineSize = paint.GetTextExtent(line);

	const int gapArt = FromDIP(8), gapLine = FromDIP(6);
	const int blockH = art.y + gapArt + titleSize.y + gapLine + lineSize.y;
	int y = plate.y + (plate.height - blockH) / 2;
	const int cx = plate.x + plate.width / 2;

	if (picture.IsOk())
		paint.DrawBitmap(picture, cx - art.x / 2, y, true);
	y += art.y + gapArt;

	paint.SetFont(titleFont);
	paint.SetTextForeground(StyleColour(ibStyleItem::FieldText));
	paint.DrawText(title, cx - titleSize.x / 2, y);
	y += titleSize.y + gapLine;

	paint.SetFont(lineFont);
	paint.SetTextForeground(StyleColour(ibStyleItem::FormText));
	paint.DrawText(line, cx - lineSize.x / 2, y);
}

ibDialogLauncher::~ibDialogLauncher()
{
	SaveListIB();
}

static wxString FormatInfoLabel(const ibListInfo& info) {
	if (info.m_connection == ibLauncherConnection::File) {
		return wxT("file: ") + info.m_strFilePath;
	}
	return info.GetAddress();
}

void ibDialogLauncher::OnSelectedList(wxCommandEvent& event) {
	int selection = m_listIBwnd->GetSelection();
	if (selection == wxNOT_FOUND) return;
	auto itSelection = m_listInfoBase.begin() + selection;
	m_basePanel->SetAddress(FormatInfoLabel(itSelection->second));
}

// ONE ROAD TO START AN APPLICATION — the double click, Enterprise and Studio were three copies of it.
void ibDialogLauncher::StartApplication(const wxString& appName) {
	int selection = m_listIBwnd->GetSelection();
	if (selection == wxNOT_FOUND) return;
	auto itSelection = m_listInfoBase.begin() + selection;
	ibLaunchSecrets secrets;
	const wxString executeCmd = BuildLaunchCommand(appName, itSelection->second, secrets);

	// ⭐ A START THAT FAILED IS SAID, AND THE LAUNCHER STAYS. The spawn answers 0 when nothing was started; the
	// launcher used to close regardless, so a missing executable looked exactly like a click that did nothing —
	// which is how the studio "would not start" on a Mac with nothing on screen to say why.
	if (ibStartProcess(executeCmd, secrets) == 0) {
		ibMessageBox(ibString::Format(_("Could not start %s.\n\n%s"), appName, executeCmd),
			_("Launch OES"), wxOK | wxICON_ERROR, this);
		return;
	}
	Close(true);
}

void ibDialogLauncher::OnSelectedDClickList(wxCommandEvent& event) {
	StartApplication(wxT("appworkspace"));
}

void ibDialogLauncher::OnButtonWorkspace(wxCommandEvent& event) {
	StartApplication(wxT("appworkspace"));
}

void ibDialogLauncher::OnButtonStudio(wxCommandEvent& event) {
	StartApplication(wxT("appstudio"));
}

void ibDialogLauncher::OnButtonWeb(wxCommandEvent& event) {
	int selection = m_listIBwnd->GetSelection();
	if (selection == wxNOT_FOUND) return;
	auto itSelection = m_listInfoBase.begin() + selection;
	const ibListInfo& info = itSelection->second;

	// A PUBLICATION is on a web server already: its page is the link.
	if (info.m_connection == ibLauncherConnection::Web) {
		wxLaunchDefaultBrowser(info.m_strAddress);
		Close(true);
		return;
	}

	// THE WEB SERVER publishes the base — a file base under its folder's name, the cluster's under its name there — and
	// the browser opens its page; a login is the browser's (webserver/webServer.h).
	wxString cmd = wxT("\"") + wxString(ibExecutablePath(wxT("webserver"))) + wxT("\"");
	if (info.m_connection == ibLauncherConnection::File)
		cmd += wxT(" --file=\"") + info.m_strFilePath + wxT("\"");
	else
		cmd += wxT(" --server=\"") + info.GetAddress() + wxT("\"");
	if (appData != nullptr) {
		wxString locale = appData->GetLocale();
		if (!locale.IsEmpty())
			cmd += wxT(" --locale=") + locale;
	}

	// The window keeps painting while the base opens, and the browser is launched before the launcher closes.
	ibString url;
	if (ibStartWebServer(cmd, url, []() { wxYieldIfNeeded(); }) == 0) {
		ibMessageBox(ibString::Format(_("Could not start %s.\n\n%s"), wxT("webserver"), cmd),
			_("Launch OES"), wxOK | wxICON_ERROR, this);
		return;
	}
	if (!url.IsEmpty())
		wxLaunchDefaultBrowser(url);
	Close(true);
}

#include "connectionDB.h"

void ibDialogLauncher::OnButtonAdd(wxCommandEvent& event) {
	ibDialogConnection* connection_db = new ibDialogConnection(this, wxID_ANY);
	const int res = connection_db->ShowModal();
	if (res == wxID_OK) {

		const ibListInfo listInfo = connection_db->GetListInfo();

		m_listInfoBase.emplace_back(connection_db->GetNameIB(), listInfo);

		m_listIBwnd->AppendString(connection_db->GetNameIB());
		m_listIBwnd->Select(m_listIBwnd->GetCount() - 1);

		m_basePanel->SetAddress(FormatInfoLabel(listInfo));
		m_basePanel->UpdateEmpty();
	}

	connection_db->Destroy();
	event.Skip();
}

void ibDialogLauncher::OnButtonEdit(wxCommandEvent& event) {

	int selection = m_listIBwnd->GetSelection();
	if (selection == wxNOT_FOUND) return;
	auto itSelection = m_listInfoBase.begin() + selection;

	ibDialogConnection* connection_db = new ibDialogConnection(this, wxID_ANY);
	connection_db->InitConnection(itSelection->first, itSelection->second);
	const int res = connection_db->ShowModal();
	if (res == wxID_OK) {

		const ibListInfo listInfo = connection_db->GetListInfo();

		m_listIBwnd->Insert(connection_db->GetNameIB(), selection);
		m_listIBwnd->Delete(selection + 1);
		itSelection->first = connection_db->GetNameIB();
		itSelection->second = listInfo;

		m_basePanel->SetAddress(FormatInfoLabel(listInfo));
	}
	connection_db->Destroy();
	event.Skip();
}

void ibDialogLauncher::OnButtonDelete(wxCommandEvent& event) {
	int selection = m_listIBwnd->GetSelection();
	if (selection == wxNOT_FOUND) return;
	auto itSelection = m_listInfoBase.begin() + selection;
	m_listIBwnd->Delete(m_listIBwnd->GetSelection());
	m_listInfoBase.erase(itSelection);
	m_basePanel->SetAddress(wxEmptyString);
	m_basePanel->UpdateEmpty();
	event.Skip();
}

void ibDialogLauncher::OnButtonClose(wxCommandEvent& event) {
	Close(true);
}

// A modeless dialog closed is only hidden (wxDialogBase::EndDialog): the launcher's is destroyed, as a frame is.
void ibDialogLauncher::OnCloseWindow(wxCloseEvent& event) {
	Destroy();
}
