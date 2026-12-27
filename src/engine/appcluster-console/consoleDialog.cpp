#include "consoleDialog.h"

#include <algorithm>

#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/weakref.h>

#include "core/localization/dictionary.h"   // _()
#include "core/net/httpServer.h"            // ibIsLoopback
#include "core/net/ports.h"
#include "core/serialize/dataBuilder.h"
#include "deskgui/univ/messageDialog.h"

wxString ibGetKindText(const ibClusterInfo& info, const ibString& kind)
{
	const auto found = std::find_if(info.m_kinds.begin(), info.m_kinds.end(), [&kind](const ibClusterKind& one) { return one.m_kind == kind; });
	return found == info.m_kinds.end() ? wxString(kind)
		: found->m_file ? wxString(ibString::Format(_("%s (file base)"), found->m_name)) : wxString(found->m_name);
}

//*******************************************************************************************
//*                                   What they share                                       *
//*******************************************************************************************

ibConsoleDialog::ibConsoleDialog(wxWindow* parent, const wxString& title) :
	ibDialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
	m_main(new wxBoxSizer(wxVERTICAL)), m_fields(new wxFlexGridSizer(2, FromDIP(wxSize(8, 6))))
{
	m_fields->AddGrowableCol(1);
	m_main->Add(m_fields, 0, wxEXPAND | wxALL, FromDIP(10));
}

ibTextCtrl* ibConsoleDialog::AddText(const wxString& caption, const wxString& value, long style)
{
	ibTextCtrl* const field = new ibTextCtrl(this, wxID_ANY, value, wxDefaultPosition, FromDIP(wxSize(340, -1)), style);
	AddField(caption, field);
	return field;
}

ibTextCtrl* ibConsoleDialog::AddPath(const wxString& caption, const wxString& value, const wxString& wildcard)
{
	ibTextCtrl* const field = AddText(caption, value);
	field->ShowSelectButton();
	field->Bind(wxEVT_CONTROL_BUTTON_SELECT, [this, field, caption, wildcard](wxCommandEvent&) {
		const wxString picked = wildcard.IsEmpty()
			? wxDirSelector(caption, field->GetValue(), wxDD_DEFAULT_STYLE, wxDefaultPosition, this)
			: wxFileSelector(caption, wxEmptyString, field->GetValue(), wxEmptyString, wildcard, wxFD_OPEN | wxFD_FILE_MUST_EXIST, this);
		if (!picked.IsEmpty())
			field->SetValue(picked);
	});
	return field;
}

void ibConsoleDialog::AddField(const wxString& caption, wxWindow* field)
{
	ibStaticText* const text = new ibStaticText(this, wxID_ANY, caption);
	m_fields->Add(text, 0, wxALIGN_CENTER_VERTICAL);
	m_fields->Add(field, 1, wxEXPAND);
	m_rows.emplace_back(text, field);
}

void ibConsoleDialog::ShowField(wxWindow* field, bool show)
{
	for (const auto& [caption, shown] : m_rows)
		if (shown == field) {
			m_fields->Show(caption, show);
			m_fields->Show(field, show);
		}
}

void ibConsoleDialog::AddNote(const wxString& text)
{
	m_note = new ibStaticText(this, wxID_ANY, wxEmptyString);
	m_main->Add(m_note, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));
	SetNote(text);
}

void ibConsoleDialog::SetNote(const wxString& text)
{
	m_noteText = text;
	m_note->SetLabel(text);
	m_note->Wrap(FromDIP(500));
}

void ibConsoleDialog::AddButtons(const wxString& accept, wxWindow* extra)
{
	wxBoxSizer* const buttons = new wxBoxSizer(wxHORIZONTAL);
	if (extra != nullptr) {
		buttons->Add(extra, 0, wxRIGHT, FromDIP(5));
		m_buttons.push_back(extra);
	}
	buttons->AddStretchSpacer();
	ibButton* const ok = new ibButton(this, wxID_OK, accept);
	ok->SetPrimary();
	buttons->Add(ok, 0, wxRIGHT, FromDIP(5));
	buttons->Add(new ibButton(this, wxID_CANCEL, _("Cancel")), 0);
	m_main->AddStretchSpacer();
	m_main->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(10));
	m_buttons.push_back(ok);
	ok->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { OnAccept(); });
	SetSizer(m_main);
}

void ibConsoleDialog::FitFields()
{
	SetMinSize(wxDefaultSize);
	Fit();
	SetMinSize(GetSize());
}

void ibConsoleDialog::SetWaiting(bool waiting)
{
	for (wxWindow* const button : m_buttons)
		button->Enable(!waiting);
	for (const auto& [caption, field] : m_rows)
		field->Enable(!waiting);
}

void ibConsoleDialog::Ask(ibClusterConnection& connection, const char* verb, ibDataNode& message, const wxString& waiting,
	std::function<void()> done)
{
	const wxString note = m_noteText;
	SetWaiting(true);
	SetNote(waiting);   // shorter than what stood there: nothing moves
	// The answer may come once the dialog is closed: a person does not have to wait for it.
	const wxWeakRef<ibConsoleDialog> self(this);
	connection.Ask(verb, message, [self, note, done = std::move(done)](const ibDataNode&, const ibString& error) {
		if (!self)
			return;
		self->SetWaiting(false);
		self->SetNote(note);
		if (error.IsEmpty())
			done();
		else
			self->Refuse(error);
	});
}

void ibConsoleDialog::Refuse(const wxString& why)
{
	ibMessageBox(why, GetTitle(), wxOK | wxICON_WARNING, this);
}

//*******************************************************************************************
//*                                 A cluster of the list                                   *
//*******************************************************************************************

ibDialogCluster::ibDialogCluster(wxWindow* parent, const ibClusterEntry* entry) :
	ibConsoleDialog(parent, entry != nullptr ? _("Cluster") : _("New cluster"))
{
	const ibClusterEntry shown = entry != nullptr ? *entry : ibClusterEntry();
	m_name = AddText(_("Name"), shown.m_name);
	m_local = new ibRadioButton(this, wxID_ANY, _("on this machine, by its server folder"), wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
	AddField(_("The cluster is"), m_local);
	m_remote = new ibRadioButton(this, wxID_ANY, _("anywhere, by its address"));
	AddField(wxEmptyString, m_remote);
	m_folder = AddPath(_("Server folder"), entry != nullptr ? shown.m_folder : ibServerConfig::DefaultFolder());
	m_address = AddText(_("Address"), shown.m_address);
	m_address->SetHint(wxString::Format(wxT("server[:%u]"), static_cast<unsigned>(ibPort::Clients.m_first)));
	m_user = AddText(_("Administrator"), shown.m_user);
	m_password = AddText(_("Password"), wxEmptyString, wxTE_PASSWORD);
	m_trusted = AddPath(_("Trusted certificates"), shown.m_trusted, wxT("PEM (*.pem;*.crt)|*.pem;*.crt"));
	m_trusted->SetHint(_("the system's store"));
	const bool remote = entry != nullptr && !shown.IsLocal();
	m_local->SetValue(!remote);
	m_remote->SetValue(remote);
	AddNote(wxEmptyString);
	AddButtons(_("OK"));

	m_local->Bind(wxEVT_RADIOBUTTON, &ibDialogCluster::OnPlaceChanged, this);
	m_remote->Bind(wxEVT_RADIOBUTTON, &ibDialogCluster::OnPlaceChanged, this);
	UpdatePlace();
	Centre(wxBOTH);
}

void ibDialogCluster::OnPlaceChanged(wxCommandEvent&)
{
	UpdatePlace();
}

void ibDialogCluster::UpdatePlace()
{
	const bool local = m_local->GetValue();
	ShowField(m_folder, local);
	for (ibTextCtrl* const field : { m_address, m_user, m_password, m_trusted })
		ShowField(field, !local);
	SetNote(local
		? wxString(_("Whoever may read the server folder steers its cluster: nothing else is asked."))
		: wxString(_("The cluster lets in its administrators, over TLS. They are added from its own machine first: by this console there, or by appcluster --set-administrator=<name>. The password is not kept.")));
	FitFields();
}

ibClusterEntry ibDialogCluster::GetEntry() const
{
	ibClusterEntry entry;
	entry.m_name = m_name->GetValue().Strip(wxString::both);
	if (m_local->GetValue())
		entry.m_folder = m_folder->GetValue().Strip(wxString::both);
	else {
		entry.m_address = m_address->GetValue().Strip(wxString::both);
		entry.m_user = m_user->GetValue();
		entry.m_trusted = m_trusted->GetValue().Strip(wxString::both);
	}
	if (entry.m_name.IsEmpty())
		entry.m_name = entry.GetPlace();
	return entry;
}

void ibDialogCluster::OnAccept()
{
	const ibClusterEntry entry = GetEntry();
	if (entry.GetPlace().IsEmpty()) {
		Refuse(m_local->GetValue() ? _("The server folder is not named.") : _("The address is not named."));
		return;
	}
	if (!entry.IsLocal()) {
		ibString host, error;
		int port = 0;
		bool secure = false;
		if (!ibParseClusterAddress(entry.m_address, host, port, secure, error)) {
			Refuse(error);
			return;
		}
		if (entry.m_user.IsEmpty()) {
			Refuse(_("A cluster reached by its address lets in its administrators: name one."));
			return;
		}
	}
	EndModal(wxID_OK);
}

//*******************************************************************************************
//*                                   A base of a cluster                                   *
//*******************************************************************************************

ibDialogBase::ibDialogBase(wxWindow* parent, ibClusterConnection& connection, const ibConfiguredInstance* base) :
	ibConsoleDialog(parent, base != nullptr ? _("Base of the cluster") : _("New base of the cluster")),
	m_connection(connection), m_exists(base != nullptr)
{
	const ibConfiguredInstance shown = base != nullptr ? *base : ibConfiguredInstance();
	const std::vector<ibClusterKind>& kinds = connection.GetInfo().m_kinds;

	m_name = AddText(_("Name"), shown.m_name, m_exists ? wxTE_READONLY : 0);
	m_name->SetHint(_("the last part of the base's address"));
	wxArrayString texts;
	for (const ibClusterKind& kind : kinds)
		texts.Add(ibGetKindText(connection.GetInfo(), kind.m_kind));
	m_kind = new ibChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, texts);
	const auto kind = std::find_if(kinds.begin(), kinds.end(), [&shown](const ibClusterKind& one) { return one.m_kind == shown.m_kind; });
	m_kind->SetSelection(kind != kinds.end() ? static_cast<int>(kind - kinds.begin()) : kinds.empty() ? wxNOT_FOUND : 0);
	AddField(_("Kind"), m_kind);

	m_path = AddText(_("Folder"), shown.m_path);
	m_path->SetHint(_("in the server folder, a folder of its own"));
	m_server = AddText(_("Database server"), m_exists ? wxString(shown.m_server) : wxString(wxT("localhost")));
	m_port = AddText(_("Port"), shown.m_port);
	m_port->SetHint(_("the server's usual one"));
	m_database = AddText(_("Database"), shown.m_database);
	m_user = AddText(_("Database user"), m_exists ? wxString(shown.m_user) : wxString(wxT("postgres")));
	m_password = AddText(_("Its password"), wxEmptyString, wxTE_PASSWORD);
	if (!m_exists) {
		m_create = new ibCheckBox(this, wxID_ANY, _("create the base when there is none"));
		m_create->SetValue(true);
		AddField(wxEmptyString, m_create);
	}
	m_processes = new ibSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 1,
		ibPort::Workers.m_count, static_cast<int>(shown.m_processes));
	AddField(_("Servers"), m_processes);
	if (m_exists)
		m_password->SetHint(_("not changed"));
	AddNote(m_exists
		? wxString(_("The cluster opens the base before it keeps the change. Its servers start again then, and the people in it come in anew."))
		: wxString(_("The cluster opens the base before it keeps it.")));
	m_check = new ibButton(this, wxID_ANY, ibGETTEXT_IN_CONTEXT("button", "Check"));
	AddButtons(m_exists ? _("Save") : _("Add"), m_check);

	m_check->Bind(wxEVT_BUTTON, &ibDialogBase::OnCheck, this);
	m_kind->Bind(wxEVT_CHOICE, &ibDialogBase::OnKindChanged, this);
	if (m_create != nullptr)
		m_create->Bind(wxEVT_CHECKBOX, &ibDialogBase::OnKindChanged, this);
	UpdateKind();
	Centre(wxBOTH);
}

const ibClusterKind* ibDialogBase::GetKind() const
{
	const std::vector<ibClusterKind>& kinds = m_connection.GetInfo().m_kinds;
	const int kind = m_kind->GetSelection();
	return kind >= 0 && static_cast<std::size_t>(kind) < kinds.size() ? &kinds[kind] : nullptr;
}

bool ibDialogBase::IsFile() const
{
	const ibClusterKind* const kind = GetKind();
	return kind != nullptr && kind->m_file;
}

void ibDialogBase::OnKindChanged(wxCommandEvent&)
{
	UpdateKind();
}

void ibDialogBase::UpdateKind()
{
	const bool file = IsFile();
	ShowField(m_path, file);
	for (ibTextCtrl* const field : { m_server, m_port, m_database, m_user, m_password })
		ShowField(field, !file);
	// A base that may not be there yet is tried by adding it: a check makes nothing.
	m_check->Show(m_create == nullptr || !m_create->GetValue());
	FitFields();
}

void ibDialogBase::WriteBase(ibDataNode& message) const
{
	ibClusterBaseRequest request;
	request.m_base.m_name = m_name->GetValue().Strip(wxString::both);
	if (const ibClusterKind* const kind = GetKind())
		request.m_base.m_kind = kind->m_kind;
	if (IsFile())
		request.m_base.m_path = m_path->GetValue().Strip(wxString::both);
	else {
		request.m_base.m_server = m_server->GetValue().Strip(wxString::both);
		request.m_base.m_port = m_port->GetValue().Strip(wxString::both);
		request.m_base.m_database = m_database->GetValue().Strip(wxString::both);
		request.m_base.m_user = m_user->GetValue().Strip(wxString::both);
	}
	request.m_base.m_processes = static_cast<unsigned>(m_processes->GetValue());
	// Of a base it knows, a password is said only when it was typed: the cluster keeps the one it has.
	if (!IsFile() && (!m_exists || !m_password->IsEmpty()))
		request.m_password = m_password->GetValue();
	request.m_create = m_create != nullptr && m_create->GetValue();
	ibClusterControl::WriteBase(message, request);
}

void ibDialogBase::OnCheck(wxCommandEvent&)
{
	ibDataNode message;
	WriteBase(message);
	Ask(m_connection, ibClusterControl::CheckBase, message, _("The cluster opens the base..."), [this] {
		ibMessageBox(_("The base opens."), GetTitle(), wxOK | wxICON_INFORMATION, this);
	});
}

void ibDialogBase::OnAccept()
{
	ibDataNode message;
	WriteBase(message);
	Ask(m_connection, m_exists ? ibClusterControl::ChangeBase : ibClusterControl::AddBase, message,
		m_create != nullptr && m_create->GetValue() ? _("The cluster opens the base, and makes it when there is none...")
			: _("The cluster opens the base..."),
		[this] { EndModal(wxID_OK); });
}

//*******************************************************************************************
//*                              An administrator of a cluster                              *
//*******************************************************************************************

ibDialogAdministrator::ibDialogAdministrator(wxWindow* parent, ibClusterConnection& connection, const ibString& name) :
	ibConsoleDialog(parent, name.IsEmpty() ? _("New administrator") : _("Administrator's password")), m_connection(connection)
{
	m_name = AddText(_("Name"), name, name.IsEmpty() ? 0 : wxTE_READONLY);
	m_password = AddText(_("Password"), wxEmptyString, wxTE_PASSWORD);
	m_repeated = AddText(_("Password again"), wxEmptyString, wxTE_PASSWORD);
	AddNote(_("An administrator steers the cluster from another machine, over TLS."));
	AddButtons(_("OK"));
	FitFields();
	Centre(wxBOTH);
}

void ibDialogAdministrator::OnAccept()
{
	if (m_password->GetValue() != m_repeated->GetValue()) {
		Refuse(_("The passwords are not the same."));
		return;
	}
	ibDataNode message;
	message.SetValue(ibClusterControl::User, ibString(m_name->GetValue().Strip(wxString::both)));
	message.SetValue(ibClusterControl::Password, ibString(m_password->GetValue()));
	Ask(m_connection, ibClusterControl::ChangeAdministrator, message, _("The cluster is asked..."), [this] { EndModal(wxID_OK); });
}

//*******************************************************************************************
//*                                Where a cluster listens                                  *
//*******************************************************************************************

ibDialogListener::ibDialogListener(wxWindow* parent, ibClusterConnection& connection) :
	ibConsoleDialog(parent, _("Where the cluster listens")), m_connection(connection)
{
	const ibClusterInfo& info = connection.GetInfo();
	const bool everywhere = info.m_host.IsEmpty(), machine = !everywhere && ibIsLoopback(info.m_host);
	m_machine = new ibRadioButton(this, wxID_ANY, _("this machine alone"), wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
	AddField(_("Clients come from"), m_machine);
	m_everywhere = new ibRadioButton(this, wxID_ANY, _("the network, by every address of the machine"));
	AddField(wxEmptyString, m_everywhere);
	m_one = new ibRadioButton(this, wxID_ANY, _("the network, by one address of it"));
	AddField(wxEmptyString, m_one);
	m_machine->SetValue(machine);
	m_everywhere->SetValue(everywhere);
	m_one->SetValue(!machine && !everywhere);
	m_host = AddText(_("Address"), machine ? wxString() : wxString(info.m_host));
	m_port = new ibSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 1, 65535, info.m_port);
	AddField(_("Port"), m_port);
	AddNote(_("From the network the cluster speaks TLS: backend.conf beside it names the certificate and its key (Certificate, PrivateKey). Everyone connected now is let go and comes in anew."));
	AddButtons(_("OK"));

	for (ibRadioButton* const scope : { m_machine, m_everywhere, m_one })
		scope->Bind(wxEVT_RADIOBUTTON, &ibDialogListener::OnScopeChanged, this);
	m_host->Enable(m_one->GetValue());
	FitFields();
	Centre(wxBOTH);
}

void ibDialogListener::OnScopeChanged(wxCommandEvent&)
{
	m_host->Enable(m_one->GetValue());
}

void ibDialogListener::OnAccept()
{
	const wxString host = m_host->GetValue().Strip(wxString::both);
	if (m_one->GetValue() && host.IsEmpty()) {
		Refuse(_("The address is not named."));
		return;
	}
	ibDataNode message;
	message.SetValue(ibClusterControl::Host, m_machine->GetValue() ? ibString(ibT("127.0.0.1"))
		: m_everywhere->GetValue() ? ibString() : ibString(host));
	message.SetValue(ibClusterControl::Port, static_cast<std::int32_t>(m_port->GetValue()));
	Ask(m_connection, ibClusterControl::ChangeListener, message, _("The cluster is asked..."), [this] { EndModal(wxID_OK); });
}
