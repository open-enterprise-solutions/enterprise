#ifndef __checktree_H_INCLUDED__
#define __checktree_H_INCLUDED__

#include "deskgui/univ/ctrl/treeCtrl.h"

#include <set>
#include <map>

#define wxCR_EMPTY_CHECK 0x1600
#define wxCR_SINGLE_CHECK 0x2000
#define wxCR_MULTIPLE_CHECK 0x4000

#include "frmclient/frmclient.h"

class FRMCLIENT_API ibCheckTree : public ibTreeCtrl {
	bool m_singleCheck;
	bool m_allowEmpty;
	std::map<wxTreeItemId, bool> m_checkedItems;
protected:

	// common part of Append/Prepend/InsertItem()
	//
	// pos is the position at which to insert the item or (size_t)-1 to append
	// it to the end
	virtual wxTreeItemId DoInsertItem(const wxTreeItemId& parent,
		size_t pos,
		const wxString& text,
		int image, int selImage,
		wxTreeItemData* data)
	{
		wxTreeItemId id = ibTreeCtrl::DoInsertItem(
			parent,
			pos,
			text,
			image, selImage,
			data
		);
		//ibCheckTree::SetItemState(id, ibCheckTree::UNCHECKED);
		//ibCheckTree::Check(id, false);
		m_checkedItems.insert_or_assign(id, false);
		return id;
	}

	// and this function implements overloaded InsertItem() taking wxTreeItemId
	// (it can't be called InsertItem() as we'd have virtual function hiding
	// problem in derived classes then)
	virtual wxTreeItemId DoInsertAfter(const wxTreeItemId& parent,
		const wxTreeItemId& idPrevious,
		const wxString& text,
		int image = -1, int selImage = -1,
		wxTreeItemData* data = nullptr)
	{
		wxTreeItemId id = ibTreeCtrl::DoInsertAfter(
			parent,
			idPrevious,
			text,
			image, selImage,
			data
		);
		//ibCheckTree::SetItemState(id, ibCheckTree::UNCHECKED);
		//ibCheckTree::Check(id, false);
		m_checkedItems.insert_or_assign(id, false);
		return id;
	}

public:

	int GetItems(wxArrayTreeItemIds& array) const {
		array.Empty();
		for (auto sel : m_checkedItems) {
			array.Add(sel.first);
		}
		return array.Count();
	}

	ibCheckTree(wxWindow* parent, const wxWindowID id,
		const wxPoint& pos, const wxSize& size,
		long style);
	ibCheckTree();
	virtual ~ibCheckTree();

	void Init();

	//methods overriden from base class:
	virtual void SetFocusFromKbd() override;
	virtual void SetItemTextColour(const wxTreeItemId& item, const wxColour& col) override;

	// an item deleted takes its rows in the check bookkeeping with it, its subtree's too
	virtual void Delete(const wxTreeItemId& item) override;
	virtual void DeleteChildren(const wxTreeItemId& item) override;

	virtual void SetWindowStyleFlag(long style) override
	{
		m_singleCheck = (style & wxCR_MULTIPLE_CHECK) != wxCR_MULTIPLE_CHECK;

		if (m_singleCheck) {
			bool firstSel = true;
			for (auto& sel : m_checkedItems) {
				if (sel.second) {
					if (!firstSel) {
						ibCheckTree::SetItemState(sel.first, ibCheckTree::UNCHECKED);
						sel.second = false;
					}
					else {
						ibCheckTree::SelectItem(sel.first);
					}
					firstSel = false;
				}
			}
		}
		// the check bits are the check tree's, as in the constructor: in the tree's style they read as its own
		// (wxCR_SINGLE_CHECK is wxTR_FULL_ROW_HIGHLIGHT)
		ibTreeCtrl::SetWindowStyleFlag(style & ~wxCR_MULTIPLE_CHECK & ~wxCR_SINGLE_CHECK & ~wxCR_EMPTY_CHECK);
	}

	//interaction with the check boxes:
	bool EnableCheckBox(const wxTreeItemId& item, bool enable = true);
	bool DisableCheckBox(const wxTreeItemId& item);
	void Check(const wxTreeItemId& item, bool state = true);
	void Uncheck(const wxTreeItemId& item);
	void MakeCheckable(const wxTreeItemId& item, bool state = false);

	// ⚠ GetSelection IS THE TREE'S — the row selected. It answered the first row checked here, and the tree asks it at
	// idle (ibTreeCtrl::OnInternalIdle): with none checked through Check — an editor sets the boxes' states — it found
	// nothing selected, selected the root and scrolled up to it; every click on a row of the sections' editor jumped
	// to its top (2026-12-08, Max). The editors keep the row selected across a rebuild by it, too.

	// get all the items currently selected, return count of items
	size_t GetSelections(wxArrayTreeItemIds& array) const override {
		array.Empty();
		for (auto sel : m_checkedItems) {
			if (sel.second) {
				array.Add(sel.first);
			}
		}
		return array.Count();
	}

	enum
	{
		UNCHECKED,
		UNCHECKED_MOUSE_OVER,
		UNCHECKED_LEFT_DOWN,
		UNCHECKED_DISABLED,
		CHECKED,
		CHECKED_MOUSE_OVER,
		CHECKED_LEFT_DOWN,
		CHECKED_DISABLED
	};

private:

	inline bool on_check_or_label(int flags);
	inline void unhighlight(const wxTreeItemId& id);
	inline void mohighlight(const wxTreeItemId& id, bool toggle);
	inline void ldhighlight(const wxTreeItemId& id);

	//event handlers
	void On_Tree_Sel_Changed(wxTreeEvent& event);

	void On_Char(wxKeyEvent& event);
	void On_KeyDown(wxKeyEvent& event);
	void On_KeyUp(wxKeyEvent& event);

	void On_Mouse_Enter_Tree(wxMouseEvent& event);
	void On_Mouse_Leave_Tree(wxMouseEvent& event);
	void On_Left_DClick(wxMouseEvent& event);
	void On_Left_Down(wxMouseEvent& event);
	void On_Left_Up(wxMouseEvent& event);
	void On_Mouse_Motion(wxMouseEvent& event);
	void On_Mouse_Wheel(wxMouseEvent& event);

	void On_Tree_Focus_Set(wxFocusEvent& event);
	void On_Tree_Focus_Lost(wxFocusEvent& event);

	//private data:
	std::map<wxTreeItemId, wxColor> m_colors;

	bool mouse_entered_tree_with_left_down;

	wxTreeItemId last_mo;
	wxTreeItemId last_ld;
	wxTreeItemId last_kf;

	// NB: due to an ugly wxMSW hack you _must_ use DECLARE_DYNAMIC_CLASS()
	//     if you want your overloaded OnCompareItems() to be called.
	//     OTOH, if you don't want it you may omit the next line - this will
	//     make default (alphabetical) sorting much faster under wxMSW.
	wxDECLARE_DYNAMIC_CLASS(ibCheckTree);
};

wxDECLARE_EXPORTED_EVENT(FRMCLIENT_API, wxEVT_CHECKTREE_CHOICE, wxTreeEvent);
wxDECLARE_EXPORTED_EVENT(FRMCLIENT_API, wxEVT_CHECKTREE_FOCUS, wxTreeEvent);

#endif // checktree_H_INCLUDED
