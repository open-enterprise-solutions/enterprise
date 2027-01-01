/////////////////////////////////////////////////////////////////////////////
// Name:        wx/generic/dataview.h
// Purpose:     ibDataViewCtrl generic implementation header
// Author:      Robert Roebling
// Modified By: Bo Yang
// Copyright:   (c) 1998 Robert Roebling
// Licence:     wxWindows licence
/////////////////////////////////////////////////////////////////////////////

#ifndef _DESKGUI_UNIV_DATAVGEN_H_
#define _DESKGUI_UNIV_DATAVGEN_H_

// VENDORED (wxWidgets generic dataview, wxWindows licence). Marked a system header so
// its diagnostics stay out of OUR logs: the classes here are defined inline, so every
// warning reprinted in every TU that includes it -- 160 lines in one CI run, all from
// upstream code we do not correct. Per-file -w does NOT cover this; that flag applies
// to the .cpp being compiled, and these come from the header itself.
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC system_header
#endif

#include <wx/defs.h>
#include <wx/object.h>
#include <wx/compositewin.h>
#include <wx/control.h>
#include <wx/selstore.h>
#include <wx/icon.h>
#include <wx/vector.h>
#include <wx/timer.h>    // the busy indicator's tick
#include <functional>
#include <map>           // the row pictures, by id
#include <memory>        // the alive token + the background-run handles
#include <vector>
#if wxUSE_ACCESSIBILITY
#include <wx/access.h>
#endif // wxUSE_ACCESSIBILITY

#include "deskgui/univ/scrolwin.h"

// Column groups + the (x, band) geometry every painter / hit-test asks for.
#include "deskgui/univ/dataview/datavlayout.h"

class ibDataViewMainWindow;
class ibDataViewHeaderWindow;
class ibDataViewFooterWindow;
// One bootstrap, carried between the three steps it takes (decide → read → apply).
// Defined in datavgen.paged.private.h — the control only names it.
struct ibPagedFetch;

#if wxUSE_ACCESSIBILITY
class DESKGUI_API ibDataViewCtrlAccessible;
#endif // wxUSE_ACCESSIBILITY

// ---------------------------------------------------------
// ibDataViewColumn
// ---------------------------------------------------------

class DESKGUI_API ibDataViewColumn : public ibDataViewColumnBase
{
	class ibDataViewFooterColumn : public wxSettableHeaderColumn
	{
	public:
		// ctors and dtor
		ibDataViewFooterColumn(ibDataViewColumn* owner)
			: m_owner(owner)
		{
			Init();
		}

		// implement base class pure virtuals
		virtual void SetTitle(const wxString& title) wxOVERRIDE
		{
			m_title = title;
			m_owner->UpdateWidth();
		}

		virtual wxString GetTitle() const wxOVERRIDE { return m_title; }

		virtual void SetBitmap(const wxBitmapBundle& bitmap) wxOVERRIDE { m_bitmap = bitmap; }
		wxBitmap GetBitmap() const wxOVERRIDE { wxFAIL_MSG("unreachable"); return wxNullBitmap; }
		wxBitmapBundle GetBitmapBundle() const wxOVERRIDE { return m_bitmap; }

		virtual void SetWidth(int width) wxOVERRIDE { m_owner->SetWidth(width); }
		virtual int GetWidth() const wxOVERRIDE { return m_owner->GetWidth(); }

		virtual void SetMinWidth(int minWidth) wxOVERRIDE { m_owner->SetMinWidth(minWidth); }
		virtual int GetMinWidth() const wxOVERRIDE { return m_owner->GetMinWidth(); }

		virtual void SetAlignment(wxAlignment align) wxOVERRIDE
		{
			m_align = align;
			m_owner->UpdateDisplay();
		}

		virtual wxAlignment GetAlignment() const wxOVERRIDE { return m_align; }

		virtual void SetFlags(int flags) wxOVERRIDE {}
		virtual int GetFlags() const wxOVERRIDE { return m_owner->GetFlags(); }

		virtual bool IsSortKey() const wxOVERRIDE { return false; }
		virtual void UnsetAsSortKey() wxOVERRIDE {}

		virtual void SetSortOrder(bool ascending) wxOVERRIDE {}
		virtual bool IsSortOrderAscending() const wxOVERRIDE { return false; }

	private:

		// common part of all ctors
		void Init()
		{
			m_align = wxAlignment::wxALIGN_LEFT;
		}

		ibDataViewColumn* m_owner;

		wxString m_title;
		wxBitmapBundle m_bitmap;
		wxAlignment m_align;
	};

public:

	ibDataViewColumn(const wxString& title,
		ibDataViewRenderer* renderer,
		ibModelId model_column,
		int width = ibDVC_DEFAULT_WIDTH,
		wxAlignment align = wxALIGN_CENTER,
		int flags = wxDATAVIEW_COL_RESIZABLE)
		: ibDataViewColumnBase(renderer, model_column),
		m_title(title), m_footer_column(this)
	{
		Init(width, align, flags);
	}

	ibDataViewColumn(const wxBitmapBundle& bitmap,
		ibDataViewRenderer* renderer,
		ibModelId model_column,
		int width = ibDVC_DEFAULT_WIDTH,
		wxAlignment align = wxALIGN_CENTER,
		int flags = wxDATAVIEW_COL_RESIZABLE)
		: ibDataViewColumnBase(bitmap, renderer, model_column), m_footer_column(this)
	{
		Init(width, align, flags);
	}

	// footer column data
	const wxSettableHeaderColumn& GetFooterColumn() const { return m_footer_column; }

	// implement wxHeaderColumnBase methods
	virtual void SetTitle(const wxString& title) wxOVERRIDE
	{
		m_title = title;
		UpdateWidth();
	}

	virtual wxString GetTitle() const wxOVERRIDE
	{
		return m_title;
	}

	// SEAM vs wx: the width ASKED for, as a drag's (WXOnResize) - what it is shown at is the fit's (UpdateColumnSizes).
	// wx wrote it into the width shown: the columns stood at their raw widths until the next fit, and a server's answer
	// laying each column's width on again (a sort) made a stretched table jump (Max, 2026-11-10). The same width asked
	// again changes nothing.
	virtual void SetWidth(int width) wxOVERRIDE
	{
		if (width != m_manuallySetWidth)
			WXOnResize(width);
	}
	virtual int GetWidth() const wxOVERRIDE;

	virtual void SetMinWidth(int minWidth) wxOVERRIDE
	{
		m_minWidth = minWidth;
		UpdateWidth();
	}
	virtual int GetMinWidth() const wxOVERRIDE
	{
		return m_minWidth;
	}

	virtual void SetAlignment(wxAlignment align) wxOVERRIDE
	{
		m_align = align;
		UpdateDisplay();
	}
	virtual wxAlignment GetAlignment() const wxOVERRIDE
	{
		return m_align;
	}

	virtual void SetFlags(int flags) wxOVERRIDE
	{
		m_flags = flags;
		UpdateDisplay();
	}
	virtual int GetFlags() const wxOVERRIDE
	{
		return m_flags;
	}

	virtual bool IsSortKey() const wxOVERRIDE
	{
		return m_sort;
	}

	virtual void UnsetAsSortKey() wxOVERRIDE;

	virtual void SetSortOrder(bool ascending) wxOVERRIDE;

	virtual bool IsSortOrderAscending() const wxOVERRIDE
	{
		return m_sortAscending;
	}

	virtual void SetBitmap(const wxBitmapBundle& bitmap) wxOVERRIDE
	{
		ibDataViewColumnBase::SetBitmap(bitmap);
		UpdateWidth();
	}

	// Set when a group takes this column in (GetParent / GetOwner are on the base).
	// A PLAIN SETTER: the group announces the change once it is complete — see the
	// definition for why announcing it from here was a notification ahead of the fact.
	void SetParent(ibDataViewColumnGroup* group);


	// implement footer methods
	void SetFooterTitle(const wxString& title) { m_footer_column.SetTitle(title); }
	wxString GetFooterTitle() const { return m_footer_column.GetTitle(); }

	void SetFooterBitmap(const wxBitmapBundle& bitmap) { m_footer_column.SetBitmap(bitmap); }
	wxBitmap GetFooterBitmap() const { return m_footer_column.GetBitmap(); }
	wxBitmapBundle GetFooterBitmapBundle() const { return m_footer_column.GetBitmapBundle(); }

	// The colour its title is drawn in, in the header; not Ok (the default) - the header's own.
	void SetTitleColour(const wxColour& colour)
	{
		if (colour == m_titleColour)
			return;
		m_titleColour = colour;
		UpdateDisplay();
	}
	const wxColour& GetTitleColour() const { return m_titleColour; }

	void SetFooterAlignment(wxAlignment align) { m_footer_column.SetAlignment(align); }
	wxAlignment GetFooterAlignment() const { return m_footer_column.GetAlignment(); }

	// This method is internal: the width asked for by the user's drag, and by SetWidth.
	void WXOnResize(int width);

	// THE WIDTH AS ASKED FOR, RECORDED QUIETLY. Same effect as WXOnResize minus the
	// announcement: an interactive drag rewrites SEVERAL columns at once (a range and its
	// neighbour, stacks included) and the control re-derives the display once, at the end,
	// instead of once per column with half-applied widths in between.
	void WXSetSpecifiedWidth(int width) { m_width = m_manuallySetWidth = width; }

	// THE WIDTH IT IS SHOWN AT — the automatic fit's own result, and nothing else: it does
	// not touch what the column ASKS for, and it says nothing to the control. The fit sets
	// all the columns and then announces ONCE. Announcing per column ran the layout rebuild
	// and a header repaint thirteen times per mouse-move, over half-applied widths — the
	// header filled with leftover dividers and the drag crawled.
	void WXSetShownWidth(int width) { m_width = width; }

	virtual int WXGetSpecifiedWidth() const wxOVERRIDE;

	// ---- THE WIDTH ITS CONTENTS WANT ----------------------------------------
	//
	// Measured by the control (it has the rows), cached HERE — on the column being
	// measured. It used to be an array in the control, one entry per column POSITION,
	// which had to be resized and re-based every time the column order changed; the
	// cache belongs to the thing it describes, and then no order can invalidate it.
	// 0 = not measured yet; `dirty` = the header still shows the old width.
	int WXBestWidth() const { return m_bestWidth; }
	void WXSetBestWidth(int width) const { m_bestWidth = width; }
	bool WXIsBestWidthDirty() const { return m_bestWidthDirty; }
	void WXSetBestWidthDirty(bool dirty = true) { m_bestWidthDirty = dirty; if (dirty) m_bestWidth = 0; }

private:
	// common part of all ctors
	void Init(int width, wxAlignment align, int flags);

	// These methods forward to ibDataViewCtrl::OnColumnChange() and
	// OnColumnWidthChange() respectively, i.e. the latter is stronger than the
	// former.
	void UpdateDisplay();
	void UpdateWidth();

	// Return the effective value corresponding to the given width, handling
	// its negative values such as wxCOL_WIDTH_DEFAULT.
	int DoGetEffectiveWidth(int width) const;

	wxString m_title;
	int m_width,
		m_manuallySetWidth,
		m_minWidth;
	// Measured lazily by a const getter, hence mutable — see WXBestWidth.
	mutable int m_bestWidth = 0;
	bool m_bestWidthDirty = true;
	wxAlignment m_align;

	int m_flags;
	bool m_sort,
		m_sortAscending;

	ibDataViewFooterColumn m_footer_column;
	wxColour m_titleColour;

	friend class ibDataViewHeaderWindowBase;
	friend class ibDataViewHeaderWindow;
	friend class ibDataViewHeaderWindowMSW;
};

// NB: this used to be an anonymous namespace, but anonymous namespaces in
// HEADERS produce per-translation-unit types — each .cpp that includes
// the header sees its own WalkFlags / SortOrder, with different mangled
// names.  When `ibDataViewCtrl::GetRowByItem(item, WalkFlags)` is defined
// in one .cpp and called from another (datavgen.cpp ↔ datavgen.paged.cpp),
// the linker can't match.  Switched to a named namespace 2026-05-08 — types
// have external linkage, every TU sees the same symbol.
namespace ibDataViewInternal
{
	// Flags for Walker() function defined below.
	enum WalkFlags
	{
		Walk_All,               // Visit all items.
		Walk_ExpandedOnly       // Visit only expanded items.
	};

	// The column is either the index of the column to be used for sorting or one
	// of the special values in this enum:
	enum
	{
		// Don't sort at all.
		SortColumn_None = -2,

		// Sort using the model default sort order.
		SortColumn_Default = -1
	};

	// A class storing the definition of sort order used, as a column index and
	// sort direction by this column.
	//
	// Notice that the sort order may be invalid, meaning that items shouldn't be
	// sorted.
	class SortOrder
	{
	public:
		explicit SortOrder(ibModelId column = SortColumn_None, bool ascending = true)
			: m_column(column),
			m_ascending(ascending)
		{
		}

		// Default copy ctor, assignment operator and dtor are all OK.

		bool IsNone() const { return m_column == SortColumn_None; }

		bool UsesColumn() const { return m_column >= 0; }

		ibModelId GetColumn() const { return m_column; }
		bool IsAscending() const { return m_ascending; }

		bool operator==(const SortOrder& other) const
		{
			return m_column == other.m_column && m_ascending == other.m_ascending;
		}

	private:
		ibModelId m_column;
		bool m_ascending;
	};

} // namespace ibDataViewInternal

using ibDataViewInternal::WalkFlags;
using ibDataViewInternal::Walk_All;
using ibDataViewInternal::Walk_ExpandedOnly;
using ibDataViewInternal::SortColumn_None;
using ibDataViewInternal::SortColumn_Default;
using ibDataViewInternal::SortOrder;

// ----------------------------------------------------------------------------
// ibDataViewTreeNodeViewMode
// ----------------------------------------------------------------------------

enum ibDataViewTreeNodeViewMode
{
	ibDataViewCell,
	ibDataViewHierarchy,
};

//-----------------------------------------------------------------------------
// ibDataViewTreeNode
//-----------------------------------------------------------------------------

class DESKGUI_API ibDataViewCtrl;
class ibDataViewTreeNode;

typedef wxVector<ibDataViewTreeNode*> ibDataViewTreeNodes;

// Note: this class is not used at all for virtual list models, so all code
// using it, i.e. any functions taking or returning objects of this type,
// including ibDataViewCtrl::m_root, can only be called after checking
// that we're using a non-"virtual list" model.

class ibDataViewTreeNode
{
public:

	ibDataViewTreeNode(ibDataViewTreeNode* parent, const ibDataViewItem& item)
		: m_parent(parent),
		m_item(item),
		m_viewMode(ibDataViewCell), m_branchData(NULL)
	{
	}

	ibDataViewTreeNode(ibDataViewTreeNode* parent, const ibDataViewItem& item, ibDataViewTreeNodeViewMode nodeType)
		: m_parent(parent),
		m_item(item),
		m_viewMode(nodeType), m_branchData(NULL)
	{
	}

	~ibDataViewTreeNode()
	{
		if (m_branchData)
		{
			ibDataViewTreeNodes& nodes = m_branchData->children;
			for (ibDataViewTreeNodes::iterator i = nodes.begin();
				i != nodes.end();
				++i)
			{
				delete* i;
			}

			delete m_branchData;
		}
	}

	ibDataViewTreeNodeViewMode GetViewMode() const
	{
		return m_viewMode;
	}

	static ibDataViewTreeNode* CreateRootNode()
	{
		ibDataViewTreeNode* n = new ibDataViewTreeNode(NULL, ibDataViewItem());
		n->m_branchData = new BranchNodeData;
		n->m_branchData->open = true;
		return n;
	}

	ibDataViewTreeNode* GetParent() const { return m_parent; }

	const ibDataViewTreeNodes& GetChildNodes() const
	{
		return m_branchData->children;
	}

	void InsertChild(ibDataViewCtrl* window,
		ibDataViewTreeNode* node, unsigned index);

	void RemoveChild(unsigned index)
	{
		wxCHECK_RET(m_branchData != NULL, "leaf node doesn't have children");
		m_branchData->RemoveChild(index);
	}

	// returns position of child node for given item in children list or wxNOT_FOUND
	int FindChildByItem(const ibDataViewItem& item) const
	{
		if (!m_branchData)
			return wxNOT_FOUND;

		// Pointer-identity match: operator== dispatches to
		// ibDataViewObject::IsEqualTo (value-based), which over
		// fresh / default-valued rows returns true for unrelated
		// instances.  Tree-walker and InsertChild path need actual
		// instance identity here.
		const ibDataViewTreeNodes& nodes = m_branchData->children;
		const int len = nodes.size();
		for (int i = 0; i < len; i++)
		{
			if (nodes[i]->m_item.GetId() == item.GetId())
				return i;
		}
		return wxNOT_FOUND;
	}

	const ibDataViewItem& GetItem() const { return m_item; }
	void SetItem(const ibDataViewItem& item) { m_item = item; }

	int GetIndentLevel() const
	{
		int ret = 0;
		const ibDataViewTreeNode* node = this;
		while (node->GetParent()->GetParent() != NULL)
		{
			node = node->GetParent();
			ret++;
		}
		return ret;
	}

	bool IsOpen() const
	{
		return m_branchData && m_branchData->open;
	}

	void ToggleOpen(ibDataViewCtrl* window)
	{
		// We do not allow the (invisible) root node to be collapsed because
		// there is no way to expand it again.
		if (!m_parent)
			return;

		wxCHECK_RET(m_branchData != NULL, "can't open leaf node");

		int sum = 0;

		const ibDataViewTreeNodes& nodes = m_branchData->children;
		const int len = nodes.size();
		for (int i = 0; i < len; i++)
			sum += 1 + nodes[i]->GetSubTreeCount();

		if (m_branchData->open)
		{
			ChangeSubTreeCount(-sum);
			m_branchData->open = !m_branchData->open;
		}
		else
		{
			m_branchData->open = !m_branchData->open;
			ChangeSubTreeCount(+sum);
			// Sort the children if needed
			Resort(window);
		}
	}

	// "HasChildren" property corresponds to model's IsContainer(). Note that it may be true
	// even if GetChildNodes() is empty; see below.
	bool HasChildren() const
	{
		return m_branchData != NULL;
	}

	void SetHasChildren(bool has)
	{
		// The invisible root item always has children, so ignore any attempts
		// to change this.
		if (!m_parent)
			return;

		if (!has)
		{
			wxDELETE(m_branchData);
		}
		else if (m_branchData == NULL)
		{
			m_branchData = new BranchNodeData;
		}
	}

	// A GROUP OF A PAGED MODEL IS READ A PAGE AT A TIME, as the level is, and says — as the level's flags do
	// (ibDataViewCtrl::m_pagedHasMoreFwd / m_pagedHasMoreBwd) — whether there is more of it past its last child and
	// before its first. Set by the read that filled it and by each portion it gets (DispatchPagedFetch, a group).
	bool HasMoreFwd() const { return m_branchData != NULL && m_branchData->hasMoreFwd; }
	void SetHasMoreFwd(bool more)
	{
		if (m_branchData != NULL)
			m_branchData->hasMoreFwd = more;
	}
	bool HasMoreBwd() const { return m_branchData != NULL && m_branchData->hasMoreBwd; }
	void SetHasMoreBwd(bool more)
	{
		if (m_branchData != NULL)
			m_branchData->hasMoreBwd = more;
	}

	int GetSubTreeCount() const
	{
		return m_branchData ? m_branchData->subTreeCount : 0;
	}

	// Soft-eviction flag: hidden nodes stay in the children list but
	// are skipped by walkers and not counted in subTreeCount.  Used
	// by paged scroll prefetch to keep the loaded window compact
	// without losing already-fetched rows — backward scroll just
	// flips the flag back instead of going to the DB again.
	bool IsHidden() const { return m_hidden; }
	void SetHidden(bool h)
	{
		if (m_hidden == h) return;
		m_hidden = h;
		if (m_parent)
			m_parent->ChangeSubTreeCount(h ? -1 : +1);
	}

	void ChangeSubTreeCount(int num)
	{
		wxASSERT(m_branchData != NULL);

		if (!m_branchData->open)
			return;

		m_branchData->subTreeCount += num;
		wxASSERT(m_branchData->subTreeCount >= 0);

		if (m_parent)
			m_parent->ChangeSubTreeCount(num);
	}

	void Resort(ibDataViewCtrl* window);

	// Should be called after changing the item value to update its position in
	// the control if necessary.
	void PutInSortOrder(ibDataViewCtrl* window)
	{
		if (m_parent)
			m_parent->PutChildInSortOrder(window, this);
	}

private:

	// Called by the child after it has been updated to put it in the right
	// place among its siblings, depending on the sort order.
	//
	// The argument must be non-null, but is passed as a pointer as it's
	// inserted into m_branchData->children.
	void PutChildInSortOrder(ibDataViewCtrl* window,
		ibDataViewTreeNode* childNode);


	ibDataViewTreeNode* m_parent;

	// Set node type 
	ibDataViewTreeNodeViewMode m_viewMode;

	// Corresponding model item.
	ibDataViewItem       m_item;

	// Data specific to non-leaf (branch, inner) nodes. They are kept in a
	// separate struct in order to conserve memory.
	struct BranchNodeData
	{
		BranchNodeData()
			: open(false),
			subTreeCount(0),
			hasMoreFwd(false),
			hasMoreBwd(false)
		{
		}

		void InsertChild(ibDataViewTreeNode* node, unsigned index)
		{
			children.insert(children.begin() + index, node);
		}

		void RemoveChild(unsigned index)
		{
			children.erase(children.begin() + index);
		}

		// Child nodes. Note that this may be empty even if m_hasChildren in
		// case this branch of the tree wasn't expanded and realized yet.
		ibDataViewTreeNodes  children;

		// Order in which children are sorted (possibly none).
		SortOrder            sortOrder;

		// Is the branch node currently open (expanded)?
		bool                 open;

		// Total count of expanded (i.e. visible with the help of some
		// scrolling) items in the subtree, but excluding this node. I.e. it is
		// 0 for leaves and is the number of rows the subtree occupies for
		// branch nodes.
		int                  subTreeCount;

		// Is there more of the group past its last child / before its first (a paged model's — see HasMoreFwd)?
		bool                 hasMoreFwd;
		bool                 hasMoreBwd;
	};

	BranchNodeData* m_branchData;
	bool            m_hidden = false;
};

//-----------------------------------------------------------------------------
// ibDataViewRenameTimer
//-----------------------------------------------------------------------------

class ibDataViewRenameTimer : public wxTimer
{
public:
	ibDataViewRenameTimer(ibDataViewCtrl* owner);
	void Notify() wxOVERRIDE;
private:
	ibDataViewCtrl* m_owner;
};

// ---------------------------------------------------------
// ibDataViewCtrl
// ---------------------------------------------------------

class DESKGUI_API ibDataViewCtrl
	: 
	public wxCompositeWindow<ibDataViewCtrlBase>,
	public ibScrollHelper

{
	friend class ibDataViewMainWindow;
	friend class ibDataViewHeaderWindowBase;
	friend class ibDataViewHeaderWindow;
	friend class ibDataViewHeaderWindowMSW;
	friend class ibDataViewColumn;

	friend class ibDataViewMaxWidthCalculator;

#if wxUSE_ACCESSIBILITY
	friend class ibDataViewCtrlAccessible;
#endif // wxUSE_ACCESSIBILITY

	typedef wxCompositeWindow<ibDataViewCtrlBase> BaseType;

public:
	ibDataViewCtrl() : ibScrollHelper(this)
	{
		Init();
	}

	ibDataViewCtrl(wxWindow* parent, wxWindowID id,
		const wxPoint& pos = wxDefaultPosition,
		const wxSize& size = wxDefaultSize, long style = 0,
		const wxValidator& validator = wxDefaultValidator,
		const wxString& name = wxASCII_STR(ibDataViewCtrlNameStr))
		: ibScrollHelper(this)
	{
		Init();
		Create(parent, id, pos, size, style, validator, name);
	}

	virtual ~ibDataViewCtrl();

	void Init();

	bool Create(wxWindow* parent, wxWindowID id,
		const wxPoint& pos = wxDefaultPosition,
		const wxSize& size = wxDefaultSize, long style = 0,
		const wxValidator& validator = wxDefaultValidator,
		const wxString& name = wxASCII_STR(ibDataViewCtrlNameStr));

	virtual bool AssociateModel(ibDataViewModel* model) wxOVERRIDE;

	// THE COLUMN STORE — and the only thing about columns this control says. Adding,
	// counting, moving and removing are the GROUP's (ibDataViewColumnGroup in dataview.h);
	// the root is handed out and the caller says it to whichever group it meant.
	virtual ibDataViewColumnGroup* GetRootColumnGroup() const wxOVERRIDE { return m_rootGroup; }

	virtual void DoSetExpanderColumn() wxOVERRIDE;
	virtual void DoSetIndent() wxOVERRIDE;

	virtual ibDataViewColumn* GetSortingColumn() const wxOVERRIDE;
	virtual wxVector<ibDataViewColumn*> GetSortingColumns() const wxOVERRIDE;

	virtual ibDataViewItem GetTopItem() const wxOVERRIDE;
	virtual int GetCountPerPage() const wxOVERRIDE;

	virtual int GetSelectedItemsCount() const wxOVERRIDE;
	virtual int GetSelections(ibDataViewItemArray& sel) const wxOVERRIDE;
	virtual void SetSelections(const ibDataViewItemArray& sel) wxOVERRIDE;
	virtual void Select(const ibDataViewItem& item) wxOVERRIDE;
	virtual void Unselect(const ibDataViewItem& item) wxOVERRIDE;
	virtual bool IsSelected(const ibDataViewItem& item) const wxOVERRIDE;

	virtual void SelectAll() wxOVERRIDE;
	virtual void UnselectAll() wxOVERRIDE;

	virtual void SetSelectionMode(ibDataViewSelectionMode selmode) wxOVERRIDE;
	virtual ibDataViewSelectionMode GetSelectionMode() const wxOVERRIDE;

	virtual void SetViewMode(ibDataViewViewMode viewMode) wxOVERRIDE;
	virtual ibDataViewViewMode GetViewMode() const wxOVERRIDE;

	virtual void SetTopParent(const ibDataViewItem& item) wxOVERRIDE;

	virtual void EnsureVisible(const ibDataViewItem& item,
		const ibDataViewColumn* column = NULL) wxOVERRIDE;
	virtual void HitTest(const wxPoint& point, ibDataViewItem& item,
		ibDataViewColumn*& column) const wxOVERRIDE;
	virtual wxRect GetItemRect(const ibDataViewItem& item,
		const ibDataViewColumn* column = NULL) const wxOVERRIDE;

	virtual bool SetRowHeight(int rowHeight) wxOVERRIDE;
	virtual int GetRowHeight() const wxOVERRIDE;
	virtual int GetDefaultRowHeight() const wxOVERRIDE;

	// Its least: a side its form sets, else its frame — no rows' room, which its best has (DoGetBestSize): a window
	// squeezed takes the rows before the frame; asked for the best (ibBestSizeOf), the rows too (datavgen.cpp).
	virtual wxSize GetMinSize() const wxOVERRIDE;

	virtual void Collapse(const ibDataViewItem& item) wxOVERRIDE;
	virtual bool IsExpanded(const ibDataViewItem& item) const wxOVERRIDE;

	virtual void SetFocus() wxOVERRIDE;

	virtual bool SetFont(const wxFont& font) wxOVERRIDE;
	virtual bool SetForegroundColour(const wxColour& colour) wxOVERRIDE;
	virtual bool SetBackgroundColour(const wxColour& colour) wxOVERRIDE;

#if wxUSE_ACCESSIBILITY
	virtual bool Show(bool show = true) wxOVERRIDE;
	virtual void SetName(const wxString& name) wxOVERRIDE;
	virtual bool Reparent(wxWindowBase* newParent) wxOVERRIDE;
#endif // wxUSE_ACCESSIBILITY
	virtual bool Enable(bool enable = true) wxOVERRIDE;

	virtual void ScrollWindow(int dx, int dy, const wxRect* rect) wxOVERRIDE;
	virtual void Refresh(bool eraseb = true, const wxRect* rect = NULL) wxOVERRIDE;

	// this function is called when the current cell highlight must be redrawn
	// and may be overridden by the user
	virtual void DrawTableContent(wxDC& dc, ibDataViewMainWindow* tableWindow);

	// The bitmap of a row's state picture, by its id (ibDataViewModel::GetRowPicture) — none here: a data view has no
	// pictures of its own; the one that shows a server's rows says them (ibTableViewCtrl).
	virtual wxBitmap PictureById(const ibPictureId& picture) const { return wxBitmap(); }

	// Open the List-Settings window (Filter / Sort / Group) for the model. Default
	// returns false; ibTableViewCtrl overrides it to open ibDialogListSettings.
	// (ShowListSettings removed — a control does not carry the settings road; see ibDialogListSettings.)
	virtual bool ShowViewMode() { return false; }

	virtual bool AllowMultiColumnSort(bool allow) wxOVERRIDE;
	virtual bool IsMultiColumnSortAllowed() const wxOVERRIDE { return m_allowMultiColumnSort; }
	virtual void ToggleSortByColumn(int column) wxOVERRIDE;

#if wxUSE_DRAG_AND_DROP
	virtual bool EnableDragSource(const wxDataFormat& format) wxOVERRIDE;
	virtual bool DoEnableDropTarget(const wxVector<wxDataFormat>& formats) wxOVERRIDE;
#endif // wxUSE_DRAG_AND_DROP

	virtual wxBorder GetDefaultBorder() const wxOVERRIDE;

	virtual void EditItem(const ibDataViewItem& item, const ibDataViewColumn* column) wxOVERRIDE;

	virtual bool SetHeaderAttr(const wxItemAttr& attr) wxOVERRIDE;

	virtual bool SetAlternateRowColour(const wxColour& colour) wxOVERRIDE;

	// This method is specific to generic ibDataViewCtrl implementation and
	// should not be used in portable code.
	wxColour GetAlternateRowColour() const { return m_alternateRowColour; }

	// The returned pointer is null if the control has wxDV_NO_HEADER style.
	//
	// This method is only available in the generic versions.
	ibHeaderGenericCtrl* GenericGetHeader() const;

	bool FreezeTo(int row, int col);
	bool IsFrozen() const;

	void SetHeaderHeight(int point);
	int GetHeaderHeight() const;
	void SetFooterHeight(int point);
	int GetFooterHeight() const;

	void ShowHeaderWindow(bool e);
	void ShowFooterWindow(bool e);

	ibDataViewMainWindow* CellToDataViewWindow(const ibDataViewItem& item, const ibDataViewColumn* column) const;

	void    GetDataViewWindowOffset(const ibDataViewMainWindow* tableWindow, int& x, int& y) const;
	wxPoint GetDataViewWindowOffset(const ibDataViewMainWindow* tableWindow) const;

	ibDataViewMainWindow* DevicePosToDataViewWindow(wxPoint pos) const;
	ibDataViewMainWindow* DevicePosToDataViewWindow(int x, int y) const;

	// A rows window's point to the table's (Unscrolled) and back (Scrolled): the window's offset and its scroll, both.
	void    CalcDataViewWindowUnscrolledPosition(int x, int y, int* xx, int* yy,
		const ibDataViewMainWindow* tableWindow) const;
	wxPoint CalcDataViewWindowUnscrolledPosition(const wxPoint& pt,
		const ibDataViewMainWindow* tableWindow) const;

	void    CalcDataViewWindowScrolledPosition(int x, int y, int* xx, int* yy,
		const ibDataViewMainWindow* tableWindow) const;
	wxPoint CalcDataViewWindowScrolledPosition(const wxPoint& pt,
		const ibDataViewMainWindow* tableWindow) const;

protected:

	void CalcWindowSizes();

	void ProcessTableCharEvent(
		wxKeyEvent& event,
		ibDataViewMainWindow* tableWin);

	void ProcessTableCharHookEvent(
		wxKeyEvent& event,
		ibDataViewMainWindow* tableWin);

	void ProcessTableCharLeftKeyEvent(wxKeyEvent& event);
	void ProcessTableCharRightKeyEvent(wxKeyEvent& event);

	void ProcessTableMouseEvent(
		wxMouseEvent& event,
		ibDataViewMainWindow* tableWin);

	void EnsureVisibleRowCol(int row, int column);

	// Notice that row here may be invalid (i.e. >= GetRowCount()), this is not
	// an error and this function simply returns an invalid item in this case.
	ibDataViewItem GetItemByRow(unsigned int row) const;
	int GetRowByItem(const ibDataViewItem& item,
		WalkFlags flags = Walk_All) const;

	// Mark the column as being used or not for sorting.
	void UseColumnForSorting(int idx);
	void DontUseColumnForSorting(int idx);

	// Return true if the given column is sorted
	bool IsColumnSorted(int idx) const;

	// Reset all columns currently used for sorting. PUBLIC: the OES tablebox (ibValueModelTableBox::OnColumnClick)
	// clears the header arrows before setting the clicked column's, committing the sort straight on the composer.
public:
	void ResetAllSortColumns();
protected:

	void OnDPIChanged(wxDPIChangedEvent& event);

	// Scroll-driven prefetch: control owns the decision (margin
	// trigger + batch size); model just gives a portion on request.
	// Backend stays a stateless fetch service.
	void OnScrollEvent(wxScrollWinEvent& event);
	// OnIdleEvent removed — body collapsed into OnInternalIdle for a
	// single idle entry point.

	// THE FIRST PAGE is a Reset portion through the one dispatcher below — the same
	// door the scrolled portions use, with the direction in the request. Kept as a
	// name because that is what the idle pass and the drill paths ask for.
	//
	// It DISPATCHES; the answer comes back on this thread and lands in
	// OnPagedFetchResetComplete, which does the wipe, the rebuild and the scroll in one
	// frozen transaction. The OLD rows stay on screen meanwhile, with the busy badge
	// over them: nothing is destroyed until there is something to put in its place.
	void PagedBootstrap() { DispatchPagedFetch(ibFetchDirection::Reset, 0); }
	void OnPagedFetchResetComplete(ibPagedFetch& req);

	// (SyncColumnArrowsFromModel removed — header arrows are set on the front per column: the tablebox sets the
	//  clicked column's arrow in OnColumnClick and re-reads the composer's active sort on column rebuild.)
public:
	// Hierarchical drill context (control-owned, model-stateless).
	// Empty in List / Tree mode; non-empty when the user has drilled
	// into a folder via SetTopParent.
	ibDataViewItem GetDrillHierarchyItem() const {
		// Front of the chain (the deepest folder we're currently inside);
		// empty in List / Tree mode.
		return m_topParentChain.IsEmpty() ? ibDataViewItem() : m_topParentChain[0];
	}

	// Parent item passed to the model on fetch dispatch.  Three cases:
	//   * Hierarchical drill — front of m_topParentChain (the folder
	//     the user is currently inside).
	//   * List view of a hierarchical model — empty item: a List view
	//     never groups, so the composer ignores the parent and walks
	//     the whole table flat.
	//   * Otherwise (Tree, or non-hierarchical model) — empty item:
	//     model returns top-level rows.
	ibDataViewItem GetEffectiveFetchParent() const;

	// Internal entry: fires from Cleared() (BeforeReset/AfterReset notifier
	// path) and from SetTopParent on drill changes.  preferSelection is
	// stamped into m_pagedRestoreSelection so PagedBootstrap can match the
	// freshly-fetched row via ibDataViewObject::IsEqualTo and restore
	// focus.  Public-but-internal: do NOT call with a non-default
	// preferSelection from outside the ctrl until the post-Save focus path
	// teardown AV (latent in ibDocChildFrameAny m_childView/m_childDocument)
	// is closed.
	void SchedulePagedRefresh(const ibDataViewItem& preferSelection = ibDataViewItem());

	// Stamp m_pagedRestoreSelection (and m_pagedRestoreFocus) without
	// scheduling a new refresh.  Used by external selection coordinators
	// (TableBox.ApplyCurrentLine) when a restore-target is resolved
	// AFTER PagedRefresh ran but BEFORE PagedBootstrap fires — bootstrap
	// uses the value via ibDataViewObject::IsEqualTo to match against
	// the freshly-fetched batch.  Going through SchedulePagedRefresh
	// instead would start another wipe cycle which is visible flicker.
	void SetPagedRestoreSelection(const ibDataViewItem& item);

private:
	// THE ONE POINT OF DEPARTURE — one request with the DIRECTION in it, one
	// answer. Reset is the first page (and every reload after a sort or a filter);
	// Forward / Backward are what a scroll asks for. Same shape for all three:
	// decide here, hand the work to the model's own fetch door (SubmitFetchAsync —
	// its thread, or a background job for a runtime table), take the answer back on
	// this thread. The direction matters again only at the far end, where the three
	// result handlers say what to do with the portion.
	void DispatchPagedFetch(ibFetchDirection dir, int batch) { DispatchPagedFetch(dir, batch, GetPagedInsertParent()); }
	// …OF THE GROUP whose rows are paged: the level is the one the list stands in (GetPagedInsertParent), any other an
	// open group of the tree, paged as the level is — its edge its first or last child, its flags its own (HasMoreFwd).
	void DispatchPagedFetch(ibFetchDirection dir, int batch, ibDataViewTreeNode* group);
	void PagedFetchForward(int batch)  { DispatchPagedFetch(ibFetchDirection::Forward,  batch); }
	void PagedFetchBackward(int batch) { DispatchPagedFetch(ibFetchDirection::Backward, batch); }
	// UI-thread result processors invoked by CallAfter after the
	// async DB roundtrip completes on the worker.
	void OnPagedFetchForwardComplete(ibDataViewItemArray& items, unsigned int n, int batch);
	void OnPagedFetchBackwardComplete(ibDataViewItemArray& items, unsigned int n, int batch);
	// …a portion of an open group: after its last child, before its first.
	void OnPagedFetchForwardComplete(ibDataViewItemArray& items, unsigned int n, int batch, ibDataViewTreeNode* group);
	void OnPagedFetchBackwardComplete(ibDataViewItemArray& items, unsigned int n, int batch, ibDataViewTreeNode* group);
	// Wipe loaded window and queue a fresh GetFirstFetch on next idle.
	// Used as the universal "model said something changed" handler
	// (ItemInserted / ItemDeleted / DoItemChanged in paged mode).
	void PagedRefresh(const ibDataViewItem& preferSelection = ibDataViewItem());
	// 3-state thumb position derived from has-more flags + viewport
	// position inside the loaded buffer.  Computed on demand so no
	// state-machine maintenance is needed.
	enum class ibPagedThumb { Top, Middle, Bottom };
	// Lying scrollbar: thumb has 3 fixed positions driven by has-more
	// flags only.  Applied at every ibScrollHelper update path so its
	// real-virtual-size values cannot leak through to the widget.
	void UpdatePagedScrollbar();
	bool IsPagedScrollbarMode() const;
	ibPagedThumb DerivePagedThumb() const;
	void GetPagedPinRange(long& minRow, long& maxRow) const;
	// Find the deepest crumb under m_root in Hierarchical drill mode.
	// PagedBootstrap builds the tree as m_root → crumb_0 → crumb_1 →
	// ... → [data rows under deepest crumb], so new fetched rows must
	// be inserted under the deepest crumb (not under m_root) to keep
	// the breadcrumb shape consistent.  In List / Tree mode (chain
	// empty) this just returns m_root.
	ibDataViewTreeNode* GetPagedInsertParent() const;

	// ibScrollHelper / wxWindow virtual overrides for paged mode.
	virtual void AdjustScrollbars() wxOVERRIDE;
	virtual void SetScrollPos(int orient, int pos, bool refresh = true) wxOVERRIDE;
	virtual void SetScrollbar(int orient, int pos, int thumbSize, int range,
		bool refresh = true) wxOVERRIDE;

public:     // utility functions not part of the API

	// the width the CONTENTS of a column want (cached on the column itself)
	unsigned int GetBestColumnWidth(ibDataViewColumn* column) const;

	// MOVE A COLUMN TO `holder`, AT `at` — what a header drag ends in. The header decides
	// the holder (it has the drop point; see ibDataViewHeaderWindow::EndReordering), this
	// moves the member and announces it, and the form mirrors the move by asking the
	// column which group it is in now.
	void WXMoveColumn(ibDataViewColumn* column, ibDataViewColumnGroup* holder, unsigned int at);

	// update the display after a change to an individual column
	void OnColumnChange(unsigned int idx);

	// update after the column width changes due to interactive resizing
	void OnColumnResized();

	// Re-derive the horizontal scrollbar from the published virtual width (it needs a
	// non-zero scroll rate to exist at all — see the definition).
	void SyncHorizontalScrollbar();

	// The same, ASKED FOR rather than done: served on the next idle, at most once per frame.
	// This is what a drag uses — see OnColumnResized.
	void RequestScrollbarSync();

	// update after the column width changes because of e.g. title or bitmap
	// change, invalidates the column best width and calls OnColumnChange()
	void OnColumnWidthChange(unsigned int idx);

	// update after a change to the number of columns
	void OnColumnsCountChanged();

	// Everything that follows from a fresh set of column widths, said ONCE — the automatic
	// fit sets every width quietly and then calls this (see the definition).
	void WXColumnWidthsApplied();

	wxWindow* GetMainWindow() { return (wxWindow*)m_tableAreaWin; }

	// ---- THE COLUMNS, AS THE PAINTERS SEE THEM ------------------------------
	//
	// wx addresses columns by position, and that position MEANS "the nth column of the
	// tree" — these three are the root group asked, not a list kept here. There is no
	// list kept here: the tree is where columns live, so the order drawn and the order
	// stored cannot drift apart.
	// (There used to be a GetColumnAt beside GetColumn for the DISPLAY position, mapped
	// through the header's own order array. The tree IS the display order now, so the
	// two asked the same question and one of them is gone.)
	unsigned int GetColumnCount() const { return m_rootGroup->GetColumnCount(); }
	ibDataViewColumn* GetColumn(unsigned int pos) const { return m_rootGroup->GetColumn(pos); }
	int GetColumnIndex(const ibDataViewColumn* column) const { return m_rootGroup->GetColumnPosition(column); }

	// Return the index of the column having the given model index.
	int GetModelColumnIndex(ibModelId model_column) const;

	// ---- COLUMN GROUPS (datavlayout.h) --------------------------------------
	//
	// A group is a header that holds columns and carries an orientation. Vertical
	// puts its columns one under another inside one width — the row is drawn as
	// several BANDS (sub-rows) instead of growing sideways, which is what lets a
	// register with twelve dimension columns fit a screen.
	//
	// WHERE each column sits is the groups' own business — see ibDataViewColumnGroup in
	// dataview.h. WHAT the table owns is the same fact: MEMBERSHIP IS OWNERSHIP. Whatever
	// hangs on the root group, at any depth, this control frees when it dies; taking a
	// member OUT hands it back to whoever detached it (which is what the visual host
	// wants — it deletes the object right after). One fact, so there is no second list to
	// disagree with the tree and nothing can be freed twice or not at all.

	// THE TREE CHANGED — a group took a member in, moved it or let it go. Called by the
	// group itself: the caches that are keyed by position (best widths, the geometry) are
	// dropped here, because position means "the nth column of the tree".
	void WXColumnTreeChanged();

	// DETACHES the group (does not free it — whoever detached it does); columns under it,
	// and nested groups, fall back to its holder.
	void RemoveColumnGroup(ibDataViewColumnGroup* group);
	// The groups under one group, freed depth first (its columns are the caller's to
	// place). What the destructor lets go of; ungrouping without freeing is the group's
	// own ClearColumns.
	void FreeGroupsUnder(ibDataViewColumnGroup* group);

	// THE geometry — every painter, hit-test and editor asks this and nothing else,
	// so header, cells and editor line up by construction. Rebuilt on demand.
	const ibDataViewColumnLayout& GetColumnLayout() const;

	// Sub-rows a row is drawn as (1 = the flat grid).
	int GetRowBandCount() const { return GetColumnLayout().GetRowBandCount(); }

	// The rectangle a COLUMN occupies inside the row that starts at `rowTop` and is
	// `lineHeight` tall. false when the column is not laid out (hidden, or under a
	// hidden group).
	// WHICH COLUMN A POINT IN THE ROWS AREA BELONGS TO — the ONE answer, and both the hit
	// test and the click handler ask it. Coordinates are UNSCROLLED table coordinates.
	//
	// It reads the BAND, which is the whole point: columns stacked under a vertical group
	// share an x range, so x alone can only ever name the first of them. Answering by x
	// meant a click could not reach any member of a group but the topmost, and (because
	// summing widths counts a stack once per member) columns to the RIGHT of a stack
	// answered with the wrong column too.
	//
	// nullptr when the point is past the last column or over nothing; callers decide what
	// that means for them.
	ibDataViewColumn* WXColumnAtRowPoint(int x, int y) const;

	bool GetColumnCellRect(const ibDataViewColumn* column,
		int rowTop, int lineHeight, wxRect& rect) const;

	// Drop the cached geometry (a column changed width / visibility / group, or the
	// column set itself changed) and re-apply the row + header heights it decides.
	void InvalidateColumnLayout();

	// A DRAG STARTS HERE, and what it remembers is the widths as they were at that moment.
	//
	// Every mouse-move that follows is measured against THAT, not against the previous move.
	// A move is often a single pixel, and one pixel cannot be shared among twelve columns —
	// whoever came first in the list took it, so a drag of 200px arrived as 200 separate
	// pixels each paid by one column, and the proportion Max asked for never appeared.
	void WXBeginColumnDrag(ibDataViewColumn* column);
	void WXEndColumnDrag();

	// Is a border being dragged right now? While it is, the widths are re-applied on every
	// mouse-move and the SCROLLBAR is left alone: re-deriving it per move drags a whole
	// window-geometry cascade behind it (AdjustScrollbars → size → layout), which is what
	// made the drag feel sticky. It is re-derived once, when the drag ends.
	bool WXIsColumnDragActive() const { return m_dragColumn != nullptr; }

	// Interactive resize: `width` is what the user dragged the border to, ON SCREEN.
	// A column stacked under a vertical group shares its width with the rest of that
	// stack, and the screen width is converted back into an ASKED-FOR width — see the
	// definition, and ibWidthRange below for why the two are not the same number.
	void WXApplyColumnWidth(ibDataViewColumn* column, int width);

	// ---- WIDTHS: ASKED FOR vs ON SCREEN -------------------------------------
	//
	// A column asks for a width; what it gets is that width times the room-to-asking
	// ratio, so a table wider than its columns shows them stretched in proportion
	// rather than with a gap on the right (UpdateColumnSizes). The asked-for widths are
	// never overwritten by that, which is what makes the stretch a VIEW and not a state
	// to keep in step — and what keeps a drag from compounding: writing the stretched
	// width back as the asked-for one made every drag multiply itself.
	//
	// ONE RANGE = ONE WIDTH. A stack of three columns is one range: they are drawn one
	// under another and their edges have to agree.
	struct ibWidthRange {
		std::vector<ibDataViewColumn*> columns;
		int specified = 0;   // the widest thing any of them asked for
		// WHAT THE CONTROL DRAWS BEFORE THE VALUE — in the expander column's range only: the expander's slot (not in a
		// list) and the row's state picture, the widest among the rows on screen (DrawTableContent). The control's own,
		// so it is added to what the column asks for and never stored in it: a column's width is the room for its
		// value, one set in pixels as much as one asked by its type, and the room follows the column when it is moved
		// or hidden.
		int lead = 0;
		// ONE FLOOR: a sliver, enough to keep the column on screen and its border grabbable — of the VALUE, so the
		// expander column's floor stands on its lead.
		//
		// There was a second, higher floor for a while — a column paying for its neighbour
		// could not be squeezed past its own TITLE — because the AUTOMATIC fit used to squeeze
		// too, and it produced unreadable rows on its own. The fit no longer squeezes at all
		// (it stretches or it scrolls), so the only thing that narrows a column now is the
		// user dragging one, and they may narrow the rest as far as they like: a column pared
		// down to a single truncated glyph is a choice, and platforms of this kind allow it.
		int minimum = 0;
	};
	// The ranges, left to right, with what each asks for.
	void CollectWidthRanges(std::vector<ibWidthRange>& out);

	// The room the columns are stretched into: the ROWS area, not this control — the
	// vertical scrollbar and the frozen panes are not theirs to fill. Out-of-line
	// because the rows window is a private type (datavgen.window.private.h).
	int GetTableAreaWidth() const;




	// THE columns that share a width with this one — itself alone in a flat grid, the
	// whole stack (at any depth) when it sits under a vertical group. One description
	// of "who moves together", so an interactive drag and the automatic stretch of the
	// last column cannot disagree about it.
	void ForEachWidthPeer(ibDataViewColumn* column,
		const std::function<void(ibDataViewColumn*)>& apply);

	virtual ibDataViewColumn* GetCurrentColumn() const wxOVERRIDE;
	// …and the column put there by its owner — the cell a search found: focused as the keyboard focuses one
	// (TryAdvanceCurrentColumn), brought into view on the current row.
	void SetCurrentColumn(ibDataViewColumn* column);
	// Edit, Copy — a text field's: the text of the cell the cursor stands on to the clipboard, as its value reads — in
	// either selection mode, a row selected keeping the column it was clicked on (its row's first shown column's when it
	// stands on none yet). The menu's command (wxID_COPY) and Ctrl+C do it.
	void Copy();

	virtual void OnInternalIdle() wxOVERRIDE;

	// ---- "the data is on its way" ------------------------------------------
	//
	// Read off THIS control's own state at idle — the fetch counters it already
	// keeps. The model is not asked and holds no such flag: the control is the
	// one that dispatched the read, so it is the one that knows a read is out,
	// and a second copy of that fact on the model could only ever disagree.
	//
	// Two timings, and both matter. The indicator only APPEARS after a short
	// delay, so a read that answers in 100 ms never flashes one — a spinner that
	// blinks on every keystroke is more irritating than the wait it reports.
	// Once shown it re-paints on a tick, which is also where the animation
	// advances: one timer, two jobs.
	void UpdateBusyIndicator();

	// The arc lives in a WINDOW OF ITS OWN — a small badge centred over the rows,
	// child of the control rather than of the rows area.
	//
	// It used to be painted at the tail of the rows' own OnPaint, which is simpler
	// and was wrong for one reason: `Freeze()` silences a WINDOW, and the rows area
	// is deliberately frozen while the tree is rebuilt. Everything painted inside it
	// went silent with it, so the whole wait showed as a blank rectangle with no way
	// to say anything on it — freeze OR spinner, pick one. A sibling window is
	// frozen by nobody, so both hold: the rebuild stays invisible and the wait does
	// not.
	//
	// Kept small, transparent to the mouse and never focused: the list stays fully
	// usable while it shows.
	void PositionBusyWindow();
	void ShowBusyWindow(bool show);

	// End the blind stretch: recalc, drop the flag, thaw the rows area. Called by
	// the Reset delivery once the new tree stands, and by OnInternalIdle as a
	// watchdog for the delivery that never comes. Idempotent — whoever gets there
	// first ends it.
	void EndBootstrapFreeze();

	// Is a page read out right now? The two counters are incremented at dispatch
	// and decremented when the result lands (or is discarded as stale), so this
	// is true for exactly as long as somebody is waiting.
	bool IsFetchInFlight() const { return m_pagedFetchingFwd > 0 || m_pagedFetchingBwd > 0; }


#if wxUSE_ACCESSIBILITY
	virtual wxAccessible* CreateAccessible() wxOVERRIDE;
#endif // wxUSE_ACCESSIBILITY

private:

	// Implement pure virtual method inherited from wxCompositeWindow.
	virtual wxWindowList GetCompositeWindowParts() const wxOVERRIDE;

	// Its frame and a few rows' room — its rows and its columns scroll (datavgen.cpp).
	virtual wxSize DoGetBestSize() const wxOVERRIDE;

	virtual ibDataViewItem DoGetCurrentItem() const wxOVERRIDE;
	virtual void DoSetCurrentItem(const ibDataViewItem& item) wxOVERRIDE;

	virtual void DoExpand(const ibDataViewItem& item, bool expandChildren) wxOVERRIDE;

	void InvalidateColBestWidths();
	void InvalidateColBestWidth(ibDataViewColumn* column);
	void UpdateColWidths();

	// Frees everything hanging on the root group — MEMBERSHIP IS OWNERSHIP, so this is
	// the whole of what the control owns. Called from the destructor.
	void DoClearColumns();

public:

	// A DESIGN-TIME control can carry columns with NO associated model yet (e.g. a just-dropped tablebox
	// whose columns are added before any data model is bound). Guard the null model so a column-width
	// auto-fit (header separator double-click → GetBestColumnWidth) can't NULL-deref here.
	bool IsList() const { const ibDataViewModel* model = GetModel(); return model != NULL && model->IsListModel(); }
	bool IsVirtualList() const { return m_root == NULL; }

	// notifications from ibDataViewModel
	bool ItemInserted(const ibDataViewItem& parent, const ibDataViewItem& item);
	bool ItemAppended(const ibDataViewItem& parent, const ibDataViewItem& item);
	bool ItemDeleted(const ibDataViewItem& parent, const ibDataViewItem& item);
	bool ItemChanged(const ibDataViewItem& item)
	{
		return DoItemChanged(item, wxNOT_FOUND);
	}

	bool ValueChanged(const ibDataViewItem& item, ibModelId model_column);
	bool Cleared();
	void Resort();

	// Tell the next async PagedRefresh to skip capturing top / selection
	// as restore anchors — used by header sort-column click, where the
	// saved cursor key is built for the OLD ordering and would steer
	// the new SQL into the wrong half of the table.  Cleared by
	// PagedRefresh once consumed.
	void SetPagedSkipRestoreCapture() { m_pagedSkipRestoreCapture = true; }

	void ClearRowHeightCache();

	SortOrder GetSortOrder() const
	{
		// Paged models own their order on the backend (the SQL
		// ORDER BY drives the rows we receive); telling wxDVC to
		// also sort would make ItemInserted / InsertChild route through
		// binary-search insertion and scatter freshly fetched rows
		// across the tree.  Force None so the tree just appends in
		// fetch order.
		if (GetModel() != nullptr && GetModel()->IsPagedModel())
			return SortOrder();

		ibDataViewColumn* const col = GetSortingColumn();
		if (col)
		{
			return SortOrder(col->GetModelColumn(),
				col->IsSortOrderAscending());
		}
		else
		{
			if (GetModel()->HasDefaultCompare())
				return SortOrder(SortColumn_Default);
			else
				return SortOrder();
		}
	}

#if wxUSE_DRAG_AND_DROP
	wxBitmap CreateItemBitmap(unsigned int row, int& indent);

#endif // wxUSE_DRAG_AND_DROP

	// Go to the specified row, i.e. make it current and change or extend the
	// selection extended depending on the modifier keys flags in the keyboard
	// state.
	//
	// The row must be valid.
	void GoToRow(const wxKeyboardState& state, unsigned int row);

	// Go to the item at position delta rows away (delta may be positive or
	// negative) from the current row.
	//
	// If adding delta would result in an invalid item, it's clamped to the
	// valid items range.
	void GoToRelativeRow(const wxKeyboardState& kbdState, int delta);

	void OnRenameTimer();

	void UpdateDisplay();
	void RecalculateDisplay();

	void ScrollTo(int rows, int column);

	unsigned GetCurrentRow() const { return m_currentRow; }
	bool HasCurrentRow() { return m_currentRow != (unsigned int)-1; }
	void ChangeCurrentRow(unsigned int row);
	bool TryAdvanceCurrentColumn(ibDataViewTreeNode* node, wxKeyEvent& event, bool forward);

	void ClearCurrentColumn() { m_currentCol = NULL; }

	bool IsSingleSel() const { return !HasFlag(wxDV_MULTIPLE); }
	bool IsEmpty() { return GetRowCount() == 0; }

	int GetEndOfLastCol() const;

	// Returns the position where the given column starts.
	// The column must be valid.
	int GetColumnStart(int column) const;

	unsigned int GetFirstVisibleRow() const;

	// I change this method to un const because in the tree view,
	// the displaying number of the tree are changing along with the
	// expanding/collapsing of the tree nodes
	unsigned int GetLastVisibleRow();
	unsigned int GetLastFullyVisibleRow();
	unsigned int GetRowCount() const;

	const wxSelectionStore& GetSelections() const { return m_selection; }
	void ClearSelection();
	void Select(const wxArrayInt& aSelections);

	// If a valid row is specified and it was previously selected, it is left
	// selected and the function returns false. Otherwise, i.e. if there is
	// really no selection left in the control, it returns true.
	bool UnselectAllRows(unsigned int except = (unsigned int)-1);

	void SelectRow(unsigned int row, bool on);
	void SelectRows(unsigned int from, unsigned int to);
	// …as Shift picks them out: from the row the picking began at to this one, and no others.
	void ExtendSelection(unsigned int current, unsigned int row);
	void ReverseRowSelection(unsigned int row);
	bool IsRowSelected(unsigned int row) const;
	void SendSelectionChangedEvent(const ibDataViewItem& item);

	void RefreshRow(unsigned int row) { RefreshRows(row, row); }
	void RefreshRows(unsigned int from, unsigned int to);
	void RefreshRowsAfter(unsigned int firstRow);
	// The rows' rectangle, in the table's coordinates (GetLinesRect), refreshed in every rows window at its place there.
	void RefreshLinesRect(const wxRect& rect);

	// returns the colour to be used for drawing the rules
	wxColour GetRuleColour() const;

	wxRect GetLinesRect(unsigned int rowFrom, unsigned int rowTo) const;

	int GetLineStart(unsigned int row) const;  // row * m_lineHeight in fixed mode
	int GetLineHeight(unsigned int row) const; // m_lineHeight in fixed mode
	int GetLineAt(unsigned int y) const;       // y / m_lineHeight in fixed mode
	int QueryAndCacheLineHeight(unsigned int row, ibDataViewItem item) const;

	// SEAM vs wx: the width a tree row gives its expander - the slot of wx's renderers (16 DIP, the canon was laid out
	// against them) with the theme's button centred in it; the theme's expander is the button alone, and taken for the
	// slot it put the plus on the cell's edge
	int GetExpanderWidth() const { return FromDIP(16); }

	// The bitmap of a row's state picture (ibDataViewModel::GetRowPicture), from m_rowPictures; null for 0.
	const wxBitmap& RowPictureBitmap(const ibPictureId& picture);

	ibDataViewTreeNode* GetTreeNodeByRow(unsigned int row) const;

	// Methods for building the mapping tree
	void BuildTree(ibDataViewModel* model);
	void DestroyTree();
	void HitTest(const wxPoint& point, ibDataViewItem& item, ibDataViewColumn*& column);
	
	wxRect GetItemRect(const ibDataViewItem& item, const ibDataViewColumn* column);

	void ExpandRow(unsigned int row, bool expandChildren = false);
	void CollapseRow(unsigned int row);
	bool IsExpandedRow(unsigned int row) const;
	bool HasChildrenRow(unsigned int row) const;

#if wxUSE_DRAG_AND_DROP
	enum DropHint
	{
		DropHint_None = 0,
		DropHint_Inside,
		DropHint_Below,
		DropHint_Above
	};

	struct DropItemInfo
	{
		unsigned int        m_row;
		DropHint            m_hint;

		ibDataViewItem      m_item;
		int                 m_proposedDropIndex;
		int                 m_indentLevel;

		DropItemInfo()
			: m_row(static_cast<unsigned int>(-1))
			, m_hint(DropHint_None)
			, m_item()
			, m_proposedDropIndex(-1)
			, m_indentLevel(-1)
		{
		}
	};

	void RefreshDropHint();
	void RemoveDropHint();
	DropItemInfo GetDropItemInfo(const wxCoord x, const wxCoord y);
	wxDragResult OnDragOver(wxDataFormat format, wxCoord x, wxCoord y, wxDragResult def);
	bool OnDrop(wxDataFormat format, wxCoord x, wxCoord y);
	wxDragResult OnData(wxDataFormat format, wxCoord x, wxCoord y, wxDragResult def);
	void OnLeave();
#endif // wxUSE_DRAG_AND_DROP

	// Adjust last column to window size
	void UpdateColumnSizes();

	// Called by ibDataViewCtrl and our own OnRenameTimer() to start edit the
	// specified item in the given column.
	void StartEditing(const ibDataViewItem& item, const ibDataViewColumn* col);
	void FinishEditing();
	bool HasEditableColumn(const ibDataViewItem& item) const
	{
		return FindColumnForEditing(item, wxDATAVIEW_CELL_EDITABLE) != NULL;
	}
	bool HasEditableColumn() const;   // …of any row: the table has a column to type in

	// Is the cursor on a CELL, and not on the row whole: the arrows put it on one, and so does a click where the table is
	// picked cell by cell.
	bool HasCurrentCell() const
	{
		return m_currentCol != NULL
			&& (m_currentColSetByKeyboard || m_selectionMode == ibDataViewSelectionMode::ibDataViewSelectCell);
	}

private:

	// depending on the values of m_numFrozenRows and m_numFrozenCols, it will
	// create and initialize or delete the frozen windows
	void InitializeFrozenWindows();

	void InvalidateCount() { m_countRows = -1; }
	void UpdateCount(int count)
	{
		m_countRows = count;
		m_selection.SetItemCount(count);
	}

	int RecalculateCount() const;

	// Return false only if the event was vetoed by its handler.
	bool SendExpanderEvent(wxEventType type, const ibDataViewItem& item);

	// Shared body for ItemInserted / ItemAppended — fires `eventType`, returns
	// false if the handler vetoes; otherwise mutates the tree to materialise
	// the new row.
	bool DoItemInserted(const ibDataViewItem& parent, const ibDataViewItem& item, wxEventType eventType);

	// Walk visible nodes in the tree, counting rows.  Returns the visible
	// row index of `target` or wxNOT_FOUND if not present / not in an open
	// branch.  Uses ibDataViewItem::operator== (value-eq via IsEqualTo)
	// because fresh post-fetch nodes have new pointers that pointer-id
	// never matches against pre-refresh saved items.
	int FindVisibleRowInTree(const ibDataViewItem& target) const;

	struct FindNodeResult
	{
		ibDataViewTreeNode* m_node;
		bool                 m_subtreeRealized;
	};

	FindNodeResult FindNode(const ibDataViewItem& item);

	ibDataViewColumn* FindColumnForEditing(const ibDataViewItem& item, ibDataViewCellMode mode) const;

	bool IsCellEditableInMode(const ibDataViewItem& item, const ibDataViewColumn* col, ibDataViewCellMode mode) const;

	void DrawCellBackground(ibDataViewRenderer* cell, wxDC& dc, const wxRect& rect, ibDataViewTreeNodeViewMode mode);

	// Common part of {Item,Value}Changed(): if view_column is wxNOT_FOUND,
	// assumes that all columns were modified, otherwise just this one.
	bool DoItemChanged(const ibDataViewItem& item, int view_column);

	// Return whether the item has at most one column with a value.
	bool IsItemSingleValued(const ibDataViewItem& item) const
	{
		bool hadColumnWithValue = false;
		const unsigned int cols = GetColumnCount();
		const ibDataViewModel* const model = GetModel();
		for (unsigned int i = 0; i < cols; i++)
		{
			// The model knows a column by its own number, not by its place among those shown.
			if (!GetColumn(i)->IsHidden() && model->HasValue(item, GetColumn(i)->GetModelColumn()))
			{
				if (hadColumnWithValue)
					return false;
				hadColumnWithValue = true;
			}
		}

		return true;
	}

	// Find the first column with a value in it.
	ibDataViewColumn* FindFirstColumnWithValue(const ibDataViewItem& item) const
	{
		const unsigned int cols = GetColumnCount();
		const ibDataViewModel* const model = GetModel();
		for (unsigned int i = 0; i < cols; i++)
		{
			if (!GetColumn(i)->IsHidden() && model->HasValue(item, GetColumn(i)->GetModelColumn()))
				return GetColumn(i);
		}

		return NULL;
	}

	// Helper of public Expand(), must be called with a valid node.
	void DoExpand(ibDataViewTreeNode* node, unsigned int row, bool expandChildren);

private:

	int                         m_lineHeight;
	bool                        m_dirty;

	ibDataViewColumn* m_currentCol;
	unsigned int                m_currentRow;
	wxSelectionStore            m_selection;
	ibDataViewSelectionMode	m_selectionMode;

	ibDataViewViewMode		m_viewMode;

	ibDataViewRenameTimer* m_renameTimer;
	bool                        m_lastOnSame;

	bool                        m_hasFocus;
	bool                        m_currentColSetByKeyboard;

	class HeightCache* m_rowHeightCache;

	// THE ROW'S STATE PICTURES, one bitmap per picture id: made the first time a row shows it and reused for every
	// row after — a list shows a handful of them down its whole length. See RowPictureBitmap.
	std::map<ibPictureId, wxBitmap>  m_rowPictures;

#if wxUSE_DRAG_AND_DROP
	int                         m_dragCount;
	wxPoint                     m_dragStart;

	bool                        m_dragEnabled;
	wxDataFormat                m_dragFormat;

	DropItemInfo                m_dropItemInfo;
#endif // wxUSE_DRAG_AND_DROP

	// for double click logic
	unsigned int m_lineLastClicked,
		m_lineBeforeLastClicked,
		m_lineSelectSingleOnUp;

	// the row Shift picks from (ExtendSelection); none till it is pressed
	ibDataViewItem m_rangeItem;

	// the pen used to draw horiz/vertical rules
	wxPen m_penRule;

	// This is the tree structure of the model
	ibDataViewTreeNode* m_root;

	int m_countRows;

	// Number of frozen rows/columns in the beginning of the grid, 0 if none.
	int m_countFrozenRows;
	int m_countFrozenCols;

	int m_countFrozenHierarchicalRows;

	// This is the tree node under the cursor
	ibDataViewTreeNode* m_underMouse;

	// The control used for editing or NULL.
	wxWeakRef<wxWindow> m_editorCtrl;

	// Id m_editorCtrl is non-NULL, pointer to the associated renderer.
	ibDataViewRenderer* m_editorRenderer;

	// At least one column has an invalidated best width. Cheaper to check one flag in
	// OnInternalIdle() than to walk the columns asking each (the widths themselves are
	// cached on the columns — see ibDataViewColumn::WXBestWidth).
	bool                      m_colsDirty;

	// THE WIDTHS AS THEY WERE WHEN THE CURRENT DRAG STARTED, and the range being dragged.
	// Empty when no drag is in progress. See WXBeginColumnDrag.
	std::vector<int> m_dragWidths;
	ibDataViewColumn* m_dragColumn = nullptr;

	// A scrollbar re-derivation was ASKED FOR and not served yet (RequestScrollbarSync).
	bool m_scrollSyncPending = false;

	// THE COLUMN STORE — created with the control and living as long as it, so every
	// reader can take it without a null check. A column, and a group, is only ever a
	// member of it or of something under it: that is both where it SITS and what says
	// the control owns it.
	ibDataViewColumnGroup* m_rootGroup = nullptr;
	// The geometry the tree decides — derived, so it is cached rather than maintained:
	// any change to the columns drops it and the next reader rebuilds it.
	mutable ibDataViewColumnLayout m_columnLayout;
	mutable bool m_columnLayoutDirty = true;
	// Height of ONE band. The ROW height is this times the band count — which is
	// why the two are kept apart: SetRowHeight sets the band, the layout decides
	// how many of them a row is made of.
	int m_bandHeight = 0;
	// Header height ASKED FOR (the form's "Header height" property). The header is
	// drawn at whichever is deeper, this or the group titles the layout needs — the
	// property may not shrink the header below what its own content occupies.
	int m_userHeaderHeight = 1;
	// The same for the FOOTER, measured against the body's bands: it draws a cell per
	// column, each in that column's band, so a stack needs a band each.
	int m_userFooterHeight = 1;

	void ApplyHeaderHeight();
	// Height of ONE sub-row, in pixels (the row height when nothing is grouped).
	int GetBandHeight() const;

	ibDataViewModelNotifier* m_notifier;

	ibDataViewHeaderWindow* m_headerAreaWin;
	ibDataViewMainWindow* m_tableAreaWin;
	ibDataViewMainWindow* m_tableFrozenRowAreaWin;
	ibDataViewMainWindow* m_tableFrozenColAreaWin;
	ibDataViewMainWindow* m_tableFrozenCornerAreaWin;
	ibDataViewFooterWindow* m_footerAreaWin;

	// user defined color to draw row lines, may be invalid
	wxColour m_alternateRowColour;

	// columns indices used for sorting, empty if nothing is sorted
	wxVector<int> m_sortingColumnIdxs;

	// if true, allow sorting by more than one column
	bool m_allowMultiColumnSort;

	// Paged-mode prefetch state (constant-size buffer + tree-update flow).
	// The control owns the buffer; the model just answers GetFirstFetch
	// / GetNextFetch / GetPrevFetch on request.  The loaded children
	// list is held at a constant target size (viewport + 2*kBufferSlack);
	// scroll past an edge fetches the next batch and trims the far side
	// to keep the buffer at target.
	bool m_pagedNeedsBootstrap = false;  // first fetch pending after AssociateModel
	// Rows-area freeze held ACROSS an idle boundary, which is why it is a flag and
	// not a scope guard. Set by AssociateModel (hide the first empty frame before
	// the control's first paint) and by OnPagedFetchResetComplete (the rebuild sets
	// m_dirty but the virtual size is only recomputed at the next idle — thawing
	// before that shows the new rows against the stale size, then repaints).
	// Cleared in OnInternalIdle, after the recalc, so one composite paint lands.
	bool m_pagedFrozenForBootstrap = false;
	bool m_pagedHasMoreFwd     = false;  // last forward fetch reported more rows behind it
	bool m_pagedHasMoreBwd     = false;  // ditto backward
	// Per-direction in-flight fetch counters.  Forward and backward
	// guards are independent so a scroll burst that crosses both edges
	// (rare) can dispatch to each side without serialising.
	int  m_pagedFetchingFwd    = 0;
	int  m_pagedFetchingBwd    = 0;
	// "ASKED AGAIN WHILE ONE WAS OUT." A scroll burst is three questions, and the
	// answer to each is a different portion — but they cannot all be asked at once,
	// because every one of them is anchored on the LAST ROW LOADED, and that only
	// moves when a portion lands. So a request that arrives mid-flight is remembered
	// here and re-asked by the delivery, with the anchor by then advanced: scroll
	// three times and three portions arrive, one after another, instead of one
	// portion and two dropped questions.
	bool m_pagedFetchAgainFwd  = false;
	bool m_pagedFetchAgainBwd  = false;
	// Generation token bumped on every full reset (PagedRefresh /
	// Cleared / AssociateModel).  Async fetch results captured at
	// submit time carry the token they were dispatched under and are
	// discarded if the live token has moved on while they were in
	// flight (e.g. user changed sort while a fetch was running).
	uint64_t m_pagedFetchGen   = 0;
	// Edge anchors for the next GetNextFetch / GetPrevFetch.  Tracked
	// independently of m_root.GetChildNodes() because sort-aware
	// InsertChild may scatter newly-fetched rows across the tree, so
	// .back() / .front() can't reliably serve as the cursor.
	ibDataViewItem m_pagedFwdAnchor;
	ibDataViewItem m_pagedBwdAnchor;
	// Hierarchical drill-down context: full ancestor chain captured at
	// drill time, refcount-pinned so items survive the Cleared() /
	// DestroyTree that wipes the previous m_root.  Front element is
	// the current top (the folder the user is currently inside);
	// subsequent elements are its ancestors up to the dataset root.
	// Empty in List / Tree mode.  PagedBootstrap rebuilds breadcrumb
	// from this list — walking m_parent on a tree node can't work
	// because the pointer dangles after destroy.
	ibDataViewItemArray m_topParentChain;
	// PagedRefresh saves three things so the next GetFirstFetch can
	// re-position the window correctly:
	//   m_pagedRestoreAnchor    — top-of-view item.  Default fetch
	//                             cursor for plain Refresh / sort:
	//                             items[0] = saved top → viewport
	//                             stays at the same row.
	//   m_pagedRestoreSelection — EXPLICIT preferSelection from the
	//                             caller (post-Save new-row, view-mode
	//                             switch).  When set, overrides the
	//                             anchor as fetch cursor so the new
	//                             row lands in the result and gets
	//                             centred via PagedFetchBackward.
	//   m_pagedRestoreFocus     — focus-restoration target.  Always
	//                             scanned in items[] post-fetch to
	//                             re-apply currentRow + selection.
	//                             Falls back to the pre-refresh
	//                             m_currentRow item when no explicit
	//                             prefer was passed, so plain Refresh
	//                             still re-focuses the row the user
	//                             had selected — without hijacking
	//                             the fetch cursor.
	ibDataViewItem m_pagedRestoreAnchor;
	ibDataViewItem m_pagedRestoreSelection;
	ibDataViewItem m_pagedRestoreFocus;

	// ⭐ WHAT STOOD OPEN IS RESTORE-STATE TOO — but it is read at the WIPE, not here. Between the asking
	// of a refresh and its arrival the control keeps living: the form selects its current row, which
	// unfolds that row's parents, so a set captured when the refresh was asked for is already out of
	// date when the tree is thrown away (2026-09-16, found with the "dataview.tree" probes). See
	// OnPagedFetchResetComplete, where the capture and the reopening sit together.

	// WHERE ON SCREEN the focus sat — its distance from the visible top, in rows.
	// Captured only where the scroll ANCHOR is deliberately dropped (a sort: the
	// anchor's cursor key means nothing in the new ordering), because that is the
	// only path with no other way to answer "where was the user looking". Without
	// it the sorted list re-opens with the focused row pinned to the very top, so
	// everything the user was reading around it slides up by this many rows — the
	// row survives, the view jumps.
	//
	// Consumed ONCE, by the backward fill that follows the bootstrap: only then do
	// rows exist ABOVE the focus to scroll into. -1 = nothing to restore (no focus,
	// focus off-screen, or already consumed).
	long m_pagedRestoreFocusOffset = -1;

	// Pre-refresh selection state — guards SelectItem in post-bootstrap
	// focus-restore.  When focus exists (m_currentRow != -1) but selection
	// was empty before refresh (e.g. user clicked into the empty area
	// below the rows, OnSetFocus set m_currentRow=0 without selecting),
	// post-bootstrap restore must NOT upgrade focus-only state to
	// focus+selected — that would magically highlight row 0 after a
	// refresh that the user didn't initiate by selecting anything.
	bool m_pagedRestoreFocusWasSelected = false;

	// Set by ProcessTableMouseEvent on empty-area click; consumed by
	// ibDataViewMainWindow::OnSetFocus to skip the default
	// "ChangeCurrentRow(0) on focus-in" — without this, clicking the
	// empty space below the rows gives the control focus → wx upstream
	// auto-set currentRow=0 → focus-rect (dotted "gripper") paints on
	// row 0 and the user thinks the click selected something.
	bool m_skipFocusRowOnNextSetFocus = false;

	// Debounce coalesce for paged-mode reset signals.  Backend
	// notifier hooks (ItemInserted / Deleted / Changed / ValueChanged /
	// Cleared) all collapse to "wipe the deque + GetFirstFetch" under
	// paged semantics, so a series of mutations from script (e.g.
	// LoadData appending N rows) would otherwise trigger N synchronous
	// resets.  Posted onto the event loop (wxTheApp->CallAfter) — a
	// re-entry on THIS thread, not a read: PagedRefresh is all control
	// state, so it must not go through the model's fetch door, which
	// for a runtime model means a worker.  First hook in a series
	// schedules a one-shot lambda that runs PagedRefresh; subsequent
	// hooks just update the latest selection-hint and no-op while
	// the lambda is in flight.
	bool           m_pagedRefreshScheduled = false;
	ibDataViewItem m_pagedRefreshSelection;
	// Set by SetTopParent (drill in / out) so the upcoming async
	// PagedRefresh skips capturing the OLD-folder top / selection as
	// restore anchors — they don't belong in the NEW folder context.
	// Cleared once PagedRefresh consumes it.
	bool           m_pagedSkipRestoreCapture = false;

	// ---- busy indicator state (see UpdateBusyIndicator) ---------------------
	// The timer drives the animation AND acts as the liveness check: on every
	// tick it re-reads the model, so a read that died without delivering (its
	// worker gone, the pool stopped) still ends the spinner. That is why the
	// indicator is not simply started and stopped by whoever launches the read —
	// the one path that must never be missed is the one where nobody came back.
	wxTimer        m_busyTimer;
	// The badge window itself — created on first use, hidden when idle. Owned by
	// wx (a child of this control), so it goes with the control.
	class ibDataViewBusyWindow* m_busyWin = nullptr;
	// Alternate-row stripe phase — 0 or 1, added to the row index before the
	// odd/even test. Flipped wherever the loaded window shifts (a prepend, a
	// front trim) and set on a rebuild so the row the user was looking at keeps
	// the shade it had. Without it the stripes swap on every refresh.
	int            m_stripePhase = 0;
	// The parity the top data row had before a refresh, -1 when there was none.
	int            m_stripeTopParity = -1;

	bool           m_busyShown   = false;   // currently painting
	wxLongLong     m_busyShownMs = 0;       // when it went up — the minimum counts from here
	int            m_busyPhase   = 0;       // animation step
	wxLongLong     m_busySinceMs = 0;       // when waiting started (0 = not waiting)

	void OnBusyTimer(wxTimerEvent& event);

	// "IS THIS CONTROL STILL THERE" — read by the delivery hop on the UI thread.
	//
	// A shared_ptr<bool> and NOT a wxWeakRef, because the answer is now needed
	// across threads: wxWeakRef un-links itself by WRITING into the tracked
	// object as it dies, so a copy held by a worker while the control is
	// destroyed here is a data race. This token is only ever copied by the
	// worker and only ever read on the UI thread — the same thread the
	// destructor that clears it runs on.
	std::shared_ptr<bool> m_aliveToken = std::make_shared<bool>(true);

private:

	void OnSize(wxSizeEvent& event);
	// Edit, Copy — as a frame's menu hands it to the window in focus: the control itself, its rows area answering for
	// it (GetMainWindowOfCompositeControl), as a text field answers it.
	void OnCopy(wxCommandEvent& event);
	virtual wxSize GetSizeAvailableForScrollTarget(const wxSize& size) wxOVERRIDE;

	WX_FORWARD_TO_SCROLL_HELPER()

private:
	wxDECLARE_DYNAMIC_CLASS(ibDataViewCtrl);
	wxDECLARE_NO_COPY_CLASS(ibDataViewCtrl);
	wxDECLARE_EVENT_TABLE();
};

#if wxUSE_ACCESSIBILITY
//-----------------------------------------------------------------------------
// ibDataViewCtrlAccessible
//-----------------------------------------------------------------------------

class DESKGUI_API ibDataViewCtrlAccessible : public wxWindowAccessible
{
public:
	ibDataViewCtrlAccessible(ibDataViewCtrl* win);
	virtual ~ibDataViewCtrlAccessible() {}

	virtual wxAccStatus HitTest(const wxPoint& pt, int* childId,
		wxAccessible** childObject) wxOVERRIDE;

	virtual wxAccStatus GetLocation(wxRect& rect, int elementId) wxOVERRIDE;

	virtual wxAccStatus Navigate(wxNavDir navDir, int fromId,
		int* toId, wxAccessible** toObject) wxOVERRIDE;

	virtual wxAccStatus GetName(int childId, wxString* name) wxOVERRIDE;

	virtual wxAccStatus GetChildCount(int* childCount) wxOVERRIDE;

	virtual wxAccStatus GetChild(int childId, wxAccessible** child) wxOVERRIDE;

	// wxWindowAccessible::GetParent() implementation is enough.
	// virtual wxAccStatus GetParent(wxAccessible** parent) wxOVERRIDE;

	virtual wxAccStatus DoDefaultAction(int childId) wxOVERRIDE;

	virtual wxAccStatus GetDefaultAction(int childId, wxString* actionName) wxOVERRIDE;

	virtual wxAccStatus GetDescription(int childId, wxString* description) wxOVERRIDE;

	virtual wxAccStatus GetHelpText(int childId, wxString* helpText) wxOVERRIDE;

	virtual wxAccStatus GetKeyboardShortcut(int childId, wxString* shortcut) wxOVERRIDE;

	virtual wxAccStatus GetRole(int childId, wxAccRole* role) wxOVERRIDE;

	virtual wxAccStatus GetState(int childId, long* state) wxOVERRIDE;

	virtual wxAccStatus GetValue(int childId, wxString* strValue) wxOVERRIDE;

	virtual wxAccStatus Select(int childId, wxAccSelectionFlags selectFlags) wxOVERRIDE;

	virtual wxAccStatus GetFocus(int* childId, wxAccessible** child) wxOVERRIDE;

	virtual wxAccStatus GetSelections(wxVariant* selections) wxOVERRIDE;
};
#endif // wxUSE_ACCESSIBILITY

#endif // _DESKGUI_UNIV_DATAVGEN_H_
