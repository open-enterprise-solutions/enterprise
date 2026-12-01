#ifndef __MODEL_VIEW_H__
#define __MODEL_VIEW_H__

#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "core/core.h"              // CORE_API, ibPictureID
#include "core/refCounter.h"        // ibRefCounter — an item's count and the model's
#include "core/variant.h"            // ibVariant — a cell's value, the same on either side
#include "core/graphics/colour.h"   // ibColour — an item's colours as data; each side converts them to its own
#include "core/graphics/geometry.h" // ibAlignment — an item's horizontal alignment

// ⭐ ONE MODEL VIEW FOR BOTH SIDES — the server's tables and the thin client's draw over the same one. The two
// copies it was (backend/ and frmclient/) differed in nothing but the export macro and where a read runs, and on
// an ELF system two libraries exporting one name share one of them. Where a read runs is the side's: the backend's
// models bind it to the asker's base (ibDataViewModelProvider); a font is the side's too (ibEffectiveFont).

// ----------------------------------------------------------------------------
// ibDataViewCtrl globals
// ----------------------------------------------------------------------------

class CORE_API ibDataViewModel;

// (ibComparisonType / ibFilterRow / ibSortOrder / ibSortData / ibSortModel + the in-memory RAM CompareRow are
//  ALL DELETED — the legacy view-layer filter/sort descriptors + per-model m_filterRow / m_sortOrder store.
//  Filter / sort / group is L5 now: the composer holds them and controls the order by the PORTIONS it issues
//  (add a sort → different page → different order). Any consumer that needs a column id resolves the composer's
//  name-sort inline (GetSortAt + GetColumnIDByName) at its point of use.)

// Page DIRECTION for the universal paged fetch — shared by ibValueModel::RunComposerPage (the model layer) AND
// ibReadPageRequest (the query layer, dataQueryBuilder.h). It lives HERE, the shared view/query-neutral header,
// so the query layer sees it without including tabularModel.h (which would re-introduce the include cycle).
enum class ibFetchDirection : int8_t {
	Reset    = 0,   // discard buffer, fetch initial window at anchor
	Forward  = 1,   // append after anchor
	Backward = -1   // prepend before anchor
};

// ----------------------------------------------------------------------------
// ibDataViewCtrl flags
// ----------------------------------------------------------------------------

// size of a ibDataViewRenderer without contents:
#define ibDVC_DEFAULT_RENDERER_SIZE     20

// the default width of new (text) columns:
#define ibDVC_DEFAULT_WIDTH             80

// the default width of new toggle columns:
#define ibDVC_TOGGLE_DEFAULT_WIDTH      30

// the default minimal width of the columns:
#define ibDVC_DEFAULT_MINWIDTH          30

// The default alignment of ibDataViewRenderers is to take
// the alignment from the column it owns.
#define ibDVR_DEFAULT_ALIGNMENT         -1

// ---------------------------------------------------------
// ibDataViewItem
// ---------------------------------------------------------

// Make it a class and not a typedef to allow forward declaring it.
//
// Refcount-aware: rows in OES (ibValueTreeNode, ibComposerNode, ...)
// inherit from ibRefCounter.  Storing the underlying pointer with
// auto-IncRef/DecRef means a row stays alive as long as any
// ibDataViewItem references it — solves selection-holds-evicted-row,
// frozen breadcrumb survival across model rebuilds, and dangling
// pointers after Clear().
//
// Constructor still accepts void* for ABI back-compat with existing
// callsites — they pass the row pointer (which IS an ibRefCounter
// subclass in all real usages), we cast internally.  GetID() returns
// void* for legacy code.
class CORE_API ibDataViewItem;

// Common base for any object held inside an ibDataViewItem.  Concrete
// row / node classes override the virtual hooks below; the data-view
// control then queries items directly (item.IsContainer / GetParent /
// operator==) instead of routing every check through the model.  The
// model's job shrinks to: produce items via Get*Fetch, accept writes,
// trigger UI refresh.
class CORE_API ibDataViewObject : public ibRefCounter
{
public:
	// Logical equality.  Default: pointer match.  Row classes compare
	// by data so the same business row matches across re-fetches
	// behind a fresh pointer.
	virtual bool IsEqualTo(const ibDataViewObject& other) const { return this == &other; }
	// …and a number two equal objects share, read off what IsEqualTo compares — so a row is found among many by it
	// instead of by asking each. Default: the pointer, as the default equality.
	virtual size_t GetIdentityHash() const { return std::hash<const void*>()(this); }

	// True if the item can have children (a folder, a tree node with
	// expander).  Default: leaf.
	virtual bool IsContainer() const { return false; }

	// A GROUP node's caption — the dimension VALUE this group folds by, as a display string, for the
	// hierarchical render (the front paints it flowing across the columns that have no value of their own).  The
	// node SELF-describes it (the model is not consulted — the front asks the item directly, like IsContainer);
	// only a composer GROUP node overrides.  Default: not a group → false.
	virtual bool GetGroupCaption(ibString& /*caption*/) const { return false; }

	// Item's logical parent inside the data source.  Default: no parent.
	// Tree-node subclasses override to walk up the live tree; row
	// subclasses can return the parent row recovered from a reference
	// attribute.  Named GetParentItem to avoid colliding with the
	// existing tree-node GetParent() that returns a typed pointer.
	virtual ibDataViewItem GetParentItem() const;

	// True iff the row/node is still attached to its owner model.
	// Refcount-aware ibDataViewItem may keep an object alive past
	// the model's Clear/Remove (the model nulls the back-pointer),
	// so script paths that try to read or mutate through a pinned-
	// but-detached row (e.g. ReturnLine cached on the form) need
	// this check to fail safely instead of dereferencing a dead
	// model.  Default: attached.  ibComposerNode / ibValueTreeNode
	// override to report based on m_valueTable / m_valueTree.
	virtual bool IsAttached() const { return true; }
};

class CORE_API ibDataViewItem
{
public:
	// Storage mode discriminator.  ibDataViewItem holds a single
	// pointer-sized field but the SEMANTICS of that field depends on
	// which ctor populated it:
	//   Empty       — no item (m_id == nullptr).
	//   Refcounted  — m_id is a real ibDataViewObject* (ibRefCounter
	//                 subclass); copy/dtor IncRef/DecRef.  This is
	//                 OES paged-fetch rows, tree nodes, etc.
	//   RawId       — m_id is opaque: either a non-refcounted node
	//                 pointer (legacy ibDataViewTreeStoreNode,
	//                 delete-owned) or a virtual-list row tag
	//                 (wxUIntToPtr(row+1), not a real pointer).
	//                 Copy/dtor MUST skip refcount ops — calling
	//                 IncRef on a fake pointer is an AV.
	enum class Mode : uint8_t { Empty, Refcounted, RawId };

	ibDataViewItem() = default;
	// nullptr-literal disambiguator: keeps `ibDataViewItem(nullptr)`
	// callsites compiling without ambiguity between the typed and
	// void* overloads below.
	ibDataViewItem(std::nullptr_t) {}

	// Refcounted ctor — `pItem` IS a real ibDataViewObject; we IncRef
	// on construction and DecRef on destruction so copies pin the row
	// alive across model resets and selection survival.
	explicit ibDataViewItem(ibDataViewObject* pItem)
		: m_id(pItem), m_mode(pItem ? Mode::Refcounted : Mode::Empty)
	{
		if (m_id) m_id->IncRef();
	}

	// Raw-id ctor — escape hatch for two non-refcounted holder shapes:
	//   * ibDataViewTreeStoreNode (delete-owned by parent, NOT a
	//     ibRefCounter).
	//   * Virtual-list row encoding — `wxUIntToPtr(rowIndex + 1)`
	//     is a fake pointer (e.g. 0x00000001), never dereferenceable.
	// Stored as Mode::RawId so dtor / copy-helpers skip refcount.
	// Prefer the typed constructor for new code that holds real
	// ibDataViewObject rows.
	explicit ibDataViewItem(void* pItem)
		: m_id(static_cast<ibDataViewObject*>(pItem))
		, m_mode(pItem ? Mode::RawId : Mode::Empty)
	{}

	ibDataViewItem(const ibDataViewItem& o)
		: m_id(o.m_id), m_mode(o.m_mode)
	{
		if (m_mode == Mode::Refcounted) m_id->IncRef();
	}

	ibDataViewItem(ibDataViewItem&& o) noexcept
		: m_id(o.m_id), m_mode(o.m_mode)
	{
		o.m_id = nullptr;
		o.m_mode = Mode::Empty;
	}

	~ibDataViewItem()
	{
		if (m_mode == Mode::Refcounted) m_id->DecRef();
	}

	ibDataViewItem& operator=(const ibDataViewItem& o)
	{
		if (this != &o) {
			ibDataViewObject* old      = m_id;
			const Mode        oldMode  = m_mode;
			m_id   = o.m_id;
			m_mode = o.m_mode;
			if (m_mode == Mode::Refcounted) m_id->IncRef();
			if (oldMode == Mode::Refcounted) old->DecRef();
		}
		return *this;
	}

	ibDataViewItem& operator=(ibDataViewItem&& o) noexcept
	{
		if (this != &o) {
			if (m_mode == Mode::Refcounted) m_id->DecRef();
			m_id   = o.m_id;
			m_mode = o.m_mode;
			o.m_id   = nullptr;
			o.m_mode = Mode::Empty;
		}
		return *this;
	}

	bool              IsOk()  const { return m_id != nullptr; }
	ibDataViewObject* GetID() const { return m_id; }
	Mode              GetMode() const { return m_mode; }

	// Boolean shortcuts so legacy `if (item)` / `if (!item)` keeps
	// compiling against the previous wxItemId<void*> base.
	explicit operator bool() const { return m_id != nullptr; }
	bool     operator!()      const { return m_id == nullptr; }

	// Logical equality: pointer match short-circuits, otherwise
	// dispatch to the held ibDataViewObject's IsEqualTo virtual so
	// each concrete row class decides what "same row" means for its
	// data.  Skip the virtual call if either side isn't Refcounted
	// (raw / fake-id) — those aren't valid objects to dereference,
	// pointer match is the only meaningful test.
	bool operator==(const ibDataViewItem& o) const {
		if (m_id == o.m_id) return true;
		if (!m_id || !o.m_id) return false;
		if (m_mode != Mode::Refcounted || o.m_mode != Mode::Refcounted) return false;
		return m_id->IsEqualTo(*o.m_id);
	}
	// …and the number two equal items share (ibDataViewObject::GetIdentityHash); an item that is not an object is its
	// pointer, as it is to operator==.
	size_t GetIdentityHash() const {
		return m_mode == Mode::Refcounted && m_id != nullptr ? m_id->GetIdentityHash() : std::hash<const void*>()(m_id);
	}

	// Row-side queries — delegate to the held ibDataViewObject so the
	// caller (data-view control / business code) doesn't have to go
	// through the model.  Empty / RawId → leaf with no parent (would
	// dereference an invalid pointer).
	bool IsContainer() const {
		return m_mode == Mode::Refcounted && m_id->IsContainer();
	}
	// The GROUP row's caption — asked straight off the held node (like IsContainer), so the model stays out of it.
	// Empty for a detail / non-group. Guards RawId / fake pointers (never dereferenceable).
	bool GetGroupCaption(ibString& caption) const {
		return m_mode == Mode::Refcounted && m_id->GetGroupCaption(caption);
	}
	ibDataViewItem GetParentItem() const;

private:
	ibDataViewObject* m_id   = nullptr;
	Mode              m_mode = Mode::Empty;
};

// (THE COMMAND CONTEXT — what a command runs against — lives in tabularModel.h, with the models that read
//  it: it carries a COLUMN now, and a column is a source description, which this header has no business
//  pulling in.)

// Out-of-class definitions: inline so the body lives in the header.
// Need ibDataViewItem complete before returning it.
inline ibDataViewItem ibDataViewObject::GetParentItem() const {
	return ibDataViewItem();
}

inline ibDataViewItem ibDataViewItem::GetParentItem() const {
	return (m_mode == Mode::Refcounted) ? m_id->GetParentItem() : ibDataViewItem();
}

// Sentinel passed by the control as `parent` when a FLAT List view of a hierarchical (folder-aware) source
// wants EVERY row in one ORDER BY (the cursor walks the whole table instead of recursing per folder). Distinct
// from `ibDataViewItem()` which means "top-level rows only" (the Tree view's root). Compare via
// `parent == s_constIgnoreParent` (operator== short-circuits on the shared marker pointer). (RESTORED — the
// hierarchy is an inherent queryable property now, so the FRONTEND view mode is what signals flat-vs-tree.)
CORE_API extern const ibDataViewItem s_constIgnoreParent;

// THE ITEMS A MODEL HANDS OVER — a std::vector under the names of the wx array it was (WX_DEFINE_USER_EXPORTED_ARRAY):
// the models that fill it and the controls that read it call it by those.
class ibDataViewItemArray : public std::vector<ibDataViewItem>
{
public:
	void Add(const ibDataViewItem& item)               { push_back(item); }
	void Insert(const ibDataViewItem& item, size_t at) { insert(begin() + static_cast<difference_type>(at), item); }
	void RemoveAt(size_t at, size_t count = 1) {
		erase(begin() + static_cast<difference_type>(at), begin() + static_cast<difference_type>(at + count));
	}
	void Alloc(size_t count)                           { reserve(count); }
	void Clear()                                       { clear(); }
	void Empty()                                       { clear(); }

	// The place of the first item equal to this one (ibDataViewItem's operator==), ibNOT_FOUND for none.
	int Index(const ibDataViewItem& item) const {
		const const_iterator found = std::find(begin(), end(), item);
		return found != end() ? static_cast<int>(found - begin()) : ibNOT_FOUND;
	}

	ibDataViewItem&       Item(size_t at)       { return (*this)[at]; }
	const ibDataViewItem& Item(size_t at) const { return (*this)[at]; }
	ibDataViewItem&       Last()                { return back(); }
	const ibDataViewItem& Last() const          { return back(); }
	size_t GetCount() const { return size(); }
	size_t Count() const    { return size(); }
	bool   IsEmpty() const  { return empty(); }
};


// ---------------------------------------------------------
// ibDataViewModelNotifier
// ---------------------------------------------------------

class CORE_API ibDataViewModelNotifier
{
public:
	ibDataViewModelNotifier() { m_owner = NULL; }
	virtual ~ibDataViewModelNotifier() { m_owner = NULL; }

	virtual bool ItemInserted(const ibDataViewItem& parent, const ibDataViewItem& item) = 0;
	// "Append" semantics — distinct from ItemInserted (insert at position) so
	// the control can fire ibEVT_DATAVIEW_ITEM_START_ADDING separately from
	// _START_INSERTING. Default forwards to ItemInserted so notifiers that
	// don't care about the distinction stay correct.
	virtual bool ItemAppended(const ibDataViewItem& parent, const ibDataViewItem& item) { return ItemInserted(parent, item); }
	virtual bool ItemDeleted(const ibDataViewItem& parent, const ibDataViewItem& item) = 0;
	// A row re-seated among its neighbours, `from` its old place, `to` its new one — said by a model whose rows are their
	// PLACES (a table of a setting): the row standing on `from` is another one now, and a view that stood on it goes with
	// it. A model whose row is the node it holds says nothing: its row is found wherever it goes.
	virtual bool ItemMoved(const ibDataViewItem& /*parent*/, const ibDataViewItem& /*from*/, const ibDataViewItem& /*to*/) { return true; }
	virtual bool ItemChanged(const ibDataViewItem& item) = 0;
	virtual bool ItemsAdded(const ibDataViewItem& parent, const ibDataViewItemArray& items);
	virtual bool ItemsDeleted(const ibDataViewItem& parent, const ibDataViewItemArray& items);
	virtual bool ItemsChanged(const ibDataViewItemArray& items);
	virtual bool ValueChanged(const ibDataViewItem& item, unsigned int col) = 0;
	virtual bool Cleared() = 0;

	// The notifier is PURE PUSH now — the model tells the front WHAT CHANGED (Item* / ValueChanged / Before &
	// AfterReset / Cleared / Resort) and nothing else. Everything it used to pull or trigger (GetSelection /
	// GetSelections / GetDrillParent / GetCurrentModelColumn / StartEditing / ShowViewMode /
	// Select / GetCountPerPage) is GONE: the TableBox reads the control directly (Command_* / OnItemActivated) and
	// the control itself owns selection + page size. Commands receive the front's selection as an argument.

	// some platforms, such as GTK+, may need a two step procedure for ::Reset()
	virtual bool BeforeReset() { return true; }
	virtual bool AfterReset() { return Cleared(); }

	virtual void Resort() = 0;

	void SetOwner(ibDataViewModel* owner) { m_owner = owner; }
	ibDataViewModel* GetOwner() const { return m_owner; }

private:
	ibDataViewModel* m_owner;
};

// ----------------------------------------------------------------------------
// ibDataViewItemAttr: a structure containing the visual attributes of an item
// ----------------------------------------------------------------------------

// TODO: Merge with wxItemAttr somehow.

class CORE_API ibDataViewItemAttr
{
public:
	// ctors
	ibDataViewItemAttr()
	{
		m_bold = false;
		m_italic = false;
		m_strikethrough = false;
	}

	// setters
	void SetColour(const ibColour& colour) { m_colour = colour; }
	void SetBold(bool set) { m_bold = set; }
	void SetItalic(bool set) { m_italic = set; }
	void SetStrikethrough(bool set) { m_strikethrough = set; }
	void SetBackgroundColour(const ibColour& colour) { m_bgColour = colour; }
	// ⭐ …AND THE REST OF A FONT, PART BY PART, and a horizontal alignment — what a conditional appearance says of a
	// cell (Max, 2026-09-30: "this is what has to be extended for conditional appearance"). Each is laid over the
	// view's font like the three flags above, never in its place: a bold row made italic stays bold. The alignment is
	// an ibAlignment (wx's numbers) and replaces the column's horizontal one.
	void SetUnderlined(bool set) { m_underlined = set; }
	void SetPointSize(int size) { m_pointSize = size; }
	void SetFaceName(const ibString& face) { m_face = face; }
	void SetAlignment(int alignment) { m_alignment = alignment; }

	// accessors
	bool HasColour() const { return m_colour.IsOk(); }
	const ibColour& GetColour() const { return m_colour; }

	bool HasFont() const {
		return m_bold || m_italic || m_strikethrough || m_underlined || m_pointSize > 0 || !m_face.IsEmpty();
	}
	bool GetBold() const { return m_bold; }
	bool GetItalic() const { return m_italic; }
	bool GetStrikethrough() const { return m_strikethrough; }
	bool GetUnderlined() const { return m_underlined; }
	int GetPointSize() const { return m_pointSize; }
	const ibString& GetFaceName() const { return m_face; }

	bool HasBackgroundColour() const { return m_bgColour.IsOk(); }
	const ibColour& GetBackgroundColour() const { return m_bgColour; }

	bool HasAlignment() const { return m_alignment != ibAlignment_Default; }
	int GetAlignment() const { return m_alignment; }

	bool IsDefault() const { return !(HasColour() || HasFont() || HasBackgroundColour() || HasAlignment()); }

	// (The font this lays over a view's is made by the side, which has fonts — ibEffectiveFont.)

private:
	ibColour m_colour;
	bool     m_bold;
	bool     m_italic;
	bool     m_strikethrough;
	ibColour m_bgColour;
	bool     m_underlined = false;
	int      m_pointSize = 0;                 // 0 = the view's own
	ibString m_face;                          // empty = the view's own
	int      m_alignment = ibAlignment_Default;   // the column's own
};

// ---------------------------------------------------------
// ibDataViewModel
// ---------------------------------------------------------

typedef std::vector<ibDataViewModelNotifier*> ibDataViewModelNotifiers;

class CORE_API ibDataViewModel : public ibRefCounter
{
public:
	ibDataViewModel();

	// ⭐ A CELL'S VALUE IS A VARIANT — the engine's ibValue is one and goes in as it is, the client's is one too.
	virtual void GetValue(ibVariant& value,
		const ibDataViewItem& item, unsigned int col) const = 0;

	// return true if the given item has a value to display in the given
	// column: this is always true except for container items which by default
	// only show their label in the first column (but see HasContainerColumns())
	virtual bool HasValue(const ibDataViewItem& item, unsigned col) const
	{
		return col == 0 || !IsContainer(item) || HasContainerColumns(item);
	}

	// usually ValueChanged() should be called after changing the value in the
	// model to update the control, ChangeValue() does it on its own while
	// SetValue() does not -- so while you will override SetValue(), you should
	// be usually calling ChangeValue()
	virtual bool SetValue(const ibVariant& value,
		const ibDataViewItem& item,
		unsigned int col) = 0;

	bool ChangeValue(const ibVariant& value,
		const ibDataViewItem& item,
		unsigned int col)
	{
		return SetValue(value, item, col) && ValueChanged(item, col);
	}

	// Get text attribute, return false of default attributes should be used
	virtual bool GetAttr(const ibDataViewItem& /*item*/,
		unsigned int /*col*/,
		ibDataViewItemAttr& /*attr*/) const
	{
		return false;
	}

	// Override this if you want to disable specific items
	virtual bool IsEnabled(const ibDataViewItem& /*item*/,
		unsigned int /*col*/) const
	{
		return true;
	}

	// define hierarchy
	virtual ibDataViewItem GetParent(const ibDataViewItem& item) const = 0;

	// Default container check delegates to the refcounted item's
	// own IsContainer() — that virtual lives on the row object the
	// model handed out (ibDataViewObject subclass), which is the
	// natural source of truth: the model knows about rows; the row
	// knows whether it has children. Subclasses only override when
	// they store hierarchy outside the row object (e.g. row holds a
	// flat record + parent lookup uses an external index).
	//
	// (A single GetDataViewInfo(item) -> {container, hasChildren, …} door would be better than one
	//  virtual per question — but this one has eight overriders across the studio, the dataview
	//  controls and the filter tree, so collapsing it is its own piece of work, not a side effect.)
	//
	// The empty (invisible) root is always treated as a container so
	// BuildTree's initial top-level fetch isn't skipped.
	virtual bool IsContainer(const ibDataViewItem& item) const
	{
		if (!item.IsOk()) return true;
		return item.IsContainer();
	}

	// Is the container just a header or an item with all columns
	virtual bool HasContainerColumns(const ibDataViewItem& /*item*/) const
	{
		return false;
	}

	// GetChildren has been removed in favour of the unified fetch
	// contract — every "give me this parent's children" call now goes
	// through GetFirstFetch (with paged variants GetNextFetch /
	// GetPrevFetch for sources that need to stream).

	// delegated notifiers
	bool ItemInserted(const ibDataViewItem& parent, const ibDataViewItem& item);
	bool ItemAppended(const ibDataViewItem& parent, const ibDataViewItem& item);
	bool ItemsAdded(const ibDataViewItem& parent, const ibDataViewItemArray& items);
	bool ItemDeleted(const ibDataViewItem& parent, const ibDataViewItem& item);
	bool ItemsDeleted(const ibDataViewItem& parent, const ibDataViewItemArray& items);
	bool ItemMoved(const ibDataViewItem& parent, const ibDataViewItem& from, const ibDataViewItem& to);
	bool ItemChanged(const ibDataViewItem& item);
	bool ItemsChanged(const ibDataViewItemArray& items);
	bool ValueChanged(const ibDataViewItem& item, unsigned int col);
	bool Cleared();

	// some platforms, such as GTK+, may need a two step procedure for ::Reset()
	bool BeforeReset();
	bool AfterReset();

	// delegated action
	virtual void Resort();

	// (Header-click sort has NO model-side hook — an OES tablebox commits it entirely on the front
	//  (ibValueModelTableBox::OnColumnClick pokes the concrete model's composer + RefetchAll).)

	// Universal paged-fetch API — wxTreeCtrl iteration cookie pattern.
	// `parent` is the scope (invalid item == top-level / root).
	// `anchor`:
	//   - GetFirstFetch — optional restore point; invalid = from
	//     the top, valid = backend positions the window so the
	//     anchor row is the first returned (or the closest match).
	//   - GetNextFetch  — last loaded row (cursor going forward).
	//   - GetPrevFetch  — first loaded row (cursor going backward).
	// `count` = batch size. Returns the number of rows appended to
	// `out`; return value < requested `count` (typically 0) means
	// the side is exhausted in this direction.
	virtual unsigned int GetFirstFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const {
		(void)parent; (void)anchor; (void)count; (void)out;
		return 0;
	}
	virtual unsigned int GetNextFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const {
		(void)parent; (void)anchor; (void)count; (void)out;
		return 0;
	}
	virtual unsigned int GetPrevFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const {
		(void)parent; (void)anchor; (void)count; (void)out;
		return 0;
	}
	// The first page and up to `before` rows ahead of it, in that order — what a reset that keeps
	// its row mid-view reads. `above` is how many of `out` stand before the page; the return is the
	// page's own count, as GetFirstFetch's. Here the two reads it is made of; a model whose source is
	// across a wire answers both in one. A source that stands on a row of its own (a table's current
	// row on the server) reads around it when `anchor` names none, and then answers rows ahead unasked:
	// as many as `count`, or `before` when that is more — fewer than that, the top was reached.
	virtual unsigned int GetAroundFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, int before, ibDataViewItemArray& out,
		unsigned int& above) const {
		above = 0;
		ibDataViewItemArray page;
		const unsigned int n = GetFirstFetch(parent, anchor, count, page);
		if (before > 0 && n > 0)
			above = GetPrevFetch(parent, page[0], before, out);
		for (unsigned int i = 0; i < page.GetCount(); ++i)
			out.Add(page[i]);
		return n;
	}

	// Is this model paged (has a `Get*Fetch` cursor source backing it)?
	// Control uses this to decide whether to drive its own ahead/behind
	// deque via Get*Fetch or treat the row store as fully loaded.
	virtual bool IsPagedModel() const                                   { return false; }

	// Do this model's rows carry a stable primary KEY (restore selection by key) or only a positional index
	// (restore by row index)? Keyed by default; RAM-backed ibValueModels (value table / tabular section — their
	// source queryable has no primary key) override to false. Replaces the retired RamFetch / DbFetch flags.
	virtual bool HasKeyedRows() const                                   { return true; }

	// Does this model currently GROUP (produce a tree)? False by default (a flat list / native store). A grouped
	// model's row mutations must re-fetch to re-place the row into its group, so the control routes them through
	// the paged refresh + selection-restore path instead of the cheap in-place tree-insert.
	virtual bool IsGroupedModel() const                                 { return false; }

	// (No GetSortArrows / ibSortArrow — the column-header arrow is a pure FRONT concern now: the OES tablebox
	//  sets it on click and re-reads the composer's active sort per column on rebuild, matching by the column's
	//  own bound field name. The model never bridges a {col-id, asc} pair to the control.)

	// USER-FACING capabilities the settings dialog / GUI query to drive rendering without knowing the concrete
	// model class. `flags` is a bitset; defaults mean "feature absent". Wiring (today, all READ):
	// * Filters / Sorting / Grouping — the list-settings dialog shows/hides its tabs by these; Sorting also lets
	//   the column header click-sort.
	// * CustomQuery — capability marker; the query is edited in the STUDIO, not the runtime dialog.
	// What this struct deliberately does NOT carry — all DERIVED now (Max: "a single fetch through RunComposerPage;
	// tree-ness is determined by grouping"):
	// * Tree — tree-ness is whether the composer GROUPS (GetModelComposer().GroupCount() > 0).
	// * RamFetch / DbFetch — fetch is uniform (IsPagedModel() true for every ibValueModel); the RAM-vs-keyed
	//   distinction (restore by index vs by key) is HasKeyedRows(), derived from the source's primary key.
	// * Folders / folderSortID — a List view already ignores the parent (it never groups, so RunComposerPage
	//   does not scope by it); folder-first ORDER is a composer-grouping concern. Both retired.
	struct Features {
		enum Flag : uint32_t {
			Filters   = 1u << 4,   // user filter is meaningful — show the Filter tab
			Sorting   = 1u << 5,   // user column-sort is meaningful — header click reorders + show the Sort tab
			Grouping  = 1u << 6,   // user grouping is meaningful — show the Group tab
			CustomQuery = 1u << 7, // runs a verbatim author query ("custom query"); edited in the STUDIO
			// (bits 0-3 intentionally free — retired Tree / Folders / RamFetch / DbFetch; keep positions stable)
		};
		uint32_t flags = 0;

		bool Has(Flag f) const { return (flags & f) != 0; }
	};

	// Capability + state accessors lifted from ibValueModel so the
	// data-view fork (datavgen.cpp) can query them via GetTableModel()
	// directly, without cross-casting through ibDataViewModelProvider.
	// Default: empty Features / null pointers — non-paged native models
	// (tree-store, list-store, predefined editor) have no sort or
	// filter state.  ibValueModel's provider impl forwards each to
	// the owning model.
	virtual Features           GetFeatures()  const { return Features{}; }

	// (GetSortModels DELETED — the header arrows read the model's composer (GetModelComposer().GetSortAt +
	//  GetColumnIDByName) directly now; sort is L5, by name. ibSortModel is gone.)

	// Build a breadcrumb chain of ancestor items above `fromRow`,
	// ordered [direct parent, …, topmost ancestor].  Empty out when
	// `fromRow` is at the root, the model is non-hierarchical, or the
	// row's parent metadata isn't reachable.  Used by the control to
	// populate m_topParentChain on view-mode switch into Hierarchical
	// from List/Tree (selection's ancestors weren't loaded as nodes
	// during the flat fetch — the model has to materialise them so the
	// crumb labels render correctly).  Items in `out` carry refcount
	// transferred to the caller.
	virtual void BuildAncestorBreadcrumb(const ibDataViewItem& fromRow,
	                                     ibDataViewItemArray& out) const {
		(void)fromRow; (void)out;
	}

	// HOW THIS MODEL'S PORTION READ RUNS — asked of the MODEL, because only the
	// model knows what its read costs and what it is allowed to touch. The control
	// has ONE code point for every kind of table it can hold: it hands over a unit
	// of work and is told nothing about where it ran.
	//
	// This base answers WITH A THREAD OF ITS OWN — one per model, owned here (see
	// below). Not because a plain model's read is slow, but because
	// "the thread that asked" is not always a UI thread with time to spare: the same
	// forms are rendered on the web server, where it is a session's worker and a
	// blocking read holds up that session's whole answer. One shape for both hosts,
	// and the busy indicator becomes honest everywhere — a slow read shows a
	// spinner instead of a frozen window.
	//
	// `ibValueModel` overrides it: that is a RUNTIME table, so its portion goes to a
	// background job instead. The decision is per model, never per control, which is
	// why it is a virtual here and not a branch at the call site — and it is the
	// only place in the engine that knows a background job exists at all.
	// (Out-of-line in tabularModelView.cpp — it is the only thing here that needs <thread>.)
	virtual void SubmitFetchAsync(std::function<void()> work);

	// ONE PORTION AT A TIME — the only lock in the whole path, and it lives in the
	// door because that is where the operation is.
	//
	// A sort click is a RESET: the composer recomputes, a portion is re-fetched, and
	// the view rebuilds its tree from it. If a portion is still on its way back when
	// the next reset starts, the two are inside the same buffer. So every unit of
	// work handed to the door runs wrapped in this — whoever runs it, thread or
	// background job. Nothing else takes it: not the mutators, not the composer, not
	// the paint.
	std::function<void()> GuardFetch(std::function<void()> work) {
		return [this, work]() {
			std::lock_guard<std::mutex> lock(m_fetchMtx);
			if (work) work();
		};
	}

	void AddNotifier(ibDataViewModelNotifier* notifier);
	void RemoveNotifier(ibDataViewModelNotifier* notifier);

	int GetViewCount() const { return m_notifiers.size(); }

	// The default order is the items' own: sorting by a value is the fetch's (the composer's ORDER BY), and the core
	// reads no value to compare.
	virtual int Compare(const ibDataViewItem& item1, const ibDataViewItem& item2,
		unsigned int column, bool ascending) const;
	virtual bool HasDefaultCompare() const { return false; }

	// internal
	virtual bool IsListModel() const { return false; }
	virtual bool IsVirtualListModel() const { return false; }

	// True iff the user may toggle ORDER BY on the given column via
	// header-click.  Default — every column is user-toggleable; the
	// fork's OnClick already gates on column-level IsSortable() so a
	// non-paged native model can rely on that.  Paged ibValueModel-
	// derived models override this to also filter out system sorts
	// (folders-on-top etc.) which the user must not flip.
	virtual bool IsSortable(unsigned int col) const { (void)col; return true; }

	// ⭐ THE ROW'S STATE PICTURE — a ROW's, not a cell's: the control asks once per row and draws it at the start
	// of its first column, after the tree's expander, the way it draws the expander; the cell renderers never
	// see it. Asked of a cell instead (the cell's attributes), it was asked once per COLUMN of every row on every
	// paint, and scrolling a list slowed down (2026-09-22). 0 = the row shows none.
	virtual ibPictureID GetRowPicture(const ibDataViewItem& /*item*/) const { return 0; }

protected:
	// Dtor is protected because the objects of this class must not be deleted,
	// DecRef() must be used instead. It JOINS the fetch thread — a read must never
	// outlive the model it is reading.
	virtual ~ibDataViewModel();


private:
	ibDataViewModelNotifiers  m_notifiers;

	// The thread from SubmitFetchAsync. Held as a pointer so this header does not
	// pull <thread> into every translation unit that sees a model; created on the
	// first read that leaves the thread and never afterwards recreated while it
	// runs (it is joined first).
	std::unique_ptr<class ibModelFetchThread> m_fetchThread;

	// See GuardFetch — one portion at a time.
	std::mutex m_fetchMtx;
};

#endif