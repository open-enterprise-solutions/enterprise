#ifndef __MODEL_H__
#define __MODEL_H__

#include <algorithm>
#include <functional>
#include <map>
#include <memory>   // std::shared_ptr (CreateIterator)
#include <unordered_map>   // a column's index of rows by value (ibColumnIndex)
#include <utility>  // std::forward — the two handovers below; transitive on MSVC, not on GCC/Clang

#include "core/tabular/tabularModelView.h"

#include "backend/standardCommand.h"
#include "backend/tabularDataObject.h"   // ibTabularDataObject — ibValueModel IS one (the table hop gate)

// L5-1 declarative composer — held BY VALUE (mutable ibDataDBComposer m_composer). The cycle that used to
// force a forward-decl + unique_ptr (dataComposer.h → queryLowering.h → queryable.h → tabularModel.h) is
// broken: queryable.h now takes ibComparisonType/ibMetaId from tabularModelView.h (above), NOT tabularModel.h.
#include "backend/composition/ramComposer.h"   // ibDataRamComposer — ibValueModelStorage holds one BY VALUE

// L3 navigation door a DB model vends over its own rows (the base GetSourceQueryable() return type).
// Forward-declared here so tabularModel.h names the source-hook without pulling the query layer (no include
// cycle). RAM models have NO queryable — the composer reads ibRamValueStorage directly.
class ibBackendQueryColumn;

// The RAM value-storage — the RAM analog of a queryable (a flat/tree table that OWNS the live nodes). Defined
// LOWER (it holds ibValueModel::ibComposerNode); ibValueModelStorage owns one, ibDataRamComposer sources from it.
class ibRamValueStorage;

// The row identity key returned by GetItemKey (value.h → uniqueKey.h pulled in tabularModel.cpp / the model .cpp's).
class ibUniqueKey;

// What a column's cells are shown with (GetColumnFormat, body in tabularModel.cpp).
class ibFormatString;

// WHERE THE CURSOR STANDS ACROSS — the column, as much of one as a command needs, and it is NOT an id.
// A column may be bound to a HOP — a dotted path walked through a reference ("Product.Vendor.Name") — and a
// sort or a filter is written against THE PATH; an id names only the storage cell that path starts at, and
// ordering by it would order by the reference instead of by what the column shows (Max, 2026-08-29).
// Empty name = the control has no current column, and a by-column verb has nothing to mean.
struct ibDataViewColumnItem {
	ibString            m_name;      // the column as a composer FIELD — its dotted name, hops included
	ibString            m_synonym;   // …what a person reads on its header
	ibSourceDescription m_source;    // …and WHERE it reads from: the id path, with each hop's pinned type

	bool IsOk() const { return !m_name.IsEmpty(); }
};

// The rows a source command runs against, carried FRONT -> model (TableBox -> the model's CallAsCommand).
// m_selection = the actually-selected row (empty when nothing is selected). m_anchor = where the user stands
// in the tree (the current / top node), the fallback a CREATE command uses when there is no selection so a
// new element lands in the browsed folder. A flat model (value table / tabular) reads m_selection ONLY; the
// hierarchy model uses m_selection ?: m_anchor for the parent. Destructive commands never touch m_anchor.
// m_column is where the cursor stands ACROSS — what the by-column verbs (filter, sort) are written against.
// m_selectedItemArray = every row picked out in a table that takes several, the current one among them, in the order they
// stand (one row at a time — that one). WHAT IS DONE TO ALL OF THEM, AND HOW, IS THE RECEIVER'S TO KNOW (Max, 2026-12-27):
// the table hands them over and loops over nothing.
struct ibDataViewCommandContext {
	ibDataViewItem              m_selection;
	std::vector<ibDataViewItem> m_selectedItemArray;
	ibDataViewItem              m_anchor;
	ibDataViewColumnItem        m_column;
};

///////////////////////////////////////////////////////////////////////////////////
#define defaultCountPerPage 100
///////////////////////////////////////////////////////////////////////////////////

// ibComparisonType / ibFilterRow / ibSortOrder / ibSortData / ibSortModel (deleted) + ibFetchDirection (live)
// live in tabularModelView.h — view-layer types shared by both ibDataViewModel virtuals and the paged-fetch / query
// builders (ibReadPageRequest), so the query layer can see them WITHOUT including tabularModel.h (no include cycle).

// (The templated paged-fetch contract — ibFetchAnchor / ibFetchRequest / ibFetchResponse / ibAnchorOfFn — was
//  removed: the universal ibValueModel::RunComposerPage replaced every typed per-model Fetch, building the keyset
//  anchor itself from the composer + the row-key. ibFetchDirection — the live page direction — is in tabularModelView.h.)

// The `want` display positions in [0,total) around the browsed anchor position `p` (top / bottom when there is
// no anchor, p==-1), honouring the fetch direction — the ONE windowing rule every paged LEVEL uses: the RAM half's
// flat / grouped / detail rows (in-place sorted) AND the DB half's level read whole (a fold the page envelope did not
// size; a page of groups the DBMS cut is the window already). Defined
// in tabularModelRam.cpp.
std::vector<long> ibComputePageWindow(long total, long p, ibFetchDirection dir, int want);

#pragma region _data_model_h_
class BACKEND_API ibDataViewModelProvider : public ibDataViewModel {
public:
	virtual ~ibDataViewModelProvider() {}
	virtual class ibValueModel* GetOwnerValueModel() const = 0;

	// The thread is the model's, the base is the asker's: a fresh thread has no session and no base, and a
	// read that reaches the database (a presentation, db_query) must reach the one the asking thread works for.
	virtual void SubmitFetchAsync(std::function<void()> work) override;
};
#pragma endregion 


//Common entity for tables, list, table trees
class BACKEND_API ibValueModel : public ibValueDynamicMembers,
	public ibStandardCommandTabular, public ibTabularDataObject {
	public:

	// The table gate (see ibValue::IsTableValue): every model IS a tabular source. Declared
	// ONCE here — all model subclasses (list / tree / table / dynamic list) inherit this
	// static through name-lookup, so the class factory reports them as tables by CLSID.
	static bool IsTableValue() { return true; }

	// NOTE on IsTransferable: deliberately NOT overridden here. Being a mutable
	// collection is not by itself a reason to refuse a session boundary — a value
	// table is a self-contained runtime value and travels with its own data, the
	// same as an array does. What cannot travel is a model that is PART of
	// something else that keeps changing: a register's record set, an object's
	// tabular section. Those say so themselves (see commonObject.h,
	// tabularSection.h), and the distinction is ownership, not mutability.



#pragma region _data_model_h_

	class BACKEND_API ibDataViewModelProviderImpl :
		public ibDataViewModelProvider {
	public:

		ibDataViewModelProviderImpl(ibValueModel* owner) : ibDataViewModelProvider(), m_ownerModel(owner) {}

		virtual ibValueModel* GetOwnerValueModel() const { return m_ownerModel; }

		// get value into the engine's ibValue
		virtual void GetValue(ibVariant& value,
			const ibDataViewItem& item, ibModelId col) const override {
			return m_ownerModel->GetValue(value, item, col);
		}

		// return true if the given item has a value to display in the given
		// column: this is always true except for container items which by default
		// only show their label in the first column (but see HasContainerColumns())
		virtual bool HasValue(const ibDataViewItem& item, ibModelId col) const {
			return m_ownerModel->HasValue(item, col);
		}

		// usually ValueChanged() should be called after changing the value in the
		// model to update the control, ChangeValue() does it on its own while
		// SetValue() does not -- so while you will override SetValue(), you should
		// be usually calling ChangeValue()
		virtual bool SetValue(const ibVariant& value,
			const ibDataViewItem& item,
			ibModelId col) override {
			return m_ownerModel->SetValue(value, item, col);
		}

		// Get text attribute, return false of default attributes should be used
		virtual bool GetAttr(const ibDataViewItem& item,
			ibModelId col,
			ibDataViewItemAttr& attr) const {
			return m_ownerModel->GetAttr(item, col, attr);
		}

		// Override this if you want to disable specific items
		virtual bool IsEnabled(const ibDataViewItem& item,
			ibModelId col) const {
			return m_ownerModel->IsEnabled(item, col);
		}

		// The row's state picture — asked by the control once per row (see ibDataViewModel::GetRowPicture).
		virtual ibPictureId GetRowPicture(const ibDataViewItem& item) const {
			return m_ownerModel->GetRowPicture(item);
		}

		// define hierarchy
		virtual ibDataViewItem GetParent(const ibDataViewItem& item) const {
			return m_ownerModel->GetParent(item);
		}

		virtual bool IsContainer(const ibDataViewItem& item) const {
			return m_ownerModel->IsContainer(item);
		}

		// Is the container just a header or an item with all columns
		virtual bool HasContainerColumns(const ibDataViewItem& item) const {
			return m_ownerModel->HasContainerColumns(item);
		}

		// GetFirstFetch delegate lives further down with its Next/Prev
		// siblings — keep all three forwarders together so the paged
		// contract reads as one block.

		// default compare function
		virtual int Compare(const ibDataViewItem& item1, const ibDataViewItem& item2,
			ibModelId column, bool ascending) const {
			return m_ownerModel->Compare(item1, item2, column, ascending);
		}

		virtual bool HasDefaultCompare() const { return false; }

		// (Header-click sort is committed entirely on the FRONT now — ibValueModelTableBox::OnColumnClick pokes
		//  the concrete model's composer + RefetchAll. No SortBy / GetSortArrows dispatch on the model.)

		// Universal Get*Fetch — forward to owner so concrete model's
		// override drives the paged source (DB or RAM).
		virtual unsigned int GetFirstFetch(const ibDataViewItem& parent,
			const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const override {
			return m_ownerModel->GetFirstFetch(parent, anchor, count, out);
		}
		virtual unsigned int GetNextFetch(const ibDataViewItem& parent,
			const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const override {
			return m_ownerModel->GetNextFetch(parent, anchor, count, out);
		}
		virtual unsigned int GetPrevFetch(const ibDataViewItem& parent,
			const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const override {
			return m_ownerModel->GetPrevFetch(parent, anchor, count, out);
		}

		// All ibValueModel-derived models are paged by architecture;
		// the flag distinguishes them from non-paged wxDVC native
		// models (lists / tree-stores / predefined editor).
		virtual bool IsPagedModel() const override            { return true; }

		// Forward to ibValueModel — concrete models filter system
		// sorts in their override (see ibValueModel::IsSortable).
		virtual bool IsSortable(ibModelId col) const override {
			return m_ownerModel->IsSortable(col);
		}

		// Forward to ibValueModel — a runtime table sends the work to a background
		// job; the answer comes back through the work itself.
		virtual void SubmitFetchAsync(std::function<void()> work) override {
			m_ownerModel->SubmitFetchAsync(std::move(work));
		}

		// Capability + state forwarders — ibDataViewModel virtuals
		// resolve to the owning ibValueModel's storage.  Lets
		// datavgen.cpp ask GetTableModel()->GetFeatures() / GetSortOrder()
		// directly without cross-casting through this provider.
		virtual ibDataViewModel::Features GetFeatures() const override {
			return m_ownerModel->GetFeatures();
		}

		virtual bool HasKeyedRows() const override {
			return m_ownerModel->HasKeyedRows();
		}

		// GROUPING state — true when the model currently groups (a tree). Lets datavgen route a grouped model's
		// mutations through the re-fetch + selection-restore path (a new/edited row must re-place into its group),
		// the way a keyed DB model already does; a flat model keeps the cheap in-place tree-insert.
		virtual bool IsGroupedModel() const override {
			return m_ownerModel->IsGroupedModel();
		}

		virtual void BuildAncestorBreadcrumb(const ibDataViewItem& fromRow,
		                                     ibDataViewItemArray& out) const override {
			m_ownerModel->BuildAncestorBreadcrumb(fromRow, out);
		}

		// internal
		virtual bool IsListModel() const {
			return m_ownerModel->IsListModel();
		}

		virtual bool IsVirtualListModel() const {
			return m_ownerModel->IsVirtualListModel();
		}

	private:

		ibValueModel* m_ownerModel;
	};

	ibDataViewModelProviderImpl* m_modelProvider;

	// The rented run this model's last portion went out on — kept so the destructor
	// can wait it out. Nothing else keeps a model alive while a worker is reading
	// it: the control's alive token answers for the control, not for this. One slot
	// because the door already serialises reads (ibDataViewModel::GuardFetch).
	std::shared_ptr<class ibBackgroundRun> m_fetchRun;

#pragma endregion


public:


	class BACKEND_API ibValueModelColumnCollection : public ibValueDynamicMembers {
	public:
		// A MODEL'S COLUMN IS A COLUMN OF A SOURCE (ibBackendSourceColumn), as the model is a source: the explorer lists
		// it as it stands, and the dot returns it as the leaf. ibValue stays the FIRST base (ibValueDynamicMembers).
		class ibValueModelColumnInfo : public ibValueDynamicMembers, public ibBackendSourceColumn {
	public:

			virtual ibModelId GetColumnId() const = 0;
			virtual void SetColumnId(ibModelId col) {}

			virtual ibString GetColumnName() const = 0;
			virtual void SetColumnName(const ibString& name) {}

			virtual ibString GetColumnCaption() const = 0;
			virtual void SetColumnCaption(const ibString& caption) {}

			virtual const ibTypeDescription GetColumnType() const = 0;
			virtual void SetColumnType(const ibTypeDescription& typeData) {}

			// WHAT A VALUE IN THIS COLUMN MAY BE — the model-layer twin of GetTypeDesc / GetTypeValueDesc
			// (backend_type.h). A column that DECLARES its own type (a value-table's edited property) answers
			// both the same way, which is the default here; a column that WRAPS something already able to tell
			// them apart — a metaobject attribute, a queryable column — passes the question on instead of
			// re-deciding it. Read by whoever holds VALUES against the column: a filter's right-hand side.
			virtual const ibTypeDescription GetColumnTypeValue() const { return GetColumnType(); }

			// THE EMPTY VALUE OF ITS CELL, as a new row holds it (NewRow) — here the one its type gives; a column that is an
			// attribute answers with the attribute's.
			virtual ibValue CreateValue() const;

			// THE FORMAT A CELL OF THIS COLUMN IS SHOWN WITH — here the one its type gives; a column that is an
			// attribute answers with the attribute's, the one written on it first.
			virtual const ibFormatString& GetColumnFormat() const;

			// In pixels; 0 is "not set" — the column a table builds over it asks for the width its type needs.
			virtual int GetColumnWidth() const { return 0; }

			virtual void SetColumnWidth(int width) {};

			// Whether this column asks to be INDEXED — a lookup structure keyed by its cells, so a
			// search on it stops scanning. Most columns of most models cannot carry one (a column
			// over a database source is indexed by the DATABASE), so the base answers "no" and the
			// value table, which owns its rows in RAM, is the one that says otherwise.
			virtual bool IsColumnIndexed() const { return false; }
			virtual void SetColumnIndexed(bool /*on*/) {}

			ibValueModelColumnInfo();
			virtual ~ibValueModelColumnInfo();

			void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
			virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);
			virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);

			// WHETHER A PERSON IS OFFERED THIS COLUMN — the feature options of the base. A column that
			// WRAPS an attribute or a queryable column passes the question on; one that declares itself
			// (a value table's) has no option over it. Last in the class, so no slot above it moves.
			virtual bool IsColumnAvailable() const { return true; }

			// WHAT CAN BE TYPED INTO A CELL OF IT, AS WRITTEN — a column that is an attribute answers with the
			// attribute's mask; any other has none written (the control over it turns to the type,
			// docs/private/input-mask.md). After IsColumnAvailable for the same reason: no slot above moves.
			virtual ibString GetColumnMask() const { return ibString(); }
		};
	public:

		virtual ibValueModelColumnInfo* AddColumn(const ibString& colName,
			const ibTypeDescription& typeData,
			const ibString& caption,
			int width = 0) {
			return nullptr;
		};

		virtual void RemoveColumn(ibModelId col) {};
		virtual bool HasColumnId(ibModelId col) const {
			return GetColumnById(col) != nullptr;
		}

		virtual ibValueModelColumnInfo* GetColumnById(ibModelId col) const;
		virtual ibValueModelColumnInfo* GetColumnByName(const ibString& colName) const;

		// THE COLUMN'S TYPE BY ID — one body over GetColumnById, and NOT virtual, because a column's type
		// is a property of the column and not of the collection holding it. It used to be written three
		// times: the value-table's hand loop (same test, same order, same answer), and two map lookups on
		// the section / register collections that had NO callers and would have THROWN on a miss — three
		// bodies, two miss behaviours. A miss is empty, everywhere.
		const ibTypeDescription GetColumnType(ibModelId col) const {
			ibValueModelColumnInfo* colInfo = GetColumnById(col);
			return colInfo != nullptr ? colInfo->GetColumnType() : ibTypeDescription();
		}

		// …AND THE FORMAT A CELL OF IT IS SHOWN WITH, by the same id and for the same reason — what a table
		// box's renderer shows a column with when the column has no format of its own.
		const ibFormatString& GetColumnFormat(ibModelId col) const;
		// …and the mask written on it, the same way: what a table box's column takes when it has none of its own.
		ibString GetColumnMask(ibModelId col) const {
			const ibValueModelColumnInfo* column = GetColumnById(col);
			return column != nullptr ? column->GetColumnMask() : ibString();
		}

		virtual ibValueModelColumnInfo* GetColumnInfo(unsigned int idx) const = 0;
		virtual unsigned int GetColumnCount() const = 0;

		// WHAT EVERY COLUMN COLLECTION ANSWERS A SCRIPT — Count() and Find(name), the column or Undefined. Both
		// are read off the two questions above, so they are the collection's, whatever kind it is; a collection
		// that also changes its columns (the value table's) appends its own verbs after these.
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

		ibValueModelColumnCollection() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true) {
			m_members.Bind(this, &ibValueModelColumnCollection::FillColumnMembers);
		}
		virtual ~ibValueModelColumnCollection() {}

		//Working with iterators
		virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override {
			class State : public ibValueIteratorState {
			public:
				explicit State(ibValueModelColumnCollection* host) : m_host(host) {}
				bool MoveNext(ibValue& current) override {
					if (m_started) ++m_pos; else m_started = true;
					if (m_pos >= m_host->GetColumnCount()) return false;
					ibValueModelColumnInfo* info = m_host->GetColumnInfo(m_pos);
					if (info == nullptr) { current = ibValue(); return true; }
					current = ibValue(static_cast<ibValue*>(info));
					return true;
				}
				void Reset() override { m_pos = 0; m_started = false; }
			private:
				ibValueModelColumnCollection* m_host;
				unsigned int m_pos = 0;
				bool m_started = false;
			};
			return std::make_shared<State>(this);
		}

	protected:

		// A METHOD NUMBER IS A POSITION in the member table: these come first, and a derived collection's
		// verbs start after enColumnFind.
		enum ColumnFunc {
			enColumnCount = 0,
			enColumnFind
		};

		void FillColumnMembers(ibMemberTable& helper) const;   // bound in ctor
	};

	class BACKEND_API ibValueModelReturnLine : public ibValue {
	public:

		// Owner()'s, in a range of its own: a family's row keeps 0x51… (accounting), 0x52… (calculation), 0x53… (tree).
		enum { eMethodOwner = 0x50000001 };

		ibDataViewItem GetLineItem() const { return m_lineItem; };

		ibValueModelReturnLine(const ibDataViewItem& lineItem) : ibValue(ibValueTypes::TYPE_VALUE, true), m_lineItem(lineItem) {
			ibRefCounter* refCounter = m_lineItem.GetId();
			if (refCounter != nullptr)
				refCounter->IncRef();
		}
		virtual ~ibValueModelReturnLine() {
			ibRefCounter* refCounter = m_lineItem.GetId();
			if (refCounter != nullptr)
				refCounter->DecRef();
			if (m_heldOwner != nullptr)
				m_heldOwner->DecrRef();
		}

		// ⭐⭐ A ROW HOLDS ITS MODEL, exactly as it already holds its LINE two lines up. Everything a
		// row answers is answered BY the model — its columns, its values, its select value — and
		// every one of the redirects below dereferences GetOwnerModel() with no guard, because a
		// model that has gone is not a state this class can represent.
		//
		// 🛑 IT WAS A BARE BACK-POINTER, and that is a use-after-free the moment a row outlives the
		// model: measured 2026-09-08 from a crash dump. `t = New Table(); foreach (row in t) { row.`
		// made the completion walk build a sample row over a TEMPORARY table; the table died with
		// the step, and the first question to the row walked a freed column vector. It crashed the
		// studio from the editor as readily as from the tool.
		//
		// The line's own refcount does NOT cover this: `IsLineAttached` says the row left the model,
		// which is an ordinary state (Clear/Remove) and is guarded. A model that no longer EXISTS is
		// a different fact, and holding it is the only honest answer — a row is not a weak view.
		void HoldOwnerModel(ibValue* owner) {
			if (m_heldOwner == owner)
				return;
			if (m_heldOwner != nullptr)
				m_heldOwner->DecrRef();
			m_heldOwner = owner;
			if (m_heldOwner != nullptr)
				m_heldOwner->IncrRef();
		}

		// True iff the cached line still refers to a row attached to
		// its owner model.  ReturnLine may outlive the row's place
		// in the model (script holds the line, model Clear/Remove
		// detaches the row) — read/write through a detached line
		// must fail safely instead of poking at a dead model link.
		bool IsLineAttached() const {
			auto* obj = m_lineItem.GetId();
			return obj != nullptr && obj->IsAttached();
		}

		virtual bool IsPropReadable(const long lPropNum) const override { return IsLineAttached(); }
		virtual bool IsPropWritable(const long lPropNum) const override { return IsLineAttached(); }

		// A cell by its column's name, or by the column's place from 0: `row["Amount"]`, `row[0]`.
		virtual bool SetAt(const ibValue& varKeyValue, const ibValue& varValue) override;
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;

		virtual ibValueModel* GetOwnerModel() const = 0;

		// The value this row hands back when the table is a PICKER (the TableBox's Command_Choose → NotifyChoice):
		// a reference / key / current row. Done ONCE here — the line REDIRECTS to its owner MODEL, which defines the
		// select value PER TABLE KIND (a list / tree → its reference, a register → its record key). A model with no
		// special one leaves it empty, so the row falls back to its OWN value (current row: value table / tabular).
		virtual ibValue GetSelectValue() const {
			const ibValue selectValue = GetOwnerModel()->GetItemSelectValue(m_lineItem);
			return selectValue.IsEmpty() ? GetValue() : selectValue;
		}

		//set meta/get meta
		virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal) {
			if (!IsLineAttached()) return false;
			return GetOwnerModel()->SetValueByMetaId(m_lineItem, id, varMetaVal);
		}

		virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const {
			return GetOwnerModel()->GetValueByMetaId(m_lineItem, id, pvarMetaVal);
		}

		//set hop/get hop — the row's SCALAR hop gate. A table cell reached mid dot-walk hops THROUGH the line:
		//the line already pins the row, so it re-expresses the scalar {id,type} hop as the owner model's ROW
		//hop (m_lineItem). Twin/composite handling stays on the model side. Mirrors Get/SetValueByMetaId above.
		virtual bool SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value) {
			if (!IsLineAttached()) return false;
			return GetOwnerModel()->SetItemValueBySourceHop(m_lineItem, hop, value);
		}

		virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& pvarMetaVal) const {
			return GetOwnerModel()->GetItemValueBySourceHop(m_lineItem, hop, pvarMetaVal);
		}

		//operator '=='
		virtual bool CompareValueEQ(const ibVariant& cParam) const override {
			ibValueModelReturnLine* tableReturnLine = nullptr;
			if (cParam.ConvertToValue(tableReturnLine)) {
				if (GetOwnerModel() == tableReturnLine->GetOwnerModel()
					&& m_lineItem == tableReturnLine->GetLineItem()) {
					return true;
				}
			}
			return false;
		}

		//operator '!='
		virtual bool CompareValueNE(const ibVariant& cParam) const override {
			ibValueModelReturnLine* tableReturnLine = nullptr;
			if (cParam.ConvertToValue(tableReturnLine)) {
				if (GetOwnerModel() != tableReturnLine->GetOwnerModel()
					|| m_lineItem != tableReturnLine->GetLineItem()) {
					return false;
				}
				return true;
			}
			return false;
		}

		// Sum / Min / Max / Average asked of a row answer with the cell of the column named (`q.Sum("Amount")`); unnamed
		// is refused. Every other verb is the base's.
		virtual void DispatchLinqMethod(ibLinqMethod method, ibValue& ret, ibValue** args, long n) override;

		// Owner() — the table, tree, section or set the row is a row of (#701): every model's rows have it, bound by the
		// model beside its columns (its ctor). A family's own verbs are its row's, which hands the rest down here.
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	protected:
		ibDataViewItem m_lineItem;

		// A row's names are its model's (m_methodHelperReturnLine): the model fills the table, the row uses it — so a row
		// is an ibValue, not an ibValueDynamicMembers, whose table of its own was built and torn down per row unused.
		virtual ibMemberTable* DoGetPMethods() const override;

	private:
		// The model this row speaks through, held (see HoldOwnerModel). Typed as ibValue because the
		// only thing wanted here is its lifetime; the TYPED pointer stays with the subclass that
		// knows which model it is.
		ibValue* m_heldOwner = nullptr;
	};

public:

	template <class retType>
	inline retType* GetViewData(const ibDataViewItem& item) const {
		if (!item.IsOk())
			return nullptr;
		try {
			return static_cast<retType*>(item.GetId());
		}
		catch (...) {
			return nullptr;
		}
	}

	// (GetSortModels DELETED — sort is L5 (the composer, by name). The keyset anchor + header arrows read
	//  m_composer.GetSortAt + GetColumnIdByName inline. ibSortModel is gone.)

	// Re-export the canonical Features type from ibDataViewModel so
	// concrete ibValueModel-derived classes can keep saying `Features`
	// in their override declarations (these classes inherit
	// ibValueModel, not ibDataViewModel — only the provider impl
	// bridges to the data-view side).
	using Features = ibDataViewModel::Features;

	// Concrete models advertise their USER-FACING feature set here; the provider impl forwards to
	// ibDataViewModel::GetFeatures() so the GUI sees the same value via either path. DEFAULT = no flags (a plain
	// model gets no Filter/Sort/Group tab until a list/tree subclass opts in). Fetch is uniform (RunComposerPage)
	// → no RamFetch/DbFetch here; HasKeyedRows() below carries the only real RAM-vs-keyed distinction left.
	virtual Features GetFeatures() const { return Features{}; }

	// RAM-backed models (value table / tabular section) have NO source primary key — their rows restore by index,
	// not key. Derived, source-agnostic; replaces the retired RamFetch flag. Out-of-line (needs the queryable).
	virtual bool HasKeyedRows() const;

	// True when the composer currently GROUPS (a tree): a mutated/added row must re-place into its group, so the
	// control routes the mutation through the paged refresh + selection-restore path. Out-of-line (needs the
	// composer's full type). The provider impl forwards IsGroupedModel() here.
	virtual bool IsGroupedModel() const;

	// Script-side iteration. Every ibValueModel is paged (IsPagedModel() == true) and fetches through
	// RunComposerPage, so iteration drives Get*Fetch in batches — UNLESS the composer currently GROUPS (a tree;
	// a flat walk over a grouped model would surprise users), which falls through to the base (no iteration).
	// A model that holds its rows is walked by them (ibValueModelStorage).
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;

	// IntelliSense type-hint factory — returns an empty (skeleton) row
	// of the model's row type so the editor's static parser can offer
	// completions on `For Each x In model`. Default is empty (no hint).
	virtual ibValue GetEmptyRow() { return ibValue(); }

	// Filter + Sort both live in L5 now (ListSettings over the composer) — the per-model ibFilterRow /
	// ibSortOrder accessors are gone.

	ibValueModel();
	virtual ~ibValueModel();

	//////////////////////////////////////////////////////////////////////////////////////////////////

	// Refetch the entire current scope — wipes the control's loaded
	// buffer (BeforeReset notifier) and signals it to dispatch a fresh
	// GetFirstFetch (AfterReset notifier).  The concrete fetch shape
	// is determined by the control's view-mode + drill state at the
	// time of the next fetch dispatch (top-level, scoped to a folder,
	// or s_constIgnoreParent flat scan).  All models drive refresh
	// through this single path; legacy CallRefreshModel / RefreshModel
	// are gone.
	void RefetchAll() {
		BumpViewGeneration();   // filter change / explicit refetch -> the RAM visible-view rebuilds
		if (m_modelProvider != nullptr) {
			m_modelProvider->BeforeReset();
			m_modelProvider->AfterReset();
		}
	}

	// (Header-click sort is committed on the FRONT — ibValueModelTableBox::OnColumnClick pokes this model's
	//  composer directly + RefetchAll, the same shape the settings dialog uses. No sort method on the model.)

	// Hierarchical-breadcrumb hook (see ibDataViewModel virtual for
	// semantics).  Mirrored here so concrete ibValueModel-derived
	// models can override directly without going through the provider.
	virtual void BuildAncestorBreadcrumb(const ibDataViewItem& fromRow,
	                                     ibDataViewItemArray& out) const {
		(void)fromRow; (void)out;
	}

	// Universal paged-fetch API.  Mirrors the ibDataViewModel virtuals
	// so concrete models override here directly.
	//
	// The base now delegates to the universal composer-fetch core
	// (RunComposerPage below): any model with a source + composer gets a
	// composer-driven fetch DEFAULT without an intermediate override. The
	// direction is derived from (which fetch, anchor) exactly as the
	// table-of-values / dynamic-list wrappers do:
	//   GetFirstFetch -> Reset
	//   GetNextFetch  -> Reset when no anchor, else Forward
	//   GetPrevFetch  -> 0 when no anchor, else Backward
	// Models that intercept their own backing store (RAM table base's
	// BuildVisibleView slice, tree base, dynamic list) still override and
	// are unaffected by this default.
	virtual unsigned int GetFirstFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const {
		return RunComposerPage(parent, anchor, count, ibFetchDirection::Reset, out);
	}
	virtual unsigned int GetNextFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const {
		if (!anchor.IsOk())
			return RunComposerPage(parent, ibDataViewItem(), count, ibFetchDirection::Reset, out);
		return RunComposerPage(parent, anchor, count, ibFetchDirection::Forward, out);
	}
	virtual unsigned int GetPrevFetch(const ibDataViewItem& parent,
		const ibDataViewItem& anchor, int count, ibDataViewItemArray& out) const {
		if (!anchor.IsOk())
			return 0;
		return RunComposerPage(parent, anchor, count, ibFetchDirection::Backward, out);
	}

	// --- the paged fetch (split BY DATA SOURCE) ----------------------------
	// The Get*Fetch triple routes here. It is PURE VIRTUAL — the fetch body is realised per source kind:
	//   * ibValueModelCursor::RunComposerPage  — renders the composer to SQL over the queryable, keyset-pages it,
	//     wraps each driver row in a COPY node; hierarchy DRILL via grouping / parent-reference tree.
	//   * ibValueModelStorage::RunComposerPage — filters + sorts the LIVE rows in place (ibDataRamComposer.ComputeOrder)
	//     and returns the LIVE storage rows windowed by the browsed anchor (the node IS the storage row).
	// (parent, anchor, count, dir) → the page; the model wraps the result into `out`.
	virtual unsigned int RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
		int count, ibFetchDirection dir, ibDataViewItemArray& out) const = 0;

	// Page a RAM value-storage — the ONE in-memory paging primitive (the RAM sibling of RunComposerPage), shared by
	// BOTH the native RAM model (ibValueModelStorage, its own m_storage/m_composer) AND a DB model's whole-list RAM
	// SNAPSHOT (ibValueModelCursor when DynamicRead is off, its m_snapshot/m_snapshotComposer). `storage` + `composer`
	// MUST be a bound pair (composer.FromStorage(&storage)). ComputeOrder gives the display order; then window flat by
	// the anchor, or (grouping configured) emit synthetic group nodes per level and the live scoped rows at the leaf.
	// Def in tabularModelRam.cpp beside the RAM engine. (No SQL, no queryable — the rows are already in memory.)
	unsigned int RunStoragePage(ibRamValueStorage& storage, ibDataRamComposer& composer,
		const ibDataViewItem& parent, const ibDataViewItem& anchor,
		int count, ibFetchDirection dir, ibDataViewItemArray& out) const;


	// Point lookup for a FindRowValue restore STUB: given an anchor's row-key (PK value(s)), fetch that ONE row
	// from the source and return its value map, so RunComposerPage can fill the anchor's sort tuple and the
	// keyset predicate positions the page AT the row. Source-agnostic (same composer/driver path). Empty on miss.
	// This is where the old per-list FindRowValue sort-value pre-reading moved — into L5, keyed by the row-key.
	ibRowMetaValues ResolveAnchorByKey(const std::vector<ibValue>& rowKey) const;
	
	// …and a ROW's key, read ONCE: the answer stays on the row's node (a miss too, as an empty row). The stub a reset
	// leaves the table on is asked three times — its select value, its ancestors, the page it anchors — and read once.
	ibRowMetaValues ResolveAnchorByKey(const ibDataViewItem& anchor) const;

#pragma region _data_model_h_
	ibDataViewModelProviderImpl* GetDataViewModel() const { return m_modelProvider; }
#pragma endregion

	//////////////////////////////////////////////////////////////////////////////////////////////////

	// (GetSelection / GetDrillParent / RowValueStartEdit removed — the model no longer reads the current row / drill
	// from the control, nor tells it to start editing. Every command receives the front's selection as an argument;
	// inline editing is opened DIRECTLY on the control by the TableBox (OnItemActivated → EditItem).)

	//////////////////////////////////////////////////////////////////////////////////////////////////
	// Paging hooks — backend is stateless: model exposes Get*Fetch
	// only.  The GUI keeps its own deque inside ibDataViewCtrl and
	// dispatches GetNextFetch / GetPrevFetch when scroll approaches
	// an edge.  Every ibValueModel-derived model is paged by
	// architecture; the IsPagedModel() flag on the data-view base
	// only differentiates ibValueModel-derived (paged) from native
	// non-paged wxDVC models (lists, tree-stores, predefined editor).

	// A RUNTIME MODEL READS A DATABASE, so this override sends the portion to a
	// RENTED background run (ibJobTenancy::Tenant): a session of its own, because a
	// session owns one connection and the caller's is busy being the caller's, and
	// nothing else of its own — no identity, no runtime, no row in Active Users,
	// and the caller's access policy borrowed, so the read sees exactly what the
	// caller sees. It is used up, brings the data back and ends.
	//
	// WHERE the caller lives does not enter into it. A list is a list in the
	// Studio, in the thick client and in a browser tab; the run is the same in
	// all three.
	//
	// Everything that cannot be rented lands INLINE — a saturated pool, a registry
	// going down, a host with no job manager at all (tests, headless). The caller
	// is never told which happened: it hands over a unit of work and gets it done.
	// Marshalling the ANSWER back to whoever asked stays the caller's business
	// (the control posts it to the UI thread), so the backend keeps no idea that a
	// UI exists.
	// (Not an override of the view virtual — ibValueModel does not derive from
	//  ibDataViewModel; the provider bridge above forwards it here.)
	virtual void SubmitFetchAsync(std::function<void()> work);

	// Tell the read in flight to stop, and wait it out. The destructor does this too — this is for
	// the moment a WINDOW goes away while a read (a report composing, say) is still running and
	// holding references of its own, so the model itself is not dying yet. See the body.
	void CancelFetch();


	//////////////////////////////////////////////////////////////////////////////////////////////////

	// L5 selection-restore: a row's identity IS its row-key (the value). Build ONE stub composer node carrying
	// that key; the freshly-fetched page matches it by m_rowKey (IsEqualTo) and lands focus. No per-list override
	// and no sort-anchor — the restore matches within the fetched batch by KEY, never by a cursor tuple, so the
	// old catalog/register anchor-reading was dead weight. In-memory tables (script `Find(value, col)`) override
	// this with a real column search.
	virtual ibDataViewItem FindRowValue(const ibValue& varValue, const ibString& colName = ibEmptyString) const {
		(void)colName;
		if (varValue.IsEmpty()) return ibDataViewItem();
		auto* stub = new ibComposerNode(std::vector<ibValue>{ varValue });
		ibDataViewItem item(stub);   // IncRef → 2
		stub->DecRef();              // refcount = 1, owned by item
		return item;
	}

	//////////////////////////////////////////////////////////////////////////////////////////////////

	virtual bool AutoCreateColumn() const { return false; }


	// A CONTAINER row (a grouping header — its cell is the group's own dimension value, not a real data row) is
	// never inline-editable; only a leaf row is. Subclasses compose this (AND their own rule). The one place the
	// "you can't edit a group cell" rule lives. …Nor a cell its conditional appearance says is not edited (ReadOnly —
	// GetCompositionAttrByRow).
	virtual bool EditableLine(const ibDataViewItem& item, ibModelId col) const;

	// (ActivateItem removed — the double-click is fully a FRONT concern now: the TableBox DECIDES choice → select /
	// editable → edit the cell / read-only → ActivateRow. The model only EXECUTES the read-only open (per type),
	// reusing its CallAsCommand dispatch — it never decides the double-click.)

	// Sortability is no longer gated by a per-column m_sortOrder entry (retired) — in the L5 world every
	// bound data column is sortable; the data-view column carries its OWN IsSortable() gate (datavgen.cpp),
	// and the header click drives the composer ORDER BY on the front (tablebox OnColumnClick). (col unused now.)
	virtual bool IsSortable(ibModelId col) const { (void)col; return true; }

	// --- Command store (ibStandardCommandTabular) ---------------------------------------------------------------
	// The model is a STORE of commands: it lists its OWN set (GetCommandCollection) and executes one by id against the
	// FRONT-passed current row (CallAsCommand). No action composition, no widget pull — the TableBox merges the
	// set into the real action it hands the command bar and passes the current row on execute. Base = nothing;
	// concrete models ship their own (value table: Add/Copy/Edit/Delete; list: + MarkAsDelete; folder: + AddFolder).

public:
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override {}
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, class ibBackendValueForm* srcForm) override {}

	// Double-click on a READ-ONLY row (a list) opens the row's OWN form — delegated here so each model opens it
	// PER TYPE (object / folder / register recorder) through its existing CallAsCommand path (the SAME the Edit
	// command runs). A public NAMED intent over the protected eEditValue id — the front says "activate this row",
	// not a raw command id. (value.ShowValue on the row value was unreliable: it needs an owned-reffer the models
	// don't uniformly return, and a register opens its recorder, not a reference.)
	virtual void ActivateItem(const ibDataViewItem& row, class ibBackendValueForm* srcForm) {}

	// The row's picker SELECT value, chosen PER MODEL KIND. Base = empty → the ReturnLine falls back to the row's
	// own value (the current row: value table / tabular). A concrete list overrides — a catalog / document / folder
	// → its reference (its metaobject's data-reference cell), a register → its record key.
	virtual ibValue GetItemSelectValue(const ibDataViewItem& item) const { return ibValue(); }

	virtual ibValueModelReturnLine* GetRowAt(const ibDataViewItem& line) = 0;
	virtual ibValueModelColumnCollection* GetColumnCollection() const = 0;

	// What the rows it hands out are called — its columns; a model whose rows have other names, or not all of
	// them, says which. Bound once, by this class's ctor, into m_methodHelperReturnLine.
	virtual void DescribeReturnLine(ibMemberTable& helper) const;

protected:

	// ⭐ THE NAMES OF ITS ROWS — one table for every row the model hands out, described by the model and referred
	// to by the row (ibValueModelReturnLine::DoGetPMethods). A row object lives for one step of a loop, and each
	// used to build its own on the first question put to it — a register set's line walking every attribute of the
	// register: a payroll posting touching a document's 72 234 lines and as many new movements paid 0.35 ms a row
	// for it in Debug (MEASURED 2026-09-14). A model whose columns change under it says so (Invalidate), as a value
	// table does.
	mutable ibMemberTable m_methodHelperReturnLine;

public:

	// WHAT THIS COLUMN ACCEPTS (ibTabularDataObject's question, and the structure hop's only input) —
	// asked of the model's OWN column collection, which every model already keeps in step with its truth:
	// a tabular section's column info reads the ATTRIBUTE (GetTypeDesc) straight, a dynamic list's wraps
	// the queryable column, a value-table's holds the type property the user edits. So the answer exists
	// once, per model, where it is already synchronised — and asking it here means no model has to say it
	// a second time. (It briefly WAS said a second time: three overrides re-scanning the same three
	// collections by hand, which is the loop GetColumnById already runs.)
	virtual ibTypeDescription GetColumnTypeById(const ibSourceId& id) const override {
		ibValueModelColumnCollection* colCollection = GetColumnCollection();
		return colCollection != nullptr ? colCollection->GetColumnType(id) : ibTypeDescription();
	}

	// …and which columns are linked to `edited` — off the same collection, each judged by what this table
	// says governs it (ibSourceDataObject::GetTypeLink). Body in tabularModel.cpp.
	virtual std::vector<ibSourceId> GetLinked(const ibSourceId& edited) const override;

	//set meta/get meta
	virtual ibModelId GetColumnIdByName(const ibString colName) const {
		ibValueModelColumnCollection* colCollection = GetColumnCollection();
		if (colCollection == nullptr)
			return ibNOT_FOUND;
		ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = colCollection->GetColumnByName(colName);
		if (colInfo == nullptr)
			return ibNOT_FOUND;
		return colInfo->GetColumnId();
	};

	// Reverse of GetColumnIdByName: resolve a column id to its NAME via the column
	// collection. Returns an empty string if no column carries that id (or there is
	// no collection). Used to key the list-settings Filter (which is name-based) from
	// a command that only knows the column id.
	virtual ibString GetColumnNameById(ibModelId colId) const {
		ibValueModelColumnCollection* colCollection = GetColumnCollection();
		if (colCollection == nullptr)
			return ibEmptyString;
		ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = colCollection->GetColumnById(colId);
		if (colInfo == nullptr)
			return ibEmptyString;
		return colInfo->GetColumnName();
	};

	virtual bool SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal) = 0;
	virtual bool GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& cVa) const = 0;


	// THE row hop gate (ibTabularDataObject override) — a DIRECT translation: read the row cell by the hop's id.
	// It only GETS the value; it does NOT hop. The transition tabular-object -> source-object (and the walk on)
	// lives in GetItemValueByPath -> the source's own ResolvePath. Mirrors the scalar objectList gate.
	virtual bool GetItemValueBySourceHop(const ibDataViewItem& item, const ibSourceHop& hop, ibValue& out) const override { return GetValueByMetaId(item, hop.m_id, out); }
	virtual bool SetItemValueBySourceHop(const ibDataViewItem& item, const ibSourceHop& hop, const ibValue& value) override { return SetValueByMetaId(item, hop.m_id, value); }

	// A MODEL IS A SOURCE (ibTabularDataObject) — counted as the model value is, and called by its class.
	virtual void SourceIncrRef() override { IncrRef(); }
	virtual void SourceDecrRef() override { DecrRef(); }
	virtual ibString GetSourceCaption() const override { return GetClassName(); }

#pragma region _data_model_h_

	// The data ACCESSORS — GetValue/SetValue/GetAttr/IsEnabled/GetParent/IsContainer/Compare — and the L3
	// source-hook GetSourceQueryable are defined CONCRETELY further down in THIS class (the former
	// ibValueModel body, folded in): they read/write the row NODE (ibComposerNode) over the RAM
	// storage, forwarding to the GetValueByRow/SetValueByRow extension points. Only the container/parent
	// SHAPE predicates stay declared up here.

	// return true if the given item has a value to display in the given
	// column: this is always true except for container items which by default
	// only show their label in the first column (but see HasContainerColumns())
	virtual bool HasValue(const ibDataViewItem& item, ibModelId col) const {
		return col == 0 || !IsContainer(item) || HasContainerColumns(item);
	}

	// (HasParentTopItem / SetParentTopItem / GetParentTopItem removed — vestigial "current parent for
	//  hierarchical view" hooks with no overrides and no callers; the drill context is GetDrillParent() +
	//  the composer group-path now.)

	// Does a container render its data columns (not just a col-0 label)? BOTH a folder AND a group do: a folder is
	// a full item (every column, like a leaf); a GROUP node carries its dimension VALUE in the grouped column
	// (RunComposerPage stamps it there), so the header must render that column to show WHAT it groups by — the
	// wx default (collapse a container to column 0) hid it, since column 0 of a value-table is the line-number column, not
	// data. Only the grouped column carries a value on a group node; the rest come back null → blank.
	virtual bool HasContainerColumns(const ibDataViewItem& item) const {
		return GetViewData<ibComposerNode>(item) != nullptr;
	}

	// GetChildren removed — concretes implement GetFirstFetch (and
	// GetNextFetch / GetPrevFetch when paged). Old non-paged sources
	// just return the whole batch from GetFirstFetch and leave Next /
	// Prev as base-default no-ops.

	virtual bool HasDefaultCompare() const { return false; };

	// internal
	virtual bool IsListModel() const { return false; };
	virtual bool IsVirtualListModel() const { return false; };

	// --- L5 composer -------------------------------------------------------
	// The model's declarative composer (L5-1). The BASE holds NONE — the composer is split BY DATA SOURCE: a
	// DB model (ibValueModelCursor) holds an ibDataDBComposer (renders SQL over a queryable), a RAM model
	// (ibValueModelStorage) holds an ibDataRamComposer (filters + sorts its LIVE rows in place — it holds the model /
	// node directly, no queryable). Each subclass OVERRIDES this to return its own concrete composer. The
	// const accessor hands out a MUTABLE ref (the composer is a scratch utility the model drives on the const
	// fetch path, NOT logical const-state — the subclass member is `mutable`). See docs/private/ram-composer-decoupling.md.
	//
	virtual ibDataComposer& GetModelComposer() const = 0;

#pragma endregion

protected:

	// (Filter + Sort state are GONE from the model — both live in L5: ListSettings->Filter / ->Order,
	// applied to the composer per fetch. The old ibFilterRow m_filterRow / ibSortOrder m_sortOrder are removed.)

	// (The former SetUiDispatcher / DispatchToUi hop was REMOVED. It was a
	//  process-wide static, which is the wrong shape twice over: the backend had
	//  to know what a host's UI thread is, and a web server — one process, MANY
	//  sessions — has no single answer to give it. The question "run this where
	//  the view lives" is already answered, per session and polymorphically, by
	//  ibSession::Submit → ibWorkerPool: the GUI pool drains onto the wx main
	//  thread, the headless pool onto that session's FIFO worker, and a host with
	//  no pool runs inline because nothing is watching. A background read hands
	//  its result back by Submitting to the session that ASKED for it — captured
	//  when the read starts, never ibSession::Current(), which in the background
	//  is the reading session, not the form's.)

	// Monotonic change counter — bumped on any value / row mutation the model notifies the GUI of (the
	// structural-mutation reset path bumps it). Subclasses bump through BumpViewGeneration(), not the field.
	void BumpViewGeneration() const { ++m_viewGeneration; }   // m_viewGeneration is mutable (a view counter, not model state)
	uint32_t GetViewGeneration() const { return m_viewGeneration; }   // read it — the RAM snapshot re-materialises when it moves

private:

	mutable uint32_t m_viewGeneration = 0;   // view-change counter — mutable so const notify/fetch paths can bump it


	// ===== FOLDED IN: the former ibValueModel body (Max: "the base model becomes a tree; a list = a
	// tree without children; any table is simultaneously in both states"). The row NODE, the concrete data-model
	// accessors (GetValue/SetValue/GetAttr/IsEnabled/GetParent/IsContainer/Compare), the RAM storage + its
	// ops, GetSourceQueryable and the StorageIndexOf bridge all live HERE now — ibValueModel IS the single,
	// tree-by-default model. ibValueModel / RamTableBase / TreeBase are aliases of it (declared below). =====
public:

	struct ibComposerNode : public ibDataViewObject {

		// Logical equality for paged refetch: rows with matching value
		// map represent the same business row, even when behind fresh
		// pointers from a new fetch.
		//
		// THE node is the SINGLE row type (Max: "collapse ibComposerNode and ibComposerNode"): both a
		// RAM-storage row AND the DB-list fetch COPY row. A copy carries value COPIES + a stable identity
		// (row-key / group-path); a RAM row is a plain model-linked storage row (its stable POINTER is its
		// identity). `ibComposerNode` is the nicer ALIAS the fetch / FindRowValue construct it through.
		//
		// Identity for paged re-fetch + selection survival: a GROUP node identifies by its dimension-value path;
		// a DB-list row / FindRowValue stub by its primary-key row-key (ibValue == compares a reference key BY
		// GUID, so a guid-keyed stub matches a freshly-fetched row); a RAM row by its stable pointer alone, never
		// by the value-map tail. Mixed kinds never match.
		virtual bool IsEqualTo(const ibDataViewObject& other) const override {
			const ibComposerNode* o = dynamic_cast<const ibComposerNode*>(&other);
			if (o == nullptr) return false;
			// A ROW OF A TABLE IN MEMORY IS ITS OBJECT: the storage keeps the same node across every re-fetch, and a
			// copied line equals its original in every value — matched by values, two rows would be one.
			if (!m_selfContained || !o->m_selfContained)
				return this == o;
			if (m_heading || o->m_heading)
				return m_heading == o->m_heading
				    && m_groupPath == o->m_groupPath && m_subPath == o->m_subPath;
			// A DB-list copy node identifies by its primary-key row-key (a guid reference compares BY GUID, so a
			// FindRowValue stub matches a freshly-fetched row).
			//
			// ⚠ …AND BY WHERE IT STANDS. One catalog element may appear under SEVERAL groups (the folder
			// skeleton is printed once per group), so the row-key alone stopped being an identity the
			// moment a tree could live inside a grouping: two rows with one key and two scopes are two rows on
			// the screen, and selection would jump between them.
			if (!m_rowKey.empty() && !o->m_rowKey.empty()) {
				// ⚠ …EXCEPT AGAINST A RESTORE STUB, which knows ONLY the key — it was built to navigate to
				// a row, not to say which group that row was seen in. Comparing scopes against it would
				// fail every restore in a grouped list, which is the selection quietly jumping to the top.
				if (IsKeyOnlyAnchor() || o->IsKeyOnlyAnchor())
					return m_rowKey == o->m_rowKey;
				return m_rowKey == o->m_rowKey && m_groupPath == o->m_groupPath;
			}
			return m_nodeValues == o->m_nodeValues;
		}
		// …and the number two equal rows share, read off what IsEqualTo compares: a row in memory is its pointer, a
		// heading its paths, a base row its KEY alone — a restore stub knows no more and must land on the row.
		virtual size_t GetIdentityHash() const override {
			if (!m_selfContained)
				return ibDataViewObject::GetIdentityHash();
			if (m_heading)
				return static_cast<size_t>(ibHashCombine(ibValueSeqHash()(m_groupPath), ibValueSeqHash()(m_subPath)));
			return m_rowKey.empty() ? 0 : ibValueSeqHash()(m_rowKey);
		}

		// Detached state — a model-linked storage row is attached while `m_valueTable` is set (base Clear /
		// Remove null it on a row that may outlive the model via refcount-pinning by an ibDataViewItem held
		// elsewhere — selection cache, ReturnLine). A self-contained composer copy (m_selfContained: holds value
		// copies, m_valueTable null) is ALWAYS attached. Script reads/writes via ReturnLine consult this to
		// refuse on dead rows.
		virtual bool IsAttached() const override { return m_valueTable != nullptr || m_selfContained; }

		ibComposerNode() :
			m_valueTable(nullptr), m_nodeValues() {
		}

		ibComposerNode(const ibComposerNode& tableRow) :
			m_valueTable(tableRow.m_valueTable), m_nodeValues(tableRow.m_nodeValues),
			m_groupPath(tableRow.m_groupPath), m_subPath(tableRow.m_subPath),
			m_heading(tableRow.m_heading), m_rowKey(tableRow.m_rowKey),
			m_resolvedValues(tableRow.m_resolvedValues != nullptr ? std::make_unique<ibRowMetaValues>(*tableRow.m_resolvedValues) : nullptr),
			m_container(tableRow.m_container), m_selfContained(tableRow.m_selfContained),
			m_compositionAttr(tableRow.m_compositionAttr != nullptr ? std::make_unique<ibCompositionRowAttr>(*tableRow.m_compositionAttr) : nullptr),
			m_compositionAttrKnown(tableRow.m_compositionAttrKnown) {
		}

		// --- composer-fetch ctors (out-of-line: they need ibBackendQueryable's full type / are non-trivial) ---
		// DETAIL row (a DB-list fetch copy): the L5 driver row's metaId->value pairs become m_nodeValues as they are;
		// `container` = the driver row's hasChildren (a drillable folder in a parent-ref tree — the SAME node
		// serves a flat list AND a hierarchy); `rowKey` = the source's primary-key values (DB-list identity /
		// FindRowValue match key). Self-contained copy (IsAttached -> true; the fetch is const, no const_cast).
		// ⭐ `scope` = the rungs it stands under, and it is what makes a folder inside a grouping possible: the
		// node carries where it is without claiming to be a heading. Empty for an ungrouped list.
		explicit ibComposerNode(ibRowMetaValues values,
			bool container = false, std::vector<ibValue> rowKey = {},
			std::vector<ibValue> scope = {});
		// STUB row (FindRowValue selection-restore): carries ONLY the row-key the caller navigates to, so the
		// control matches it against a freshly-fetched row by row-key.
		explicit ibComposerNode(std::vector<ibValue> rowKey);
		// GROUP-drill row (RunComposerPage grouping branch): the dimension-value path root->this (so children
		// re-fetch scoped, dim==value per drilled level) + a container flag so the view renders it drillable.
		// `subPath` = the folder chain inside a hierarchy rung; empty for an ordinary grouping heading.
		ibComposerNode(ibRowMetaValues values, const std::vector<ibValue>& groupPath, bool container,
			std::vector<ibValue> subPath = {});
		// …AND WHAT ITS CONDITIONAL APPEARANCE DRAWS IT WITH, taken from the fetch's row as it is — the pointer moves,
		// nothing is converted or copied (see m_compositionAttr). Null where no rule held — and that is the answer
		// (m_compositionAttrKnown).
		void TakeCompositionAttr(std::unique_ptr<ibCompositionRowAttr> attr) {
			m_compositionAttr = std::move(attr);
			m_compositionAttrKnown = true;
		}

		// ⭐⭐ WHERE THIS NODE STANDS — the dimension values of the rungs above it, root->this. A GROUP node's
		// own value is the last of them; a ROW's path is the scope it was fetched under and stops above it.
		// RunComposerPage reads the browsed parent's path to scope the next fetch (dim == value per drilled rung).
		//
		// 🛑 IT USED TO ANSWER TWO QUESTIONS — "where am I" AND "am I a heading" — and the second one is what
		// made a tree inside a grouping impossible to express: a folder standing inside a group must CARRY
		// that scope (so drilling it re-enters at the right rung) while being a ROW, not a heading. One
		// member, two questions, so saying the first forced the second. Same shape as the sheet's rung-vs-indent
		// (one number for "which level's settings" and "how far to indent"), and the same cure: two facts.
		const std::vector<ibValue>& GetGroupPath() const { return m_groupPath; }
		bool IsGroup() const { return m_heading; }

		// ⭐⭐ …AND WHERE IT STANDS **INSIDE** ITS RUNG. A rung that unfolds a hierarchy recurses within
		// itself — a folder holds folders, all of them the same rung — so "which rung" and "how deep in
		// its tree" are two facts, exactly as they are on the printed sheet (rung vs indent). The rung is
		// counted by `m_groupPath`, which a folder does NOT extend: a folder is structure, so drilling it
		// stays on the rung, while an ELEMENT carries its value there and drilling it moves to the next.
		//
		// 🛑 WITHOUT THIS a tree over a field OTHER than the source's own reference showed its top level
		// and then jumped to the next grouping when opened — the sub-folders were unreachable, because
		// descending was the only thing a single number could mean.
		const std::vector<ibValue>& GetSubPath() const { return m_subPath; }

		// GROUP caption (self-described, model-free): the node folds by a dimension VALUE — hand back that value's
		// PRESENTATION so the front paints it as the spanning group caption. The node's OWN (deepest) dimension
		// value is m_groupPath.back(); a detail / key-only node has no group path → false (base default), so the
		// front keeps per-column rendering.
		virtual bool GetGroupCaption(ibString& caption) const override {
			if (!m_heading)
				return false;
			// ⭐ THE CAPTION IS THIS NODE'S OWN VALUE, and it lives in whichever of the two facts holds
			// its place: a FOLDER inside a rung does not extend the rung's path — its position is the
			// sub-chain — so read only the path, such a node had no caption at all and the front drew its
			// value as an ordinary cell in its own column instead of a heading across the row (Max,
			// 2026-08-30, from the rendering: *"it does not see it as a grouping — it is not at the front"*).
			const std::vector<ibValue>& own = !m_subPath.empty() ? m_subPath : m_groupPath;
			if (own.empty())
				return false;
			caption = own.back().GetString();
			return true;
		}

		// Source primary-key value(s) — the row's stable identity. A FindRowValue restore STUB carries ONLY this
		// (no node values); RunComposerPage resolves the rest of its sort tuple by a point lookup on this key.
		const std::vector<ibValue>& GetRowKey() const { return m_rowKey; }
		bool IsKeyOnlyAnchor() const { return m_nodeValues.empty() && !m_rowKey.empty(); }

		/////////////////////////////////////////////////////////////////////////////

		// 🛑 A FORWARDING REFERENCE THAT DID NOT FORWARD. `variant` is named, so inside the function
		// it is an LVALUE whatever it was bound from — `insert_or_assign(id, variant)` therefore
		// COPIED even a temporary handed in to be consumed. Every caller passing a freshly built
		// value paid a copy of a refcounted `ibValue` for nothing, and the signature said the
		// opposite of what the body did.
		template <class varType>
		inline void AppendTableValue(const ibModelId& id, varType&& variant) {
			m_nodeValues.insert_or_assign(id, std::forward<varType>(variant));
		}
		inline ibValue& AppendTableValue(const ibModelId& id) { return m_nodeValues[id]; }

		/////////////////////////////////////////////////////////////////////////////

		const ibRowMetaValues& GetTableValues() const { return m_nodeValues; }

		/////////////////////////////////////////////////////////////////////////////

		// Mirror an edited cell into m_nodeValues + notify the owning model. A RAM list edits its LIVE storage
		// rows THROUGH this (m_valueTable set → the storage IS the displayed row), so the edit lands directly; a
		// DB-list COPY node (self-contained, m_valueTable null) just mirrors into the copy for the inline editor
		// (the grid is read-only — a real edit goes via the object form). Out-of-line (non-trivial).
		// ⚠ EXPORTED BY ITSELF: a class nested in a BACKEND_API class is not exported with it on MSVC, and this one
		// is defined out of line (tabularModel.cpp) — a caller outside the backend (test_tabularEnumPersist) did not link.
		BACKEND_API virtual bool SetValue(ibModelId col, const ibValue& variant, bool notify = false);

		bool SetValue(ibModelId col, const ibVariant& variant, bool notify = false) {
			try {
				ibValue& cValue = m_nodeValues.at(col);
				std::vector<ibValue> listValue;
				if (cValue.FindValue(variant.GetString(), ibChoiceCondition(), listValue)) {
					const ibValue& cFoundedValue = listValue.at(0);
					if (notify && m_valueTable != nullptr && cValue != cFoundedValue)
						m_valueTable->RowValueChanged(this, col);
					// Plain assignment, not .SetValue(): a reference-kind cell (a chosen-or-not EnumRef,
					// a Catalog/DocumentRef) is TYPE_REFFER over an object that is ALWAYS constructed
					// read-only (ibValueReferenceDataObject's identity is immutable; re-choosing REPOINTS
					// the cell, it does not edit the object in place). .SetValue() on a TYPE_REFFER value
					// forwards into that object (`m_pRef->SetValue(...)`) and raised "Attempt to assign a
					// value to a write-denied variable" the moment a grid cell committed a reference pick —
					// every time, for any reference type, with the edit never reaching the row (#482).
					// operator=() repoints the wrapper itself instead, which is what a cell swap means here.
					cValue = cFoundedValue;
				}
				return true;
			}
			catch (std::out_of_range&) {
			}
			return false;
		}

		bool IsEmptyValue(ibModelId col) const {
			auto iterator = m_nodeValues.find(col);
			if (iterator == m_nodeValues.end())
				return true;
			const ibValue& cValue = m_nodeValues.at(col);
			return cValue.IsEmpty();
		}

		bool HasColumnValue(ibModelId col) const {
			return m_nodeValues.find(col) != m_nodeValues.end();
		}

		void EraseValue(ibModelId col) {
			auto iterator = m_nodeValues.find(col);
			if (iterator != m_nodeValues.end())
				m_nodeValues.erase(col);
		}

		// (CompareRow GONE — the in-memory RAM sort it drove is replaced by L5 composer ORDER BY.)

		////////////////////////////////////////////////////////////////////////

		const ibValue& GetTableValue(ibModelId col) const {
			return m_nodeValues.at(col);
		}

		////////////////////////////////////////////////////////////////////////

		bool GetValue(ibModelId col, ibVariant& variant) const {
			try {
				variant = GetTableValue(col);
				return true;
			}
			catch (std::out_of_range&) {
				return false;
			}
		}

		// --- STORAGE value-tree ("a list = a tree without children", Max) + DISPLAY-parent (composer-set) --------
		// The node carries STORAGE children (m_children, downward) — a flat row just never gets any — AND a
		// DISPLAY-parent the composer stamps per slice (m_parent). IsContainer is the composer's slice FLAG (below),
		// NOT has-children. The dtor releases the held display-parent (DecRef) and frees owned storage children
		// (DecRef); empty vectors make both no-ops. A COPY inherits neither (a fresh row owns nothing).
		virtual ~ibComposerNode() {
			SetDisplayParent(nullptr);   // release the held display-parent
			for (ibComposerNode* child : m_children)
				if (child != nullptr) { child->m_valueTable = nullptr; child->DecRef(); }
		}

		// Container-ness is the COMPOSER's slice call, carried as a flag (m_container): a GROUP level / a folder
		// the composer laid out hierarchically. It is NOT "has storage children" — the same storage row is a leaf
		// in a FLAT slice and an expander in a HIERARCHICAL slice; the composer decides per slice and sets the flag.
		virtual bool IsContainer() const override { return m_container; }

		// DISPLAY-parent — the node the COMPOSER fetched this one a level under (a grouped detail → its group; a
		// top-level / flat row → null). The COMPOSER sets it per slice (SetDisplayParent), so it follows the CURRENT
		// arrangement and toggles with group↔flat. Held as a MANUALLY-refcounted strong ref (IncRef/DecRef): it does
		// NOT dangle (the parent stays alive while a child points at it) and does NOT cycle (a backend group holds no
		// children — the slice tree lives on the control). GetParentItem lets the frontend walk the slice upward.
		virtual ibDataViewItem GetParentItem() const override {
			return m_parent ? ibDataViewItem(m_parent) : ibDataViewItem();
		}
		void SetDisplayParent(ibComposerNode* parent) {
			if (parent == m_parent) return;
			if (parent != nullptr)   parent->IncRef();
			if (m_parent != nullptr) m_parent->DecRef();
			m_parent = parent;
		}

		std::vector<ibComposerNode*>& GetChildren() { return m_children; }
		ibComposerNode* GetChild(unsigned int n) const { return m_children.at(n); }
		unsigned int GetChildCount() const { return static_cast<unsigned int>(m_children.size()); }

		bool Append(ibComposerNode* child, bool notify = true) {
			child->m_valueTable = m_valueTable;
			m_children.emplace_back(child);
			if (notify && m_valueTable != nullptr &&
				!m_valueTable->m_modelProvider->ItemAppended(ibDataViewItem(this), ibDataViewItem(child))) {
				child->m_valueTable = nullptr;
				m_children.pop_back();
				return false;
			}
			return true;
		}

		bool Insert(ibComposerNode* child, unsigned int n, bool notify = true) {
			child->m_valueTable = m_valueTable;
			auto it = m_children.insert(m_children.begin() + n, child);
			if (notify && m_valueTable != nullptr &&
				!m_valueTable->m_modelProvider->ItemInserted(ibDataViewItem(this), ibDataViewItem(child))) {
				child->m_valueTable = nullptr;
				m_children.erase(it);
				return false;
			}
			return true;
		}

		bool Remove(ibComposerNode* child, bool notify = true) {
			auto it = std::find(m_children.begin(), m_children.end(), child);
			if (notify && m_valueTable != nullptr &&
				!m_valueTable->m_modelProvider->ItemDeleted(ibDataViewItem(this), ibDataViewItem(child)))
				return false;
			if (it != m_children.end())
				m_children.erase(it);
			child->m_valueTable = nullptr;
			child->DecRef();
			return true;
		}

		// --- FLUENT RAM builder ------------------------------------------------------------------------------
		// Chain row construction over the RAM value-tree: node.AddRow().Set(col, v).Set(col2, v2)…. Set / AddRow
		// return a node REFERENCE so the chain flows; AddRow appends a CHILD row under this node (a STORAGE
		// value-tree level — downward links only; no per-op notify, a batch build resets the view once at the end).
		ibComposerNode& Set(const ibModelId& col, const ibValue& val) { SetValue(col, val, false); return *this; }
		ibComposerNode& AddRow() {
			ibComposerNode* child = new ibComposerNode();
			Append(child, false);   // → m_children (Append sets the child's model back-link)
			return *child;
		}

		// (node-level recursive SortChildren removed — only the deleted RamTreeBase used it; the in-memory
		//  RAM sort it would have driven is gone too, replaced by the L5 composer ORDER BY over the RAM queryable.)

	private:
		// The model (ibValueModel) + the RAM value-storage (ibRamValueStorage, which OWNS the RAM nodes) reach
		// the node's internals to set/clear m_valueTable on attach/detach + read cells for filter/sort.
		friend class ibValueModel;
		friend class ibRamValueStorage;
	protected:
		// const — the node only READS its model link (IsAttached) and pokes the const notifier
		// (RowChanged/RowValueChanged); it NEVER mutates the model through it, so a const fetch path hands a
		// node the model with no const_cast. The model's own (non-const) RAM ops set/clear it via the friend grant.
		const ibValueModel* m_valueTable;
		ibRowMetaValues m_nodeValues;
		// DISPLAY-parent — the slice node this row was fetched a level under (the COMPOSER sets it via
		// SetDisplayParent; null = top-level). MANUALLY refcounted (IncRef/DecRef) so it neither dangles nor leaks
		// beyond the slice; released in the dtor / on re-set.
		ibComposerNode* m_parent = nullptr;
		// STORAGE value-tree children (downward). Empty for a flat row; populated for a folder / built subtree.
		// The COMPOSER reads these to lay out the flat / hierarchical display slice.
		std::vector<ibComposerNode*> m_children;
		// --- composer-fetch identity (set by the composer ctors; inert on a plain RAM storage row) ------------
		std::vector<ibValue> m_groupPath;                         // WHERE it stands: the rungs above it, root->this (a heading's own value is the last)
		std::vector<ibValue> m_subPath;                           // …and how deep INSIDE its rung: the folder chain of a hierarchy rung
		bool                 m_heading = false;                   // WHAT it is: a grouping's heading, as opposed to a row standing under one
		std::vector<ibValue> m_rowKey;                            // DB-list / stub identity: source primary-key value(s)
		std::unique_ptr<ibRowMetaValues> m_resolvedValues;        // …and the row that key read to (ResolveAnchorByKey(item)): null until asked, empty on a miss
		bool m_container = false;                                 // drillable group level / folder — OR'd with !m_children.empty()
		bool m_selfContained = false;                             // composer copy (value copies, m_valueTable null) — IsAttached -> true
		// ⭐ …AND WHAT ITS CONDITIONAL APPEARANCE DRAWS IT WITH — the composition's own structure, the row's and each
		// column's under the id its value is filed under (beside m_nodeValues), moved in from the fetch as it is; the
		// grid is handed its widget's attribute made from it when it asks (ibValueModel::GetAttrByRow). A row the
		// walk never read (a table in memory, a crumb above a folder) is asked of by its model.
		// ⚠ NULL WHERE NO RULE HELD — a node of a list with no conditional appearance carries nothing for it, not
		// even an empty map (Max, 2026-09-30: "no conditional appearance, nothing to count").
		std::unique_ptr<ibCompositionRowAttr> m_compositionAttr;
		// ⭐ …AND WHETHER THAT IS THE ANSWER — the walk read this row against the rules (TakeCompositionAttr), so a
		// null m_compositionAttr says "none held" rather than "nobody asked". Its model then asks nothing: before this,
		// every row the walk had found
		// no rule for was asked again, per visible cell, twice, with the rules made ready each time (2026-09-30: "a list
		// with a conditional appearance is noticeably slower").
		bool m_compositionAttrKnown = false;

		// THE ATTRIBUTE OF ONE COLUMN — its own, else the row's; null where the row carries none. (Composition in the
		// name, as the model's GetCompositionAttrByRow: a model's plain Attr is the grid's widget attribute.)
		const ibCompositionAttr* GetCompositionAttr(const ibModelId& id) const {
			if (m_compositionAttr == nullptr)
				return nullptr;
			const auto own = m_compositionAttr->m_columns.find(id);
			return own != m_compositionAttr->m_columns.end() ? &own->second : &m_compositionAttr->m_line;
		}
		bool HasCompositionAttr() const { return m_compositionAttr != nullptr; }
		bool IsCompositionAttrKnown() const { return m_compositionAttrKnown; }
	};

	// The universal node IS the tree node — a list is just a childless one. The historical ibValueTreeNode
	// name now aliases it so legacy tree code keeps compiling while the parallel class is gone.
	using ibValueTreeNode = ibComposerNode;

public:

	// (ctor / dtor are ibValueModel's — the dtor Clears the RAM rows then DecRefs the provider, in tabularModel.cpp.)

	/////////////////////////////////////////////////////////

	// (Row count / row access GetRowCount / GetItem are ibTabularDataObject's, GetRow is declared LOWER — virtual
	// DB-defaults: a DB model has NO stored rows; ibValueModelStorage overrides them to read its ibRamValueStorage.)

	/////////////////////////////////////////////////////////

	// Notification helpers — drive the ItemChanged / ValueChanged
	// hook from anywhere a row mutation happens (Set / write-through
	// from script).  No storage dependency, lives on the base.
	// const: a notification POKES the view provider (ItemChanged / ValueChanged) and bumps the view
	// generation — it does NOT mutate the model's logical state, so a node holding a `const` model link
	// (the composer/dynamic-list const fetch path builds rows with a const `this`) can notify with NO
	// const_cast. BumpViewGeneration is const too (m_viewGeneration is mutable).
	void RowChanged(ibComposerNode* item) const {
		BumpViewGeneration();   // a row's values changed -> the filtered/sorted view may differ
		m_modelProvider->ItemChanged(ibDataViewItem(item));
	}

	void RowValueChanged(ibComposerNode* item, ibModelId col) const {
		BumpViewGeneration();   // a cell changed -> filter membership / sort order may differ
		m_modelProvider->ValueChanged(ibDataViewItem(item), col);
	}

	// Narrow structural notifies for a SINGLE top-level row mutation — the RAM value-storage's
	// Add / Insert / Remove drive these. Fire the SPECIFIC ItemAppended / ItemInserted / ItemDeleted event
	// (NOT the heavy NotifyReset) so the view positions AND selects the mutated row in place: the desktop
	// control's DoItemInserted ends with Select(item), and its grouped / keyed path re-fetches with the row
	// as the restore anchor — either way focus lands on the new row. NotifyReset re-fetches the page without
	// moving the selection onto the new row, so Add / Copy / Insert left the highlight on the source row.
	// The storage rows are the root's DIRECT children (top-level), so the parent item is the invisible root =
	// an empty ibDataViewItem — the same convention the wx index / virtual-list models use
	// (ItemInserted(ibDataViewItem(), item)). notify=false (silent batch build / LoadData) just bumps the
	// view generation, matching the old NotifyStructuralChange(false) branch.
	// CONST — the notify touches only the mutable view generation + the provider (through the pointer), never the
	// model's own state; so a whole-list RAM SNAPSHOT can drive them from a const fetch (silent, notify=false).
	void NotifyRowAppended(ibComposerNode* item, bool notify) const {
		BumpViewGeneration();
		if (notify && m_modelProvider != nullptr)
			m_modelProvider->ItemAppended(ibDataViewItem(), ibDataViewItem(item));
	}
	void NotifyRowInserted(ibComposerNode* item, bool notify) const {
		BumpViewGeneration();
		if (notify && m_modelProvider != nullptr)
			m_modelProvider->ItemInserted(ibDataViewItem(), ibDataViewItem(item));
	}
	void NotifyRowDeleted(ibComposerNode* item, bool notify) const {
		BumpViewGeneration();
		if (notify && m_modelProvider != nullptr)
			m_modelProvider->ItemDeleted(ibDataViewItem(), ibDataViewItem(item));
	}

	/////////////////////////////////////////////////////////

		// derived classes should override these methods instead of
	// {Get,Set}Value() and GetAttr() inherited from the base class
	virtual void GetValueByRow(ibVariant& variant,
		const ibDataViewItem& row, ibModelId col) const = 0;

	virtual bool SetValueByRow(const ibVariant& variant,
		const ibDataViewItem& row, ibModelId col) = 0;

	// ⭐ A ROW'S CONDITIONAL APPEARANCE, handed to the grid as the attribute it draws with — converted, value for value,
	// from the composition's structure GetCompositionAttrByRow answers with: the one the walk made and the fetch moved
	// onto the node (ibComposerNode::GetAttr), or, for a row that carries none (a table in memory, a heading folded in
	// memory), the rules of this model's setting asked of the row now, by the walk's own reading of them
	// (ibCompositionSayRules): the line's, then the column's own over it. Every model whose rows are composer nodes
	// answers it here; one that draws otherwise overrides it.
	virtual bool GetAttrByRow(const ibDataViewItem& row, ibModelId col, ibDataViewItemAttr& attr) const;
	// …and whether the row has one to ask at all — its node carries one, or the setting declares a rule. Asked first,
	// so a list with no conditional appearance builds nothing per cell for it.
	bool HasAttrByRow(const ibDataViewItem& row) const;
	// …and what it draws a cell with in the composition's own structure (ibCompositionAttr) — what the grid's attribute
	// is converted from, and what the cell's text is read off (GetValue).
	bool GetCompositionAttrByRow(const ibDataViewItem& row, ibModelId col, ibCompositionAttr& attr) const;

	virtual bool IsEnabledByRow(const ibDataViewItem& /*row*/,
		ibModelId /*col*/) const {
		return true;
	}

#pragma region _data_model_h_

	// THE data accessors (the provider forwards here). They forward to the GetValueByRow/SetValueByRow
	// extension points. Declared FRESH on the single model (the former pure ibValueModel::GetValue/… are gone
	// — these concrete versions took their place), so no `override`.
	// …and what the cell SAYS under its conditional appearance — its text (GetCompositionAttrByRow), laid over
	// what GetValueByRow read. Only what it shows: the row is untouched.
	virtual void GetValue(ibVariant& variant,
		const ibDataViewItem& item, ibModelId col) const;

	virtual bool SetValue(const ibVariant& variant,
		const ibDataViewItem& item, ibModelId col) {
		return SetValueByRow(variant, item, col);
	}

	// The VALUE forms, which these cell accessors would otherwise hide. A model IS an ibValue, and
	// ibValue declares GetValue(bool)/SetValue(const ibValue&); a same-named member here removes them
	// from lookup on every model, so `model.GetValue()` would silently stop resolving. Different
	// parameter counts — nothing becomes ambiguous, the names simply stay reachable.
	using ibValue::GetValue;
	using ibValue::SetValue;

	virtual bool GetAttr(const ibDataViewItem& item, ibModelId col,
		ibDataViewItemAttr& attr) const {
		return GetAttrByRow(item, col, attr);
	}

	virtual bool IsEnabled(const ibDataViewItem& item, ibModelId col) const {
		return IsEnabledByRow(item, col);
	}

	// Children query: DB-backed concretes pull rows via Get*Fetch;
	// the base default returns 0 (inherited from ibValueModel), so
	// no override is needed here for the non-RAM tier.

	// The DISPLAY-parent the COMPOSER put on the node (SetDisplayParent) when it laid out the current slice — a
	// grouped detail → its group, a top-level / flat row → null. The node carries it (manually refcounted), the
	// composer owns it; the model just surfaces it.
	virtual ibDataViewItem GetParent(const ibDataViewItem& item) const {
		return item.IsOk() ? item.GetParentItem() : ibDataViewItem();
	}

	// Set a fetched node's DISPLAY-parent = the node it was fetched a level UNDER (the composer's arrangement).
	// Takes the current node + the parent to set — nothing more. DEFAULT: cast BOTH sides to our one node type; if
	// the item IS a composer node, assign the parent (SetDisplayParent, which bumps the refcount; null = top-level,
	// which also releases a stale parent from a previous slice). VIRTUAL so a model can OVERRIDE it to record
	// kind-specific info on the node (a folder marker, …). RunComposerPage calls it per fetched node at its tail.
	virtual void SetItemParent(const ibDataViewItem& item, const ibDataViewItem& parent) const {
		ibComposerNode* node = GetViewData<ibComposerNode>(item);
		if (node == nullptr)
			return;
		ibComposerNode* parentNode = (parent.IsOk() && !(parent == s_constIgnoreParent))
			? GetViewData<ibComposerNode>(parent) : nullptr;
		node->SetDisplayParent(parentNode);
	}

	// Extract this item's identity KEY — the ONE object the command layer feeds into a form / lookup (open, copy,
	// edit, choose). Each model casts the item to its node and builds the key from whatever it holds: a DB cursor
	// reads its primary-key reference (guid), a register reads its dimensions (composite), a RAM/base model has no
	// key. VIRTUAL so every list / dynamic-list / register implementation decides its own key from the item —
	// a global facade over "which value identifies this row". DEFAULT: no key (empty).
	virtual ibUniqueKey GetItemKey(const ibDataViewItem& item) const;

	virtual bool IsContainer(const ibDataViewItem& item) const {
		if (!item.IsOk())
			return true;   // the invisible root always has children
		// A row may be a CONTAINER node — a GROUP level (grouping drill) or a folder in a parent-ref
		// hierarchy: route to the node's own IsContainer() so the SAME flat-table model renders a tree
		// when the fetch returns container nodes (driver hasChildren → composer node container flag). A
		// plain detail row reports false → leaf (unchanged for flat lists; FIXES the grouping drill, where
		// the group nodes used to report non-container and so never offered an expander).
		if (const ibComposerNode* node = GetViewData<ibComposerNode>(item))
			return node->IsContainer();
		return false;
	}

	// override sorting to always sort branches ascendingly
	virtual int Compare(const ibDataViewItem& item1, const ibDataViewItem& item2,
		ibModelId col, bool ascending) const {

		ibASSERT(item1.IsOk() && item2.IsOk());

		// Sorting is L5 — the composer applies the ORDER BY in the fetch, and HasDefaultCompare() is false so
		// wxDVC never drives sorting through here. This override stays only to give a STABLE total order to a
		// direct caller; the per-field value compare (the old ibSortModel / GetSortModels loop) is gone with
		// the model-side sort store.
		const std::uintptr_t id1 = reinterpret_cast<std::uintptr_t>(item1.GetId()),
			id2 = reinterpret_cast<std::uintptr_t>(item2.GetId());
		const int order = (id1 > id2) - (id1 < id2);   // the sign: on 64 bits the difference does not fit an int
		return ascending ? order : -order;
	}

	// (HasDefaultCompare() — declared once up in this class: false, so wxDVC leaves ordering to the composer
	// ORDER BY; the model rebuilds on sort change via BeforeReset/AfterReset.)

	// TREE BY DEFAULT (Max): every model is a potential tree (a flat list is just one with no children), so
	// the base no longer claims to be a flat wx list model — wxDVC asks GetParent / IsContainer and renders
	// expanders whenever a row reports children. IsListModel()/IsVirtualListModel() inherit ibValueModel's
	// false; the old "list model = true" fast-path override is gone (it was the table/tree split).

	// --- RAM-backed storage (FOLDED from ibValueModelStorage) -------------------------------------
	// Concrete RAM models (tabular section / table of values / record set) own their rows in m_nodeValues; DB-backed
	// concretes (catalog / register / enum list) keep it EMPTY and page from the cursor. ONE model class now
	// (Max: "ibValueModel remains the only one") — the storage lives here, simply unused by the DB tier.

	virtual bool IsEmpty() const { return GetRowCount() == 0; }

	// The source hook. A DB model overrides it to return its metaobject / register queryable (feeds keyset
	// paging + HasKeyedRows). A RAM model does NOT override it — it has no queryable (the RAM composer reads
	// ibRamValueStorage directly), so it inherits this null default (→ HasKeyedRows false → restore-by-index).
	// Held by the caller for as long as it reads (ibQueryableSourceDescriptor::CreateQueryable).
	virtual std::shared_ptr<const ibBackendQueryable> GetSourceQueryable() const { return nullptr; }

	// The FOLDER-flag display column of a hierarchical LIST: folder rows render as drillable containers even when
	// EMPTY (the folder convention). The DB level-fetch reports hasChildren=false for every row (dataComposer's flat
	// path), so this is the ONLY folder signal the tree has. Handed to the LIST at creation (ibCreateHierarchyList)
	// — a display concern of the hierarchical list, NOT a queryable accessor. Null = not a folder hierarchy.
	virtual std::shared_ptr<const ibBackendQueryColumn> GetFolderDisplayColumn() const { return nullptr; }

	// THE ROWS CHANGED WHERE THEY STAND — moved, cleared, written past the model, a table of a setting read again: the
	// views read them again (Cleared) and keep the group they stand in. ANOTHER SET of rows — a setting replaced, a
	// filter or a sort added, a new order — is RefetchAll, a reset: read from the top, the group drilled into left. The
	// two had one body, and a row moved in a table in the Hierarchical view put its reader back at the top (2026-12-01).
	// CONST (touches only the mutable view generation + the provider) so the RAM snapshot's Clear can run in a const fetch.
	void NotifyReset() const {
		BumpViewGeneration();
		if (m_modelProvider)
			m_modelProvider->Cleared();
	}

	// Structural-change notify hook the RAM value-storage calls after Add/Insert/Remove/Clear on the nodes: a
	// visible batch re-fetches the page (NotifyReset — the view holds fresh nodes each fetch), a silent batch
	// (notify=false) just bumps the view generation. (Public so ibRamValueStorage, which owns the nodes, drives it.)
	void NotifyStructuralChange(bool notify) const { if (notify) NotifyReset(); else BumpViewGeneration(); }

	// --- row access (source-agnostic query; base default = DB tier: NO stored rows) ------------------------
	// A DB model reads dynamically from the cursor and has NO stored rows, so these return empty; ibValueModelStorage
	// OVERRIDES them to read its ibRamValueStorage. (Kept virtual on the base so IsEmpty / the display resolve
	// polymorphically.) GetRowCount / GetItem are the table's own, ibTabularDataObject's — a row walk asks any table.
	virtual long GetRow(const ibDataViewItem& /*item*/) const { return ibNOT_FOUND; }

	// THE ROW'S STATE PICTURE — asked by the control once per row, drawn at the start of its first column
	// (ibDataViewModel::GetRowPicture; the provider forwards here). The model that knows what its rows are
	// answers — a dynamic list asks its source, which reads the row's cells; a model whose rows have no state
	// (a table of values, a tabular section) answers 0 and nothing is drawn.
	virtual ibPictureId GetRowPicture(const ibDataViewItem& /*item*/) const { return 0; }

#pragma endregion
};

// ===========================================================================================
//  MODEL SPLIT BY DATA SOURCE — abstract ibValueModel + ibValueModelCursor (queryable) / ibValueModelStorage (rows)
// ===========================================================================================
// ibValueModel is ABSTRACT (GetModelComposer + RunComposerPage are pure-virtual). A model is one of TWO KINDS,
// by where its DATA comes from — NOT by display shape (a list / tree is just a fetch that returns children or
// not, on either kind):
//   * ibValueModelCursor  — source = a DB queryable; holds an ibDataDBComposer; its fetch renders SQL, keyset-pages
//     the result, and wraps each row in a COPY node (hierarchy drill via grouping / parent-ref tree).
//   * ibValueModelStorage — source = its own LIVE in-memory rows; holds an ibDataRamComposer that holds THIS model /
//     node directly and reads it in place (no queryable); its fetch returns the LIVE storage rows.
// The SHARED machinery — the universal ibComposerNode node, the display dispatch, columns, the list-settings
// facade, ResolveAnchorByKey, Get*Fetch — stays on the base. The RAM node STORAGE is NOT on the base: a DB model
// has none (dynamic cursor reads), a RAM model owns an ibRamValueStorage. The historical aliases point each
// former subclass at its kind (RAM tables → Ram, DB lists / trees → Db), so `: public ibValueModel*Base` reparents free.

// ibRamValueStorage — the RAM analog of a queryable: a flat/tree table that OWNS the live nodes (refcounted) +
// references the model's column collection. ibValueModelStorage owns one; ibDataRamComposer sources from it (FromStorage)
// and reads the nodes IN PLACE for filter / sort / group. Mutations take the MODEL (for the view notify) — the
// storage does NOT hold the model, so the composer reading it never reaches the model. NOT an ibBackendQueryable
// (a sibling RAM source). (A node's OWN m_nodeValues is its cell map; THIS owns the node ARRAY.)
// The RAM value-storage — the RAM analog of a queryable. It does NOT keep a parallel node vector: it holds a
// single ROOT node, and the rows ARE the root's CHILDREN ("the list lives inside the root", Max). A flat list
// is a root of leaf children; a value-TREE is children that carry their own children ("children as a bonus"). The
// node (ibComposerNode) is ALREADY a tree — its own m_children / Append / Remove / GetChild ARE the storage,
// so there is exactly ONE node class and ONE tree. The root is a synthetic handle: never displayed, never a row's
// display-parent (a row's m_parent is the DISPLAY-parent the COMPOSER stamps per slice, orthogonal to storage
// membership — the root only OWNS the rows via m_children). Its dtor cascades DecRef into every child, so the
// whole tree frees itself with no per-node bookkeeping here.
class BACKEND_API ibRamValueStorage
{
public:
	using Row = ibValueModel::ibComposerNode;

	// --- read (the composer's source — the top-level rows are the root's children) ---
	long  RowCount() const { return static_cast<long>(m_root.m_children.size()); }
	Row*  GetNode(long i) const { return (i >= 0 && i < RowCount()) ? m_root.m_children[static_cast<size_t>(i)] : nullptr; }
	ibDataViewItem GetItem(long i) const { Row* n = GetNode(i); return n ? ibDataViewItem(n) : ibDataViewItem(); }
	long  IndexOf(const Row* node) const {
		const std::vector<Row*>& kids = m_root.m_children;
		for (long i = 0; i < RowCount(); ++i) if (kids[static_cast<size_t>(i)] == node) return i;
		return ibNOT_FOUND;
	}
	// A node's cell (friend of the node → reads its value map directly).
	ibValue GetCell(long i, ibModelId col) const {
		const Row* n = GetNode(i);
		if (n == nullptr) return ibValue();
		const auto it = n->m_nodeValues.find(col);
		return it != n->m_nodeValues.end() ? it->second : ibValue();
	}
	// The ROOT node — the storage IS its children list. The model / composer walk the tree through it.
	Row&       Root()       { return m_root; }
	const Row& Root() const { return m_root; }

	// Column resolution for the composer (name → id) via the model's column collection (re-pointed each fetch).
	void     SetColumns(ibValueModel::ibValueModelColumnCollection* cols) const { m_columns = cols; }
	ibValueModel::ibValueModelColumnCollection* Columns() const { return m_columns; }
	ibModelId ColumnIdByName(const ibString& name) const;   // out-of-line (needs the column-collection type)

	// ⭐ ITS TREE — the RAM half of what a queryable answers (GetHierarchyColumn and the self-reference): which cell of
	// a row is its key and which holds its parent's key. A storage given none is flat (GetHierarchyColumn — ibNOT_FOUND).
	void     SetHierarchy(ibModelId keyColumn, ibModelId parentColumn) { m_keyColumn = keyColumn; m_parentColumn = parentColumn; }
	ibModelId GetPrimaryKeyColumn() const { return m_keyColumn; }
	ibModelId GetHierarchyColumn() const { return m_parentColumn; }

	// Field-path resolution over the stored rows (shared by the RAM composer's ComputeOrder AND the model's
	// grouping): SplitField cuts a path on '.' → HEAD storage column + dotted TAIL; ResolveField reads ONE row's
	// value, walking references down the tail (a reference cell IS-A source → GetSourceExplorer name→id →
	// GetValueByMetaId). Out-of-line (ResolveField needs the source-object type). See tabularModelRam.cpp.
	bool    SplitField(const ibString& path, ibModelId& headCol, std::vector<ibString>& tail) const;
	ibValue ResolveField(long row, ibModelId headCol, const std::vector<ibString>& tail) const;

	// --- mutation (the RAM model's ops; take the model for the view notify) — target the root's children ---
	// The model is CONST: notify=false just bumps the mutable view generation (BumpViewGeneration is const), so a
	// whole-list RAM SNAPSHOT (ibValueModelCursor, DynamicRead off) fills these from its CONST fetch — no const_cast.
	long AddValue(const ibValueModel* model, Row* node, bool notify = true) {
		ibASSERT(node); node->m_valueTable = model; m_root.m_children.emplace_back(node);
		model->NotifyRowAppended(node, notify); return RowCount() - 1;
	}
	long InsertValue(const ibValueModel* model, Row* node, unsigned int row, bool notify = true) {
		ibASSERT(node); node->m_valueTable = model;
		m_root.m_children.insert(m_root.m_children.begin() + row, node);
		model->NotifyRowInserted(node, notify); return row + 1;
	}
	bool RemoveValue(const ibValueModel* model, Row* node, bool notify = true) {
		std::vector<Row*>& kids = m_root.m_children;
		auto it = std::find(kids.begin(), kids.end(), node);
		if (it == kids.end()) return false;
		// ⭐ OUT OF THE TABLE, AND THEN SAID: whoever hears of it counts the rows that are left, and may add one — told before,
		// a form's handler counted the row still there (2026-12-28: "Goods (2)" over the one line left). The row itself is
		// alive meanwhile, and its fields are read: it is a row of no table once it is said.
		const ibDataViewItem removed(node);
		kids.erase(it); node->DecRef();
		model->NotifyRowDeleted(node, notify);
		node->m_valueTable = nullptr; return true;
	}
	void Clear(const ibValueModel* model, bool notify = true) {
		std::vector<Row*>& kids = m_root.m_children;
		if (kids.empty()) return;
		for (Row* n : kids) { n->m_valueTable = nullptr; n->DecRef(); }
		kids.clear();
		model->NotifyStructuralChange(notify);
	}
	void ClearRange(const ibValueModel* model, unsigned long from, unsigned long to, bool notify = true) {
		std::vector<Row*>& kids = m_root.m_children;
		if (from > kids.size() || to > kids.size() || from >= to) return;
		for (size_t i = from; i < to; ++i) { kids[i]->m_valueTable = nullptr; kids[i]->DecRef(); }
		kids.erase(kids.begin() + from, kids.begin() + to);
		model->NotifyStructuralChange(notify);
	}
	void Reserve(long n) { m_root.m_children.reserve(m_root.m_children.size() + static_cast<size_t>(n)); }

	// RE-SEAT ONE ROW — the only physical re-order there is, and only a table that OWNS its rows can have
	// it (a cursor's order comes from the read). `delta` is signed and CLAMPED, so a row already at the
	// top ignores an up-move instead of wrapping to the bottom. Nothing is created or dropped — the node
	// keeps its refcount and its identity, which is what lets the view put the cursor back on it: the RAM
	// focus restore matches by NODE POINTER, so the cursor travels WITH the row that moved.
	bool MoveValue(const ibValueModel* model, Row* node, int delta, bool notify = true) {
		std::vector<Row*>& kids = m_root.m_children;
		const long from = IndexOf(node);
		if (from == ibNOT_FOUND || delta == 0)
			return false;
		long to = from + delta;
		if (to < 0) to = 0;
		if (to >= RowCount()) to = RowCount() - 1;
		if (to == from)
			return false;
		kids.erase(kids.begin() + from);
		kids.insert(kids.begin() + to, node);
		model->NotifyStructuralChange(notify);
		return true;
	}

	// THE ROW'S PLACE AS A CELL — what a row carries into a table folded elsewhere (a rung that unfolds a hierarchy,
	// ibValueModel::RunStoragePage), so it comes back as the LIVE row. Outside every column's id: a column's is
	// positive, a query's own negative from -1 down.
	static constexpr ibQueryId kRowColumn = -0x7FFFFFFF;

private:
	mutable Row                                         m_root;              // the root — its children ARE the rows
	mutable ibValueModel::ibValueModelColumnCollection* m_columns = nullptr; // the model's columns (re-pointed per fetch)
	ibModelId                                            m_keyColumn    = ibNOT_FOUND;   // the row's own key
	ibModelId                                            m_parentColumn = ibNOT_FOUND;   // its parent's key; empty at the top
};

class BACKEND_API ibValueModelCursor : public ibValueModel
{
public:
	// The DB realisation — renders the settings to SQL over the source queryable. The concrete subclass ctor
	// binds it: GetModelComposer().FromSource(m_metaObject->GetQueryable()). COVARIANT return: a caller with the
	// DB static type gets ibDataDBComposer& directly (FromSource/FromText/RenderText, no cast); via the base it is
	// ibDataComposer&. NO node storage — a DB model reads dynamically from the cursor.
	ibDataDBComposer& GetModelComposer() const override { return m_composer; }

	// Bind the whole-list RAM SNAPSHOT's composer to its storage (used only when DynamicRead is off, see below).
	ibValueModelCursor() { m_snapshotComposer.FromStorage(&m_snapshot); }

	// Its rows are the base's, fetched anew with every update of the form it is shown in.
	virtual bool ReadSource() override { return true; }

	// DYNAMIC DATA READ — the safety toggle. TRUE (default): the list is a LIVE keyset cursor, paged from the DB one
	// batch at a time (the fast path, in-sync with concurrent writes). FALSE: the WHOLE result set is materialised
	// ONCE into an in-memory snapshot (ibRamValueStorage) and every fetch / scroll / group is served from RAM through
	// RunStoragePage — the fallback for when cursor paging misbehaves (a driver quirk, a pathological sort) or a
	// list is small and stability beats liveness. A subclass reads it off its own property (the dynamic list's
	// "DynamicRead"); the base default keeps every other cursor list live.
	virtual bool IsDynamicRead() const { return true; }

	// DB paged fetch: render → SQL → keyset page → COPY nodes; hierarchy drill. When IsDynamicRead() is false it
	// short-circuits to the whole-list RAM snapshot (EnsureSnapshot + WindowStoragePage). (Out-of-line in tabularModelDb.cpp.)
	unsigned int RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
		int count, ibFetchDirection dir, ibDataViewItemArray& out) const override;

	// The DB row key = its primary-key REFERENCE (guid). A register overrides this to build its composite from the
	// dimensions instead. (Out-of-line in tabularModelDb.cpp, where the queryable + reference value are in scope.)
	ibUniqueKey GetItemKey(const ibDataViewItem& item) const override;

	// The ancestor chain (immediate parent → … → root) of a row, so a Hierarchical / Tree view can drill down to a
	// selection sitting inside a sub-folder after a view-mode switch. The base is a stub (returns empty), so a DB
	// catalog lost a sub-folder selection on switch; here we walk the queryable's parent-ref column upward via a
	// point lookup per level. (Out-of-line in tabularModelDb.cpp.)
	void BuildAncestorBreadcrumb(const ibDataViewItem& fromRow, ibDataViewItemArray& out) const override;

protected:
	// Materialise the WHOLE result set into m_snapshot ONCE (DynamicRead off) — render the persistent filter + sort to
	// SQL (NO grouping, NO page limit), walk every row into a COPY node, AppendSilent it. Grouping/paging then happen
	// in RAM (RunStoragePage). Cheap re-check: it re-materialises only when the view generation moved (a refresh /
	// filter / sort change bumps it; a scroll does not), so a scroll reuses the snapshot and a settings change reloads
	// it. (Out-of-line in tabularModelDb.cpp — needs the queryable + driver.)
	//
	// It runs wherever the FETCH that reached it runs — which, when the fetch was
	// dispatched in the background, is a background session. Nothing here arranges
	// that: the whole read (page or snapshot) is one unit of work, and the thread
	// it happens on is the caller's decision, made once, at the fetch.
	void EnsureSnapshot() const;

	mutable ibDataDBComposer m_composer;   // the DB composer (bound to the queryable by the concrete subclass ctor)

	// ⭐⭐ THE PAGE JUST SERVED, HELD UNTIL THE NEXT ONE REPLACES IT — one generation, no more.
	//
	// A reference is an object with an identity, and the register hands out the LIVE one when asked
	// (ibReferenceRegistry::Find). "Live" means somebody is holding it: the page on screen holds its
	// own, and when that page is dropped the objects go with it. So consecutive pages shared nothing
	// — every fetch rebuilt the same counterparties and the same three currencies and read every row
	// again. MEASURED 2026-09-07: 24 page fetches, 25 distinct identities, 292 reads.
	//
	// Consecutive pages OVERLAP almost entirely — the same currencies on every row, counterparties
	// repeating within twenty — so holding the previous generation ACROSS the fetch is what turns
	// those reads into register hits. It is released the moment the new page takes its place, which
	// is also the bound: one page's worth, never a growing cache, and nothing survives a list closing.
	//
	// ⭐ AND IT HOLDS ITEMS, WHICH IS WHY THIS CODE NEED KNOW NOTHING ABOUT WHAT A ROW CONTAINS. The
	// item holds the node, the node holds the row, the row holds its own values — so one refcount per
	// row keeps a whole generation alive, and when the row finally dies it releases all of it itself.
	// A dynamic list joins several sources and a row may carry several references; which columns
	// those are is the list's business and never has to become this member's.
	mutable ibDataViewItemArray m_lastPage;

	// THE LAST GROUP LEVEL A FETCH FOLDED — where it stands and the rows it was folded into (RunComposerPage). A group
	// level comes back WHOLE and is windowed on this side, so the page above or below the one shown is in rows already
	// read: a scroll of the same level is served from them, the way the snapshot below serves a scroll. A Reset
	// re-reads, and so does a view generation that moved. Its shape lives beside its one reader (tabularModelDb.cpp).
	struct FoldedLevel;
	mutable std::shared_ptr<const FoldedLevel> m_foldedLevel;

	// Whole-list RAM snapshot — ONLY populated when IsDynamicRead() is false. m_snapshotComposer sources from
	// m_snapshot (bound in the ctor); it re-materialises when the view generation moves past m_snapshotGen (a refresh
	// / filter / sort change bumps the generation; a scroll does not).
	mutable ibRamValueStorage m_snapshot;
	mutable ibDataRamComposer  m_snapshotComposer;
	mutable bool               m_snapshotValid = false;   // has the snapshot been materialised for m_snapshotGen?
	mutable uint32_t           m_snapshotGen   = 0;       // the view generation the snapshot was built at
};

class BACKEND_API ibValueModelStorage : public ibValueModel
{
public:
	// The composer reads THIS model's value-storage directly (bound once; NO model back-pointer, NO queryable).
	ibValueModelStorage() { m_composer.FromStorage(&m_storage); }

	// COVARIANT return (ibDataRamComposer& to a RAM caller; ibDataComposer& via the base).
	ibDataRamComposer& GetModelComposer() const override { return m_composer; }

	// A RAM READ TAKES THE PLAIN THREAD, not a rented run: there is no database on
	// the other end, so a session and a pooled connection would be minted for
	// nothing. What it wants is exactly what a plain model gets —
	// ibDataViewModelProvider::SubmitFetchAsync, the model's own thread working
	// for the asker's base, under the same door lock.
	//
	// Reached through the bridge and QUALIFIED: ibValueModel does not derive
	// ibDataViewModel, it owns a provider that does — and that provider's override
	// forwards straight back here, so an unqualified call would loop forever.
	void SubmitFetchAsync(std::function<void()> work) override {
		GetDataViewModel()->ibDataViewModelProvider::SubmitFetchAsync(std::move(work));
	}

	// RAM paged fetch: ComputeOrder over the storage's nodes → window by the anchor → return the LIVE nodes.
	unsigned int RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
		int count, ibFetchDirection dir, ibDataViewItemArray& out) const override;

	// The ancestor GROUP chain of a RAM row (a grouped RAM list drills through group levels; a plain RAM list has
	// no folder hierarchy). Mirrors the DB cursor's grouped branch so a selection inside a group survives a
	// view-mode switch — the top-level fetch returns group headers, not the row, so a plain restore-scan misses.
	// (Out-of-line in tabularModelRam.cpp.)
	void BuildAncestorBreadcrumb(const ibDataViewItem& fromRow, ibDataViewItemArray& out) const override;

	// Row access reads the storage (overrides the base DB-defaults).
	long GetRowCount() const override { return m_storage.RowCount(); }
	long GetRow(const ibDataViewItem& item) const override {
		ibComposerNode* n = GetViewData<ibComposerNode>(item);
		return n != nullptr ? m_storage.IndexOf(n) : ibNOT_FOUND;
	}
	ibDataViewItem GetItem(long row) const override { return m_storage.GetItem(row); }

	// A script walks the rows held, every one and in their order, whatever the form over them shows.
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;

	// The RAM mutation API the value-table / tabular-section / record-set call (inherited via the alias) —
	// thin delegators to the storage (which does the notify through this model).
	long Append(ibComposerNode* node, bool notify = true)                       { return m_storage.AddValue(this, node, notify); }
	long Insert(ibComposerNode* node, unsigned int row, bool notify = true)     { return m_storage.InsertValue(this, node, row, notify); }
	// …a COPY of `source`, right after it.
	long Insert(ibComposerNode* node, const ibDataViewItem& source, bool notify = true) { return Insert(node, StorageIndexOf(source) + 1, notify); }
	bool Remove(ibComposerNode*& node, bool notify = true)                      { return m_storage.RemoveValue(this, node, notify); }
	void Clear(bool notify = true)                                               { m_storage.Clear(this, notify); }
	// MOVING A ROW BY HAND **IS** THE ORDER — so it takes the question away from whatever else was
	// answering it. Under a sort the stored order is not what is shown, and a move would change the data
	// while the row stayed exactly where the sort puts it: a command that does nothing, twice over. So the
	// sort in force is dropped in the same act, and says so — the header arrow goes with the same refresh.
	bool Move(ibComposerNode* node, int delta, bool notify = true) {
		if (!m_storage.MoveValue(this, node, delta, /*notify*/ false))
			return false;
		m_composer.ClearSorts();
		NotifyStructuralChange(notify);
		return true;
	}
	void ClearRange(unsigned long from, unsigned long to, bool notify = true)    { m_storage.ClearRange(this, from, to, notify); }
	void Reserve(long n = 1)                                                     { m_storage.Reserve(n); }

	// Fluent top-level builder: model.AddRow().Set(col, v).Set(col2, v2)…; then row.AddRow() for a child (tree).
	ibComposerNode& AddRow() { ibComposerNode* n = new ibComposerNode(); m_storage.AddValue(this, n, false); return *n; }

	// ⭐⭐ A NEW ROW IS A COPY OF THE MODEL'S OWN EMPTY ROW (Max, 2026-09-14) — the way the names of its rows are the
	// model's (DescribeReturnLine). The first new row asks for it, and the model makes it then, once: every empty
	// value through the type it comes from — a reference through the type registry. Every row after it is a COPY,
	// not a move: the empty row stays for the next. A column change makes it again (InvalidateNewRow), as it describes
	// the rows' names again. An empty value goes into every copy as it is only when no row can write INTO it — a
	// primitive, a reference, an enumeration value, whose cell an assignment REPLACES; anything else (an array, a
	// structure, a table) is made anew for every row, since a row writing into a shared one wrote into all of them
	// (the audit, 2026-09-15). Before this, a payroll's 80 008 new
	// movements each made an empty value for every column through the registry, and the posting overwrote them.
	// (Here and not on ibValueModel: only a model that holds its rows makes new ones — a cursor's rows are read.)
	ibComposerNode* NewRow() const;

	// A table given for a list of values is its only column (UnloadColumn, below). Of several nobody said which: it raises.
	virtual bool GetListValues(std::vector<ibValue>& out) const override;

	// displayed-item → storage: the item IS a live storage node, so its index is its position in the storage.
	long StorageIndexOf(const ibDataViewItem& item) const { return GetRow(item); }
	ibComposerNode* StorageRowOf(const ibDataViewItem& item) const { return m_storage.GetNode(StorageIndexOf(item)); }
	// …and a script's row: this model's own, or its place from 0 — what Delete and Move are handed. A value that is
	// neither, a row of other rows and a place past the end raise: read as a place, each of them was the first row.
	ibComposerNode* StorageRowOf(const ibValue& row) const;

	// The verbs a value table and a tabular section answer alike — the rows are held here, so the work is too.
	//
	// The position of a script's row among THIS model's rows, 0-based (Index(row)); -1 for a value that is not one.
	long IndexOf(const ibValue& row) const;
	// ⭐ THE TOTAL OF A COLUMN (Total(column)): its numbers added exactly (ibNumber, not a double), an empty cell adding
	// nothing. A column that is not there raises - a wrong total that looks right is the worst answer a sum can give -
	// and so does a cell holding something that is not a number, naming the row. No rows total zero.
	ibValue TotalOf(const ibString& column) const;
	// …over the rows given only — a tree's level (#829).
	ibValue TotalOf(const ibString& column, const std::vector<ibDataViewItem>& rows) const;
	// ⭐ THE BARE VALUES OF ONE COLUMN (UnloadColumn(column)), as an array in row order, so it lines up with the
	// rows it came from. A column that is not there raises, as it does for Total.
	ibValue UnloadColumn(const ibString& column) const;
	// …of the rows given only — a tree's level (#835).
	ibValue UnloadColumn(const ibString& column, const std::vector<ibDataViewItem>& rows) const;
	// ⭐ THE FIRST ROW THAT HOLDS A VALUE (Find(value, column)), as this model's own row, or Undefined. In the column named
	// - its index answering where it keeps one - or, none named, in any column, as FillValues takes none. A name that is
	// not a column raises, as FindRows does: "no such row" would read a typo as an answer.
	ibValue FindRow(const ibValue& value, const ibString& column);
	// ⭐ THE ROWS THAT MATCH A FILTER (FindRows(filter)), as an array of this model's own rows (change one and the
	// model changes), in row order. The filter is a Structure of `column = value` - anything else raises, so a
	// string handed in by mistake is told so; a row matches when EVERY term does, and an empty filter matches every
	// row. A column the filter names that is not there raises rather than matching nothing: a typo in a filter would
	// otherwise read as "no such rows". A term whose column keeps an index is answered by it (GetRowsByValue below).
	ibValue FindRows(const ibValue& filter);

	// (NO GetSourceQueryable override — a RAM model has no queryable; the composer reads m_storage directly.
	//  The base default returns null.)

	ibRamValueStorage&       Storage()       { return m_storage; }
	const ibRamValueStorage& Storage() const { return m_storage; }

	// ⭐⭐ AN INDEX BELONGS TO WHOEVER HOLDS THE ROWS — and that is THIS class, not any one of the
	// three things built on it. A value table, a tabular section and a register's record set all
	// keep their rows here, in `m_storage`, and all three are searched by a cell; an index living on
	// only one of them is the same mechanism owed to the other two.
	//
	// So the index is maintained AT THE TOP and what each place decides is only whether it is ready
	// to use one (Max, 2026-09-08). The decision is a COLUMN'S — `IsColumnIndexed()`, which the base
	// column info answers `false` to and an indexable column overrides — so a model that has not
	// thought about indexing pays exactly nothing: no map is created and no pass is made.
	//
	// WHAT AN INDEX IS: a map from a column's CELL to the rows holding it. Ordered rather than
	// hashed, because ibValue already has a TOTAL order (value.cpp, Compare — written so that
	// std::map over ibValue is well-defined) while it has no hash at all; ordered also leaves range
	// lookups open without a second structure. Multi, because a column is not a key: equal cells are
	// ordinary.
	//
	// ⭐⭐ AND IT KNOWS IT IS STALE BY A NUMBER THAT ALREADY EXISTS. The model keeps a monotonic
	// change counter — `BumpViewGeneration`, bumped by every row and cell mutation because the view
	// has to re-fetch on each — so the index needs no invalidating from the outside at all: it
	// remembers the generation it was built at and rebuilds when that has moved.
	//
	// That is the whole difference between this and an index with a `MarkStale` on every mutator:
	// there is no call site to forget. A stale index that is still consulted is worse than no index,
	// and the only way to be sure is not to depend on somebody remembering.
	class BACKEND_API ibColumnIndex {
	public:
		// Builds on first use and whenever the model has changed since. One pass, no incremental
		// maintenance — a rebuild is O(rows) and a wrong answer is unbounded.
		void EnsureBuilt(const ibValueModelStorage* model, ibModelId columnId);

		// Every row whose cell equals `value`, in row order; null when there is none.
		const std::vector<ibDataViewItem>* Rows(const ibValue& value) const;

	private:
		// By the value's hash and its equality (value.h): a lookup needs no order, and the order of references
		// reads what a raw one says.
		std::unordered_map<ibValue, std::vector<ibDataViewItem>, ibValueHash, ibValueEqual> m_rows;
		uint32_t m_builtAt = 0;
		bool     m_built = false;
	};

	// THE LOOKUP, asked of the model rather than reached for. Every row whose `columnId` cell equals
	// `value`, in row order — null when there is none. The caller decides WHETHER to ask (its column
	// declared an index); this decides nothing and only answers.
	const std::vector<ibDataViewItem>* GetRowsByValue(ibModelId columnId, const ibValue& value) const {
		ibColumnIndex& index = m_columnIndexes[columnId];
		index.EnsureBuilt(this, columnId);
		return index.Rows(value);
	}

	// The FIRST row in row order whose cell equals `value` — the row a scan would have stopped on.
	// Empty item when there is none.
	ibDataViewItem GetRowByValue(ibModelId columnId, const ibValue& value) const {
		const std::vector<ibDataViewItem>* const rows = GetRowsByValue(columnId, value);
		return rows != nullptr && !rows->empty() ? rows->front() : ibDataViewItem(nullptr);
	}

	// ⭐ THE ROW-ORDER VERBS — move a row by hand, or order the rows by the column the cursor is on. THE
	// WORK LIVES HERE, on the RAM base, and only the work: every table that owns its rows declares those
	// commands itself, head-on, in its OWN enum and its OWN switch, and the case bodies call straight down
	// here (Max, 2026-08-29). No id band of the base's, no dispatcher of the base's, nothing virtual — this
	// class exists to technically carry the two verbs out. It could not sit any higher either: a cursor is
	// base data, its order comes from the read and there is nothing there to move.

	// Re-seat ONE row (delta = -1 up / +1 down). The displayed item IS the live storage node, but it is
	// asked through the bridge anyway — the same door Copy and Delete use, so a row that is not this
	// table's simply resolves to nothing.
	void MoveRow(const ibDataViewItem& row, int delta) {
		ibComposerNode* node = StorageRowOf(row);
		if (node != nullptr)
			Move(node, delta);
	}
	// …the script's Move(row, offset) (#713): the row given as this model's own row or as its place from 0, `offset`
	// places down, up when negative — as a value list's Move. A place past either end raises, and so does a value that
	// is neither a row nor a number: read as a place, it moved the first row.
	void MoveRow(const ibValue& row, long offset);

	// ORDER THE ROWS BY ONE COLUMN — the rows themselves: L5-2 says the order (NOT a compare loop; Max: sorting
	// lives on L5), the rows are re-seated into it, and nothing is left on the composer, so the stored order IS the
	// sorted one afterwards. What a value table's Sort, a tabular section's sort command and a value list's
	// SortByValue all do. BY THE COLUMN'S NAME, hops and all — that dotted name is what the composer splits and walks.
	bool SortRows(const ibDataViewColumnItem& column, bool ascending);
	// …or THE ROWS GIVEN, among themselves — a tree's level (#835): re-seated in the order L5 says from where the first
	// of them stands; every other row keeps its order.
	bool SortRows(const ibDataViewColumnItem& column, bool ascending, const std::vector<ibDataViewItem>& rows);

	// The name door — what the script's Sort("Column") says. A plain column of this table, no hop: it must
	// be one of ours, and then it resolves to the one road above.
	bool SortRows(const ibString& colName, bool ascending) {
		if (GetColumnIdByName(colName) == ibNOT_FOUND)
			return false;
		ibDataViewColumnItem column;
		column.m_name = colName;
		return SortRows(column, ascending);
	}

	// (NO SETTINGS FIELD HERE. A model holds nothing of the kind — what is in force lives in its
	//  COMPOSER, which is the thing that reads. The RAM world's filter, sort and grouping are set on
	//  that composer while the model is alive, and nothing about them is saved as a composition:
	//  a value table, a tabular section and a record set have no query, no variants, no structure.)

protected:
	mutable ibRamValueStorage m_storage;      // OWNS the live nodes (the RAM source — the queryable analog)
	mutable ibDataRamComposer  m_composer;    // the RAM composer (sources from m_storage; NO queryable)

	// One index per column that has been ASKED for one, keyed by the column's id — so a model whose
	// columns declare no index carries an empty map and nothing else. Mutable because a lookup is a
	// const question that may have to build its own answer, the same reason the member table's name
	// index is mutable (value.h).
	mutable std::map<ibModelId, ibColumnIndex> m_columnIndexes;

	// The columns changed: the empty row is made again at the next new row — as a model whose columns change says
	// so to the names of its rows (m_methodHelperReturnLine.Invalidate).
	void InvalidateNewRow() { m_newRow.reset(); }

private:
	mutable std::unique_ptr<ibComposerNode> m_newRow;   // the empty row every new row copies; none — each is filled anew
};

// The universal fetch row — nested in the abstract base, surfaced as a plain name (DB copies, RAM live rows,
// group nodes, tree nodes all ARE one).
using ibComposerNode = ibValueModel::ibComposerNode;

#endif