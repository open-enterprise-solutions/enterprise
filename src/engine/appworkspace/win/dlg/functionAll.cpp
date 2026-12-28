#include "functionAll.h"

#include <wx/imaglist.h>
#include <wx/sizer.h>
#include <wx/wupdlock.h>

#include "protocol/protocol.h"   // ibProtocol::ibSchema::ibAllFunctions

#include "frmclient/win/picture.h"

#define ICON_SIZE 16

// The item a tree line opens — the schema's Item.
class ibFunctionItem : public wxTreeItemData {
	long long m_item;
public:
	explicit ibFunctionItem(long long item) : m_item(item) {}
	long long GetItem() const { return m_item; }
};

ibDialogFunctionAll::ibDialogFunctionAll(wxWindow* parent, const ibProtocolNode& shown, Open open,
	wxWindowID id, const wxString& title, const wxPoint& pos, const wxSize& size, long style)
	: ibDialog(parent, id, title, pos, size, style), m_shown(shown), m_open(std::move(open))
{
	this->SetSizeHints(wxDefaultSize, wxDefaultSize);

	wxBoxSizer* bSizer = new wxBoxSizer(wxVERTICAL);
	m_searchCtrl = new ibSearchCtrl(this, wxID_ANY);
	bSizer->Add(m_searchCtrl, 0, wxLEFT | wxTOP | wxRIGHT | wxEXPAND, FromDIP(5));
	m_searchCtrl->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { BuildTree(); });

	m_treeCtrlElements = new ibTreeCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTR_SINGLE | wxTR_HIDE_ROOT | wxTR_TWIST_BUTTONS);
	bSizer->Add(m_treeCtrlElements, 1, wxALL | wxEXPAND, FromDIP(5));

	m_treeCtrlElements->Bind(wxEVT_TREE_ITEM_ACTIVATED, &ibDialogFunctionAll::OnTreeCtrlElementsItemActivated, this);

	m_treeCtrlElements->AssignImageList(
		new wxImageList(ICON_SIZE, ICON_SIZE)
	);

	ibDialog::SetSizer(bSizer);
	ibDialog::Layout();

	ibDialog::Centre(wxBOTH);

	// Every picture the tree names asked for at once — not a call per item drawn.
	ibProtocolPictureReceive(m_shown);
	BuildTree();
	m_searchCtrl->SetFocus();
}

void ibDialogFunctionAll::BuildTree()
{
	const wxWindowUpdateLocker locker(m_treeCtrlElements);
	m_treeCtrlElements->DeleteAllItems();
	wxImageList* imageList = m_treeCtrlElements->GetImageList();
	wxASSERT(imageList);
	imageList->RemoveAll();
	const wxString wanted = m_searchCtrl->GetValue().Trim().Trim(false).Lower();

	// A picture into the tree's list — or none, when it does not read.
	const auto imageOf = [imageList](const wxString& icon) {
		const wxBitmap picture = ibProtocolPicture(icon);
		return picture.IsOk() ? imageList->Add(picture) : -1;
	};

	wxTreeItemId root = m_treeCtrlElements->AddRoot(wxEmptyString);
	for (const ibProtocolNode& group : m_shown.FindChild(ibProtocol::ibSchema::ibAllFunctions::Groups).Children()) {
		std::vector<ibProtocolNode> items = group.Children();
		std::erase_if(items, [&wanted](const ibProtocolNode& item) {
			return !item.GetString(ibProtocol::ibSchema::ibAllFunctions::Title).Lower().Contains(wanted);
		});
		if (items.empty())
			continue;
		const int groupImage = imageOf(group.GetString(ibProtocol::ibSchema::ibAllFunctions::Icon));
		wxTreeItemId groupItem = m_treeCtrlElements->AppendItem(root, group.GetString(ibProtocol::ibSchema::ibAllFunctions::Title), groupImage, groupImage);
		for (const ibProtocolNode& item : items) {
			const int itemImage = imageOf(item.GetString(ibProtocol::ibSchema::ibAllFunctions::Icon));
			m_treeCtrlElements->AppendItem(groupItem, item.GetString(ibProtocol::ibSchema::ibAllFunctions::Title), itemImage, itemImage,
				new ibFunctionItem(item.GetInt(ibProtocol::ibSchema::ibAllFunctions::Item)));
		}
	}

	m_treeCtrlElements->ExpandAll();
}

void ibDialogFunctionAll::OnTreeCtrlElementsItemActivated(wxTreeEvent& event)
{
	const wxTreeItemId& selItem = event.GetItem();
	if (!selItem.IsOk())
		return;

	// Opened — the dialog's work is done. It is modeless, and a modeless dialog's close only hides it: it is destroyed.
	const ibFunctionItem* itemData = dynamic_cast<ibFunctionItem*>(m_treeCtrlElements->GetItemData(selItem));
	if (itemData != nullptr && m_open && m_open(itemData->GetItem())) {
		Destroy();
		return;
	}

	event.Skip();
}
