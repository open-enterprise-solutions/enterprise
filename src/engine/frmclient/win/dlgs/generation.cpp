#include "generation.h"

#include "frmclient/mainFrame/mainFrame.h"
#include "protocol/protocol.h"
#include "frmclient/win/picture.h"

bool ibDialogGeneration::ShowModal(ibAppMetaId& id)
{
	const int res = ibDialog::ShowModal();
	if (res == wxID_OK) {
		const long lSelectedItem = m_listData->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
		const std::vector<ibProtocolNode> typeCtors = m_request.Children();
		if (lSelectedItem != wxNOT_FOUND && lSelectedItem < static_cast<long>(typeCtors.size())) {
			// Whole — the application's metaId (core/appMetaId.h), more than a row's data holds on a 32-bit build.
			id = typeCtors[lSelectedItem].GetInt(ibProtocol::ibRequest::ibGeneration::Id);
			return true;
		}

	}
	return false;
}

#define ICON_SIZE 16

ibDialogGeneration::ibDialogGeneration(const ibProtocolNode& request) :
	ibDialog(ibFrontendMainFrame::GetFrame(), wxID_ANY, _("Select generation"), wxDefaultPosition, wxSize(315, 300), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
	m_request(request)
{
	ibDialog::SetSizeHints(wxDefaultSize, wxDefaultSize);

	wxBoxSizer* mainSizer = new wxBoxSizer(wxHORIZONTAL);

	m_listData = new ibListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_NO_HEADER | wxLC_SINGLE_SEL | wxLC_LIST);
	m_listData->AppendColumn(wxT("type"), wxLIST_FORMAT_LEFT, 300);
	mainSizer->Add(m_listData, 1, wxALL | wxEXPAND, FromDIP(5));

	// Make an state image list containing small icons
	m_listData->AssignImageList(
		new wxImageList(ICON_SIZE, ICON_SIZE), wxIMAGE_LIST_SMALL
	);

	const std::vector<ibProtocolNode> typeCtors = request.Children();
	ibProtocolPictureReceive(request);   // at once, not a call per type

	for (const ibProtocolNode& typeCtor : typeCtors) {
		wxImageList* imageList = m_listData->GetImageList(wxIMAGE_LIST_SMALL);
		const wxBitmap icon = ibProtocolPicture(typeCtor, ibProtocol::ibRequest::ibGeneration::Picture);
		m_listData->InsertItem(m_listData->GetItemCount(), typeCtor.GetString(ibProtocol::ibRequest::ibGeneration::Caption),
			icon.IsOk() ? imageList->Add(icon) : -1);
	}

	// Connect Events
	m_listData->Connect(wxEVT_COMMAND_LIST_ITEM_SELECTED, wxListEventHandler(ibDialogGeneration::OnListItemSelected), nullptr, this);

	wxBoxSizer* buttonsSizer = new wxBoxSizer(wxVERTICAL);
	m_buttonOk = new ibButton(this, wxID_OK, _("Ok"), wxDefaultPosition, wxDefaultSize, 0);
	buttonsSizer->Add(m_buttonOk, 0, wxALL, FromDIP(5));
	m_buttonCancel = new ibButton(this, wxID_CANCEL, _("Cancel"), wxDefaultPosition, wxDefaultSize, 0);
	buttonsSizer->Add(m_buttonCancel, 0, wxALL, FromDIP(5));

	mainSizer->Add(buttonsSizer, 0, wxEXPAND, FromDIP(5));

	ibDialog::SetSizer(mainSizer);
	ibDialog::Layout();

	const wxBitmap picture = ibProtocolPicture(request, ibProtocol::ibRequest::ibGeneration::Picture);
	if (picture.IsOk()) {
		wxIcon dlg_icon;
		dlg_icon.CopyFromBitmap(picture);
		ibDialog::SetIcon(dlg_icon);
	}

	ibDialog::Centre(wxBOTH);
}

ibDialogGeneration::~ibDialogGeneration()
{
}

void ibDialogGeneration::OnListItemSelected(wxListEvent& event)
{
	EndModal(wxID_OK);
}
