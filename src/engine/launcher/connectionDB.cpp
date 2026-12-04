#include "connectionDB.h"

#include <wx/dirdlg.h>   // wxDirSelector — the base's folder, chosen in the system's dialog

#include "core/net/ports.h"                 // ibPort::Clients — the port a cluster's address leaves out
#include "protocol/connectionServer.h"      // the socket a client opens on a cluster's base or a publication
#include "deskgui/univ/messageDialog.h"

void ibDialogConnection::InitConnection(const wxString& strName, const ibListInfo& info)
{
	m_textCtrlName->SetValue(strName);

	switch (info.m_connection) {
	case ibLauncherConnection::Server:
		m_radioServer->SetValue(true);
		break;
	case ibLauncherConnection::Web:
		m_radioWeb->SetValue(true);
		break;
	default:
		m_radioFile->SetValue(true);
		break;
	}
	m_textCtrlFilePath->SetValue(info.m_strFilePath);
	m_textCtrlServer->SetValue(info.m_strServer);
	m_textCtrlDataBase->SetValue(info.m_strDatabase);
	m_textCtrlAddress->SetValue(info.m_strAddress);

	UpdateModeVisibility();
}

ibListInfo ibDialogConnection::GetListInfo() const
{
	ibListInfo info;
	info.m_connection = m_radioServer->GetValue() ? ibLauncherConnection::Server
		: m_radioWeb->GetValue() ? ibLauncherConnection::Web : ibLauncherConnection::File;
	info.m_strFilePath = m_textCtrlFilePath->GetValue();
	// A link copied from the browser's address bar comes with what stood around it.
	info.m_strServer = m_textCtrlServer->GetValue().Strip(wxString::both);
	info.m_strDatabase = m_textCtrlDataBase->GetValue().Strip(wxString::both);
	info.m_strAddress = m_textCtrlAddress->GetValue().Strip(wxString::both);
	return info;
}

void ibDialogConnection::UpdateModeVisibility()
{
	const bool bFile = m_radioFile->GetValue();

	m_sizerFileMode->Show(bFile);
	m_sizerServerMode->Show(m_radioServer->GetValue());
	m_sizerWebMode->Show(m_radioWeb->GetValue());

	m_buttonTestConnection->Show(!bFile);

	Layout();
	Fit();
}

ibDialogConnection::ibDialogConnection(wxWindow* parent, wxWindowID id, const wxString& title, const wxPoint& pos, const wxSize& size, long style) :
	ibDialog(parent, id, title, pos, size, style)
{
	this->SetSizeHints(wxDefaultSize, wxDefaultSize);

	// THE LAYOUT: the window's margin all round; a label and its field to a row, the labels in a column of their own
	// and the fields taking the rest; the connection's kind as a row of choices under the name; the buttons apart at
	// the foot, the primary one last on the right. One gap between rows, one between a label and its field.
	const int edge = FromDIP(20);
	const int rowGap = FromDIP(12);
	const int labelGap = FromDIP(12);

	wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);
	wxFlexGridSizer* fields = new wxFlexGridSizer(2, rowGap, labelGap);
	fields->AddGrowableCol(1, 1);

	const auto addRow = [&](ibStaticText*& label, const wxString& text, ibTextCtrl*& field) {
		label = new ibStaticText(this, wxID_ANY, text);
		field = new ibTextCtrl(this, wxID_ANY, wxEmptyString);
		field->SetMinSize(wxSize(FromDIP(320), -1));
		fields->Add(label, 0, wxALIGN_CENTER_VERTICAL);
		fields->Add(field, 1, wxEXPAND);
	};

	addRow(m_staticTextName, _("Name IB:"), m_textCtrlName);

	// the connection's kind
	ibStaticText* labelMode = new ibStaticText(this, wxID_ANY, _("Connection:"));
	fields->Add(labelMode, 0, wxALIGN_CENTER_VERTICAL);
	wxBoxSizer* sizerMode = new wxBoxSizer(wxHORIZONTAL);
	m_radioFile = new ibRadioButton(this, wxID_ANY, _("File (local database)"), wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
	m_radioServer = new ibRadioButton(this, wxID_ANY, _("Server cluster"));
	m_radioWeb = new ibRadioButton(this, wxID_ANY, _("Web server"));
	m_radioFile->SetValue(true);
	sizerMode->Add(m_radioFile, 0, wxALIGN_CENTER_VERTICAL);
	sizerMode->Add(m_radioServer, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, FromDIP(16));
	sizerMode->Add(m_radioWeb, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, FromDIP(16));
	fields->Add(sizerMode, 0, wxEXPAND);

	m_radioFile->Bind(wxEVT_RADIOBUTTON, &ibDialogConnection::OnModeChanged, this);
	m_radioServer->Bind(wxEVT_RADIOBUTTON, &ibDialogConnection::OnModeChanged, this);
	m_radioWeb->Bind(wxEVT_RADIOBUTTON, &ibDialogConnection::OnModeChanged, this);

	mainSizer->Add(fields, 0, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, edge);

	// The rows of each kind, a grid of their own with the same columns' widths (the labels' column is as wide as the
	// widest label of all - SetLabelWidth below), shown for their kind alone.
	const auto modeGrid = [&]() {
		wxFlexGridSizer* grid = new wxFlexGridSizer(2, rowGap, labelGap);
		grid->AddGrowableCol(1, 1);
		return grid;
	};
	const auto addModeRow = [&](wxFlexGridSizer* grid, ibStaticText*& label, const wxString& text, ibTextCtrl*& field) {
		label = new ibStaticText(this, wxID_ANY, text);
		field = new ibTextCtrl(this, wxID_ANY, wxEmptyString);
		grid->Add(label, 0, wxALIGN_CENTER_VERTICAL);
		grid->Add(field, 1, wxEXPAND);
	};

	// File: the base's folder
	wxFlexGridSizer* fileGrid = modeGrid();
	addModeRow(fileGrid, m_staticTextFilePath, _("Database folder:"), m_textCtrlFilePath);
	m_textCtrlFilePath->ShowSelectButton();
	m_sizerFileMode = new wxBoxSizer(wxVERTICAL);
	m_sizerFileMode->AddSpacer(rowGap);
	m_sizerFileMode->Add(fileGrid, 0, wxEXPAND);
	mainSizer->Add(m_sizerFileMode, 0, wxLEFT | wxRIGHT | wxEXPAND, edge);

	// Server: the cluster, server[:port] - the port left out, the cluster's own - and the base's name in it
	wxFlexGridSizer* serverGrid = modeGrid();
	addModeRow(serverGrid, m_staticTextServer, _("Server:"), m_textCtrlServer);
	m_textCtrlServer->SetHint(wxString::Format(wxT("localhost[:%u]"), static_cast<unsigned>(ibPort::Clients.m_first)));
	addModeRow(serverGrid, m_staticTextDataBase, _("Base:"), m_textCtrlDataBase);
	m_sizerServerMode = new wxBoxSizer(wxVERTICAL);
	m_sizerServerMode->AddSpacer(rowGap);
	m_sizerServerMode->Add(serverGrid, 0, wxEXPAND);
	mainSizer->Add(m_sizerServerMode, 0, wxLEFT | wxRIGHT | wxEXPAND, edge);

	// Web: the publication's link, as the browser's address bar shows it
	wxFlexGridSizer* webGrid = modeGrid();
	addModeRow(webGrid, m_staticTextAddress, _("Address:"), m_textCtrlAddress);
	m_textCtrlAddress->SetHint(wxT("https://server/<base>/"));
	m_sizerWebMode = new wxBoxSizer(wxVERTICAL);
	m_sizerWebMode->AddSpacer(rowGap);
	m_sizerWebMode->Add(webGrid, 0, wxEXPAND);
	mainSizer->Add(m_sizerWebMode, 0, wxLEFT | wxRIGHT | wxEXPAND, edge);

	// the labels' column one width in all four grids: the widest label's
	ibStaticText* const labels[] = { m_staticTextName, labelMode, m_staticTextFilePath, m_staticTextServer,
		m_staticTextDataBase, m_staticTextAddress };
	int labelWidth = 0;
	for (ibStaticText* label : labels)
		labelWidth = wxMax(labelWidth, label->GetBestSize().x);
	for (ibStaticText* label : labels)
		label->SetMinSize(wxSize(labelWidth, -1));

	// THE BUTTONS: Test connection on the left (a server's or a publication's), Cancel and the primary Save on the
	// right. Cancel is wxID_CANCEL - the dialog's Esc and its title bar's x click it (ibDialog::SendCloseButtonClickEvent).
	wxBoxSizer* bSizerButton = new wxBoxSizer(wxHORIZONTAL);
	m_buttonTestConnection = new ibButton(this, wxID_ANY, _("Test connection"));
	bSizerButton->Add(m_buttonTestConnection, 0, wxALIGN_CENTER_VERTICAL);
	bSizerButton->AddStretchSpacer(1);
	ibButton* buttonCancel = new ibButton(this, wxID_CANCEL, _("Cancel"));
	bSizerButton->Add(buttonCancel, 0, wxALIGN_CENTER_VERTICAL);

	// The primary action — the theme's accent (the kit's ibButton::SetPrimary), not a colour of its own.
	m_buttonSaveConnection = new ibButton(this, wxID_ANY, _("Save connection"));
	m_buttonSaveConnection->SetPrimary();
	bSizerButton->Add(m_buttonSaveConnection, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, FromDIP(10));

	mainSizer->Add(bSizerButton, 0, wxALL | wxEXPAND, edge);

	this->SetSizer(mainSizer);

	UpdateModeVisibility();

	this->Centre(wxBOTH);

	// Connect Events
	m_textCtrlFilePath->Bind(wxEVT_CONTROL_BUTTON_SELECT, &ibDialogConnection::FilePathOnButtonClick, this);
	m_buttonTestConnection->Bind(wxEVT_BUTTON, &ibDialogConnection::TestConnectionOnButtonClick, this);
	m_buttonSaveConnection->Bind(wxEVT_BUTTON, &ibDialogConnection::SaveConnectionOnButtonClick, this);
}

void ibDialogConnection::OnModeChanged(wxCommandEvent& event)
{
	UpdateModeVisibility();
	event.Skip();
}

void ibDialogConnection::FilePathOnButtonClick(wxCommandEvent& event)
{
	// The kit has no picker: the field's own "..." (ShowSelectButton), and the system's folder dialog.
	const wxString path = wxDirSelector(_("Select database folder"), m_textCtrlFilePath->GetValue(),
		wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST, wxDefaultPosition, this);
	if (!path.IsEmpty())
		m_textCtrlFilePath->SetValue(path);
	event.Skip();
}

void ibDialogConnection::TestConnectionOnButtonClick(wxCommandEvent& event)
{
	// THE CLIENT'S OWN ROAD — the socket it opens on the address (--address), opened and closed again.
	ibProtocolConnectionServer server;
	ibString error;
	if (server.Open(GetListInfo().GetAddress(), ibEmptyString, error))
		ibMessageBox(_("Connected to DB!"), _("Configure connect"), wxOK | wxICON_INFORMATION, this);
	else
		ibMessageBox(error, _("Failed to connect to DB!"), wxOK | wxICON_ERROR, this);

	event.Skip();
}

void ibDialogConnection::SaveConnectionOnButtonClick(wxCommandEvent& event)
{
	if (!m_textCtrlName->IsEmpty()) { EndModal(wxID_OK); }
	event.Skip();
}
