#include "webAddress.h"

#include <chrono>
#include <filesystem>
#include <thread>

#include <wx/clipbrd.h>
#include <wx/evtloop.h>
#include <wx/sizer.h>
#include <wx/utils.h>   // wxBusyCursor, wxLaunchDefaultBrowser

#include "core/fileSystem.h"
#include "core/picturePredefined.h"
#include "core/startProcess.h"
#include "deskgui/univ/choiceDialog.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/messageDialog.h"
#include "deskgui/univ/textEntryDialog.h"
#include "frmclient/backend/appData.h"
#include "frmclient/backend/backend_picture.h"
#include "frmclient/mainFrame/mainFrame.h"
#include "protocol/protocol.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibWebAddress

namespace {

namespace ibWeb = ibProtocol::ibSchema::ibWebAddress;

enum {
	ID_WEB_PUBLISH = wxID_HIGHEST + 1,
	ID_WEB_STOP,
	ID_WEB_OPEN,
	ID_WEB_COPY,
	ID_WEB_ADD,
};

// One of the schema's commands. False — refused, and the person told why (the frame's Call says it).
bool WebAddressCommand(ibProtocol::ibSchema::ibCommand command, const ibProtocolNode& args)
{
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	if (frame == nullptr)
		return false;
	ibProtocolNode params, answer;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<long long>(ibProtocol::ibSchema::ibKind::WebAddress));
	params.SetValue(ibProtocol::ibSchema::Command, static_cast<long long>(command));
	params.SetValue(ibProtocol::ibSchema::Args, args);
	return frame->Call(ibProtocol::ibMethod::Schema, params, answer);
}

// THE BASE THIS STUDIO OPENED, as a web server publishes it: a folder of this computer's, or an application server's base.
ibWebPublication GetThisBase()
{
	ibWebPublication base;
	if (appData->GetFile().IsEmpty()) {
		base.m_kind = ibT("server");
		base.m_address = appData->GetAddress();
		base.m_trusted = appData->GetTrusted();
		base.m_name = base.m_address.AfterLast(ibT('/'));
	}
	else {
		std::error_code error;
		const std::filesystem::path folder = (std::filesystem::absolute(ibPathOf(appData->GetFile()), error) / "").parent_path();
		base.m_kind = ibT("firebird");
		base.m_directory = ibTextOf(folder);
		base.m_name = ibTextOf(folder.filename());
	}
	if (ibString refused; !ibWebConfig::CheckName(base.m_name, refused))
		base.m_name = ibT("base");
	return base;
}

// Waited for, a tenth of a second at a time, until `done` says so: the window paints meanwhile, and takes nothing else - no second command is
// pressed into the first.
bool WaitFor(std::chrono::seconds longest, const std::function<bool()>& done)
{
	const wxBusyCursor wait;
	for (const auto until = std::chrono::steady_clock::now() + longest; std::chrono::steady_clock::now() < until; ) {
		if (done())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		if (wxEventLoopBase* const loop = wxEventLoopBase::GetActive(); loop != nullptr && !loop->IsYielding())
			loop->YieldFor(wxEVT_CATEGORY_UI);
	}
	return done();
}

} // namespace

ibDialogWebAddress::ibDialogWebAddress(wxWindow* parent, const ibProtocolNode& shown) :
	ibDialog(parent, wxID_ANY, _("Web addresses"), wxDefaultPosition, wxSize(860, 480),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
	const int gap = FromDIP(6);
	m_bar = new ibAuiToolBar(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORZ_TEXT | ibAUI_TB_OVERFLOW);
	m_bar->AddTool(ID_WEB_PUBLISH, _("Publish"), ibBackendPicture::GetPicture(g_picGenerateCLSID),
		_("The base is opened in a browser from now on: the web server of this computer serves it, the studio closed as well"));
	m_bar->AddTool(ID_WEB_STOP, _("Stop"), ibBackendPicture::GetPicture(g_picStopCLSID), _("The base is taken off the web server"));
	m_bar->AddSeparator();
	m_bar->AddTool(ID_WEB_OPEN, _("Open in the browser"), ibBackendPicture::GetPicture(g_picOpenCLSID), _("The base's page, as a person opens it"));
	m_bar->AddTool(ID_WEB_COPY, _("Copy the address"), ibBackendPicture::GetPicture(g_picCopyCLSID), _("The address of the chosen line, or of the base's page"));
	m_bar->AddSeparator();
	m_bar->AddTool(ID_WEB_ADD, _("Another address..."), ibBackendPicture::GetPicture(g_picAddCLSID), _("A path the application declares nothing for"));
	m_bar->Realize();

	wxBoxSizer* const place = new wxBoxSizer(wxHORIZONTAL);
	m_name = new ibTextCtrl(this, wxID_ANY);
	m_name->SetToolTip(_("The base's name in the address: http://server/name/"));
	m_port = new ibTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(70, -1)));
	place->Add(new ibStaticText(this, wxID_ANY, _("Name in the address:")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
	place->Add(m_name, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 2 * gap);
	place->Add(new ibStaticText(this, wxID_ANY, _("Port:")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
	place->Add(m_port, 0, wxALIGN_CENTER_VERTICAL);

	m_state = new ibStaticText(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
	m_state->SetFont(m_state->GetFont().Bold());

	m_table = new ibListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
	m_table->EnableCheckBoxes(true);
	m_table->AppendColumn(_("Address"), wxLIST_FORMAT_LEFT, FromDIP(330));
	m_table->AppendColumn(_("Kind"), wxLIST_FORMAT_LEFT, FromDIP(110));
	m_table->AppendColumn(_("Object"), wxLIST_FORMAT_LEFT, FromDIP(230));
	m_table->AppendColumn(_("Kept"), wxLIST_FORMAT_LEFT, FromDIP(120));

	wxBoxSizer* const mainSizer = new wxBoxSizer(wxVERTICAL);
	mainSizer->Add(m_bar, 0, wxEXPAND);
	mainSizer->Add(place, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, gap);
	mainSizer->Add(m_state, 0, wxEXPAND | wxALL, gap);
	mainSizer->Add(new ibStaticText(this, wxID_ANY, _("What the base answers there, beside its page:")), 0, wxLEFT | wxRIGHT | wxTOP, gap);
	mainSizer->Add(m_table, 1, wxEXPAND | wxALL, gap);
	mainSizer->Add(new ibButton(this, wxID_CANCEL, _("Close")), 0, wxALIGN_RIGHT | wxLEFT | wxRIGHT | wxBOTTOM, gap);
	SetSizer(mainSizer);
	Layout();
	Centre(wxBOTH);

	m_bar->Bind(wxEVT_MENU, &ibDialogWebAddress::OnCommand, this);
	m_table->Bind(wxEVT_LIST_ITEM_CHECKED, &ibDialogWebAddress::OnChecked, this);
	m_table->Bind(wxEVT_LIST_ITEM_UNCHECKED, &ibDialogWebAddress::OnChecked, this);

	m_shown = shown;
	ShowPublication();
}

void ibDialogWebAddress::ShowPublication()
{
	ibWebConfig config;
	ibString error;
	const bool isRead = config.Read(ibWebConfig::DefaultFolder(), error);
	const ibWebPublication* const published = config.FindPublication(GetThisBase());
	ibWebRun run;
	const bool isRunning = isRead && config.ReadRunFile(run);
	const bool isServed = published != nullptr && isRunning
		&& std::find(run.m_names.begin(), run.m_names.end(), published->m_name) != run.m_names.end();

	m_page = isServed ? run.m_url + published->m_name + ibT("/") : ibString();
	m_name->ChangeValue(published != nullptr ? published->m_name : GetThisBase().m_name);
	m_port->ChangeValue(ibString::Format(ibT("%u"), static_cast<unsigned>(config.m_httpPort.value_or(ibPort::Web.m_first))));
	m_state->SetLabel(!isRead ? wxString(error)
		: isServed ? wxString::Format(_("Published: %s"), m_page)
		: published == nullptr ? _("The base is not published on this computer")
		: isRunning ? _("The web server is running, and could not open this base: its journal says why")
		: _("The base is published, and the web server is not running: press Publish"));
	m_bar->EnableTool(ID_WEB_STOP, published != nullptr);
	m_bar->EnableTool(ID_WEB_OPEN, isServed);
	m_bar->Refresh();
	Fill(m_shown);
}

wxString ibDialogWebAddress::GetAddress(const ibString& path) const
{
	return m_page.IsEmpty() ? path : m_page + path;
}

void ibDialogWebAddress::Fill(const ibProtocolNode& shown)
{
	m_shown = shown;
	m_table->DeleteAllItems();
	m_rows.clear();
	for (const ibProtocolNode& entry : shown.FindChild(ibWeb::Addresses).Children())
		m_rows.push_back({ entry, true });
	for (const ibProtocolNode& offer : shown.FindChild(ibWeb::Offers).Children())
		m_rows.push_back({ offer, false });
	for (const ibRow& row : m_rows) {
		const long index = m_table->InsertItem(m_table->GetItemCount(), GetAddress(row.m_entry.GetString(ibWeb::Path)));
		m_table->SetItem(index, 1, row.m_entry.GetString(ibWeb::Kind));
		m_table->SetItem(index, 2, row.m_entry.GetString(ibWeb::Title));
		if (row.m_isRegistered)
			m_table->SetItem(index, 3, row.m_entry.GetBool(ibWeb::Kept) ? _("In the base") : _("A session's"));
		m_table->CheckItem(index, row.m_isRegistered);
	}
}

void ibDialogWebAddress::Reload()
{
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	ibProtocolNode params, shown;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<long long>(ibProtocol::ibSchema::ibKind::WebAddress));
	if (frame != nullptr && frame->Call(ibProtocol::ibMethod::Schema, params, shown))
		Fill(shown);
}

bool ibDialogWebAddress::StopServer(const ibWebConfig& config)
{
	ibWebRun run;
	if (!config.ReadRunFile(run))
		return true;
	config.RemoveRunFile();
	if (WaitFor(std::chrono::seconds(20), [&run]() { return !ibProcessExists(run.m_pid); }))
		return true;
	ibMessageBox(_("The web server has not stopped yet: it is finishing what it answers. Try again in a moment."), GetTitle(), wxOK | wxICON_WARNING, this);
	return false;
}

bool ibDialogWebAddress::StartServer(const ibWebConfig& config)
{
	const long pid = ibStartProcess(ibT('"') + ibExecutablePath(ibT("webserver")) + ibT('"'));
	ibWebRun run;
	// As long as it is coming up: a file base is opened before the port is.
	if (pid != 0 && WaitFor(std::chrono::seconds(60), [&]() { return config.ReadRunFile(run) || !ibProcessExists(pid); }) && config.ReadRunFile(run))
		return true;
	ibMessageBox(ibString::Format(_("The web server did not start. Port %u may be taken by another program: choose another one. What it said is in its journal, in %s."),
		static_cast<unsigned>(config.m_httpPort.value_or(0)), ibDiagnosticFolder() + ibFILE_SEP_PATH + ibT("journal")), GetTitle(), wxOK | wxICON_ERROR, this);
	return false;
}

void ibDialogWebAddress::Publish()
{
	ibWebConfig config;
	ibWebPublication base = GetThisBase();
	base.m_name = ibString(m_name->GetValue()).Strip(ibString::both);
	unsigned long port = 0;
	ibString error;
	if (!ibString(m_port->GetValue()).Strip(ibString::both).ToULong(&port) || port == 0 || port > 65535)
		error = _("A port is a number from 1 to 65535");
	if (!error.IsEmpty() || !ibWebConfig::CheckName(base.m_name, error) || !config.Read(ibWebConfig::DefaultFolder(), error)) {
		ibMessageBox(error, GetTitle(), wxOK | wxICON_WARNING, this);
		return;
	}
	const ibWebPublication* const published = config.FindPublication(base);
	for (const ibWebPublication& other : config.m_publications)
		if (&other != published && other.m_name.IsSameAs(base.m_name, false)) {
			ibMessageBox(ibString::Format(_("Another base is published as '%s': %s"), other.m_name, other.m_kind == ibT("server") ? other.m_address : other.m_directory),
				GetTitle(), wxOK | wxICON_WARNING, this);
			return;
		}
	// THE SERVER READS ITS FOLDER AS IT STARTS, so it is started again - and whoever works in the other bases is asked about first.
	if (ibWebRun run; config.ReadRunFile(run) && config.m_publications.size() > (published != nullptr ? 1u : 0u)
		&& ibMessageBox(_("The web server is started again: the browsers open in its other bases connect anew. Publish?"), GetTitle(), wxYES_NO | wxICON_QUESTION, this) != wxYES)
		return;
	const bool isRenamed = published != nullptr && published->m_name != base.m_name;
	if ((isRenamed && !config.DeletePublication(published->m_name, error)) || !config.WritePublication(base, error)
		|| !config.WriteHttpPort(static_cast<std::uint16_t>(port), error)) {
		ibMessageBox(error, GetTitle(), wxOK | wxICON_ERROR, this);
		return;
	}
	config.m_httpPort = static_cast<std::uint16_t>(port);
	if (StopServer(config))
		StartServer(config);
}

void ibDialogWebAddress::Unpublish()
{
	ibWebConfig config;
	ibString error;
	if (!config.Read(ibWebConfig::DefaultFolder(), error)) {
		ibMessageBox(error, GetTitle(), wxOK | wxICON_WARNING, this);
		return;
	}
	const ibWebPublication* const published = config.FindPublication(GetThisBase());
	if (published == nullptr)
		return;
	ibWebRun run;
	const bool isRunning = config.ReadRunFile(run), isAlone = config.m_publications.size() == 1;
	if (ibMessageBox(isAlone || !isRunning ? _("Take the base off the web? The browsers open in it lose their connection.")
			: _("Take the base off the web? The web server is started again for the other bases."), GetTitle(), wxYES_NO | wxICON_QUESTION, this) != wxYES)
		return;
	if (!config.DeletePublication(published->m_name, error)) {
		ibMessageBox(error, GetTitle(), wxOK | wxICON_ERROR, this);
		return;
	}
	if (isRunning && StopServer(config) && !isAlone)
		StartServer(config);
}

void ibDialogWebAddress::OnCommand(wxCommandEvent& event)
{
	switch (event.GetId()) {
	case ID_WEB_PUBLISH: Publish(); ShowPublication(); break;
	case ID_WEB_STOP: Unpublish(); ShowPublication(); break;
	case ID_WEB_OPEN: wxLaunchDefaultBrowser(m_page); break;
	case ID_WEB_COPY: CopyAddress(); break;
	case ID_WEB_ADD: OnAdd(); break;
	}
}

void ibDialogWebAddress::CopyAddress()
{
	const long row = m_table->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
	const wxString address = row >= 0 ? m_table->GetItemText(row) : wxString(m_page);
	if (address.IsEmpty() || !wxTheClipboard->Open())
		return;
	wxTheClipboard->SetData(new wxTextDataObject(address));
	wxTheClipboard->Close();
}

// THE TICK IS THE REGISTRATION: what is offered is registered by it, what is registered taken off.
void ibDialogWebAddress::OnChecked(wxListEvent& event)
{
	const long index = event.GetIndex();
	const bool isChecked = event.GetEventType() == wxEVT_LIST_ITEM_CHECKED;
	if (index < 0 || static_cast<std::size_t>(index) >= m_rows.size() || m_rows[index].m_isRegistered == isChecked)
		return;   // as it stands: the table shows it
	const ibProtocolNode& entry = m_rows[index].m_entry;
	ibProtocolNode args;
	if (!isChecked)
		args.SetValue(ibWeb::Id, entry.GetString(ibWeb::Id));
	else
		for (const char* const key : { ibWeb::Kind, ibWeb::Path, ibWeb::Object })
			if (entry.Has(key))
				args.SetValue(key, entry.GetString(key));
	WebAddressCommand(isChecked ? ibProtocol::ibSchema::ibCommand::Create : ibProtocol::ibSchema::ibCommand::Remove, args);
	// Refused or done, the table says how it stands - once the list has told of this tick.
	CallAfter([this]() { Reload(); });
}

void ibDialogWebAddress::OnAdd()
{
	wxArrayString names;
	for (const ibProtocolNode& kind : m_shown.FindChild(ibWeb::Kinds).Children())
		names.Add(kind.GetString(ibWeb::Name));
	if (names.empty()) {
		ibMessageBox(_("No kind of web address is known to this platform."), GetTitle(), wxOK | wxICON_INFORMATION, this);
		return;
	}
	const int kind = names.size() == 1 ? 0 : ibGetSingleChoiceIndex(_("Which kind answers there:"), _("Add a web address"), names, this);
	if (kind < 0)
		return;
	const wxString path = ibGetTextFromUser(
		_("The path under every publication of the base, without a slash at either end (es/desk):"),
		_("Add a web address"), wxEmptyString, this).Strip(wxString::both);
	if (path.IsEmpty())
		return;
	ibProtocolNode args;
	args.SetValue(ibWeb::Kind, ibString(names[kind]));
	args.SetValue(ibWeb::Path, ibString(path));
	if (WebAddressCommand(ibProtocol::ibSchema::ibCommand::Create, args))
		Reload();
}
