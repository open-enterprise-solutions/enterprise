#ifndef __SRC_DATA_OBJECT_H__
#define __SRC_DATA_OBJECT_H__

#include <memory>
#include <vector>


#include "core/clsid.h"                 // ibClassId (GetSourceClassType)
#include "core/description/sourceDescription.h"  // ibSourceHop — a binding path is {id, expected type} per hop
#include "backend/backend.h"            // BACKEND_API — first, before anything else defines the export macro
#include "backend/srcColumn.h"         // ibBackendSourceColumn / ibTypeDescription (a node's descriptor, nested ibSourceExplorer)
#include "backend/uniqueKey.h"          // ibUniqueKey (GetSourceGuid)
#include "backend/lock/lockHandle.h"    // ibLockHandle (m_lockHandle)
#include "backend/lock/lockTypes.h"     // ibLockMode (TryLock)
#include "backend/compiler/value.h"     // ibValue (inline GetValueByPath default-constructs one)
#include "backend/createRequest.h"      // ibSelectMode — what choosing a field's value opens on (GetSelectMode)

// What a field says about its value — asked by id below, bodies in srcDataObject.cpp.
struct ibChoiceTypeLinkDescription;      // core/description/choiceLinkDescription.h
struct ibChoiceParametersDescription;

class BACKEND_API ibTranslateString;     // backend/backend_localization.h


// ibSourceDataObject: a concrete SOURCE instance, mostly metadata-independent. The self-describing
// data node the binding hops over (GetSourceExplorer -> node by id -> GetValue -> next source).
// Extracted from commonObject.h so the reference value can inherit it without a cycle (commonObject.h
// includes reference.h before this class). m_sourceExplorer is not made until it is first used.
class BACKEND_API ibSourceDataObject {
public:

	// ibSourceExplorer: a source's column/field TEMPLATE (one-time form generation + the picker),
	// NESTED in ibSourceDataObject -- a node is only ever produced by / bound to a source, so the
	// type lives inside the source's type. METADATA-FREE: a node holds plain values (name / synonym /
	// id / type) + UI flags; a column is appended as its source column (an attribute, a value table's column) or
	// by plain values -- never a metaobject pointer.
	class ibSourceExplorer {
	public:

		// Node flags — packed into ONE int instead of a byte-per-bool (the node struct is copied per
		// column; separate bools + padding cost ~8 bytes; room left for more flags incl. a future
		// "how to fetch the value" mode). eSrcDefault marks a node whose value is a DEFAULT: when the
		// constructor generates a NEW form it reads the explorer and substitutes this value at init.
		// Which values are default is decided PER OBJECT (each source sets the flag on its own nodes).
		enum ibSourceFlag {
			eSrcEnabled = 1 << 0,
			eSrcVisible = 1 << 1,
			eSrcTableSection = 1 << 2,
			eSrcSelect = 1 << 3,       // laid out by a form made from the source; cleared on a field read but not laid (an object's Ref)
			eSrcDefault = 1 << 4,
			eSrcChoiceMode = 1 << 5,   // a TABLE node is a value PICKER (choice mode): the tablebox shows Select first
			eSrcField = 1 << 6,        // a FIELD node (AppendField): one value — under a table too, never a column of its rows
		};

	private:

		struct ibSourceInfo {
			ibString          m_srcName;
			ibString          m_srcSynonym;
			// THE GROUP THIS COLUMN BELONGS WITH, by name — see GetSourceGroup.
			ibString          m_srcGroup;
			ibSourceId          m_mid = ibNOT_FOUND;
			ibTypeDescription m_typeDesc;        // what the field IS — the declaration, shown as it was written
			ibTypeDescription m_typeValueDesc;   // what a VALUE here may be — the declaration expanded (see below)
			int               m_flags = eSrcEnabled | eSrcVisible | eSrcSelect;   // packed; default: enabled+visible+select
			ibSourceDataObject* m_owner = nullptr;   // source this node fetches its live value FROM (set by GetSourceExplorer)
			const ibBackendSourceColumn* m_col = nullptr;   // descriptor this node was built FROM (the leaf WalkSource/structure-hop returns); null for a plain-value node
		};

	public:

		ibSourceExplorer() {}

		// The one value ctor — every node is built from plain values + flags, no metaobject.
		ibSourceExplorer(const ibString& name, const ibString& synonym, const ibSourceId& id,
			const ibTypeDescription& typeDesc, bool tableSection = false, bool select = true,
			bool enabled = true, bool visible = true)
			: ibSourceExplorer(name, synonym, id, typeDesc, typeDesc, tableSection, select, enabled, visible) {
		}

		// The same node, told BOTH answers: what the field IS and what a value here may BE. They differ
		// for a declaration that stands for another type — a characteristic names its chart, and the
		// chart's own references are what a branch walks into and what storage lays out.
		ibSourceExplorer(const ibString& name, const ibString& synonym, const ibSourceId& id,
			const ibTypeDescription& typeDesc, const ibTypeDescription& typeValueDesc,
			bool tableSection = false, bool select = true, bool enabled = true, bool visible = true) {
			m_sourceInfo.m_srcName = name;
			m_sourceInfo.m_srcSynonym = synonym;
			m_sourceInfo.m_mid = id;
			m_sourceInfo.m_typeDesc = typeDesc;
			m_sourceInfo.m_typeValueDesc = typeValueDesc;
			m_sourceInfo.m_flags = (enabled ? eSrcEnabled : 0) | (visible ? eSrcVisible : 0)
				| (tableSection ? eSrcTableSection : 0) | (select ? eSrcSelect : 0);
		}

		// Queryable-style node: the name doubles as the synonym.
		ibSourceExplorer(const ibString& name, const ibSourceId& id, const ibTypeDescription& typeDesc)
			: ibSourceExplorer(name, name, id, typeDesc) {
		}

		ibString GetSourceName()    const { return m_sourceInfo.m_srcName; }
		ibString GetSourceSynonym() const { return m_sourceInfo.m_srcSynonym; }

		// ⭐ COLUMNS THAT BELONG TOGETHER SAY THE SAME NAME HERE, and a form builder reads
		// that as "put these in one group, titled this". Empty — the ordinary case — means
		// the column stands on its own and the columns come out as a flat row.
		//
		// A NAME rather than a structure of groups on purpose: the source describes its
		// columns, it does not lay a form out, so what it can say is which of them are one
		// thing. How that is shown (a stack, a merged cell, a title) is the form''s to
		// decide — an account register only knows that its four Dr dimensions are the Dr
		// dimensions, and twelve of them side by side is what makes a journal unreadable.
		ibString GetSourceGroup()   const { return m_sourceInfo.m_srcGroup; }
		void SetSourceGroup(const ibString& group) { m_sourceInfo.m_srcGroup = group; }
		ibSourceId GetSourceId()      const { return m_sourceInfo.m_mid; }
		const ibTypeDescription& GetTypeDesc() const { return m_sourceInfo.m_typeDesc; }   // node's Type (structure-hop reads the reference target)	
		
		// ⭐ WHAT A VALUE HERE MAY BE. The declaration above says WHAT THE FIELD IS — a characteristic
		// stays a characteristic, which is what the inspector, a generated column and the type picker
		// must show — while this says what it EXPANDS TO: the chart's own references, which is what a
		// dot-walk branches into and what storage lays out.
		//
		// Carried on the node rather than asked of the field each time: a node outlives the walk that
		// built it, and it is read on every tree expansion. Equal to the declaration for every ordinary
		// field, so nothing else in the tree notices it exists.
		const ibTypeDescription& GetTypeValueDesc() const { return m_sourceInfo.m_typeValueDesc; }
		const ibBackendSourceColumn* GetColumn() const { return m_sourceInfo.m_col; }      // descriptor (the leaf WalkSource returns); null for a plain-value node

		// THE NODE'S PICTURE, asked of the column it was built from — so a dimension and a resource
		// are drawn apart without the drawer knowing either word. Null when the node stands behind
		// no column (a plain-value node); the reader then draws its own default.
		ibPictureDescription GetSourcePicture() const {
			return m_sourceInfo.m_col != nullptr ? m_sourceInfo.m_col->GetColumnPicture() : ibPictureDescription();
		}


		bool IsEnabled()      const { return (m_sourceInfo.m_flags & eSrcEnabled) != 0; }
		bool IsVisible()      const { return (m_sourceInfo.m_flags & eSrcVisible) != 0; }
		bool IsTableSection() const { return (m_sourceInfo.m_flags & eSrcTableSection) != 0; }
		bool IsField()        const { return (m_sourceInfo.m_flags & eSrcField) != 0; }
		bool IsSelect()       const { return (m_sourceInfo.m_flags & eSrcSelect) != 0; }
		bool IsDefault()      const { return (m_sourceInfo.m_flags & eSrcDefault) != 0; }
		void SetDefault(bool on = true) { if (on) m_sourceInfo.m_flags |= eSrcDefault; else m_sourceInfo.m_flags &= ~eSrcDefault; }

		// Choice mode — this table node is a value PICKER (opened to return a selection). Set by the open-as-choice
		// path; the form builder / tablebox reads it to show the Select command first.
		bool IsChoiceMode()   const { return (m_sourceInfo.m_flags & eSrcChoiceMode) != 0; }
		void SetChoiceMode(bool on = true) { if (on) m_sourceInfo.m_flags |= eSrcChoiceMode; else m_sourceInfo.m_flags &= ~eSrcChoiceMode; }

		const std::vector<ibClassId>& GetClsidList() const { return m_sourceInfo.m_typeDesc.GetClsidList(); }
		bool ContainType(const ibValueTypes& valType) const { return m_sourceInfo.m_typeDesc.ContainType(valType); }
		bool ContainType(const ibClassId& cid) const { return m_sourceInfo.m_typeDesc.ContainType(cid); }

		// Append a COLUMN by plain values (a column with no descriptor behind it).
		void AppendColumn(const ibString& name, const ibSourceId& id, const ibTypeDescription& typeDesc) {
			m_arraySource.emplace_back(ibSourceExplorer{ name, id, typeDesc }).m_sourceInfo.m_owner = m_sourceInfo.m_owner;
		}

		// Append a COLUMN from its source-column descriptor + its id (an attribute's column id, a value table's
		// column number). The descriptor is KEPT (m_col) so WalkColumns returns it as the leaf — the header /
		// type resolve through it.
		// 🛑⭐⭐ A FLAG IS NOT AN ID, and this overload exists to say so at COMPILE time. `ibSourceId` is an
		// integer, so `AppendColumn(col, /*enabled*/true, /*visible*/false)` on a plain source column
		// binds to the overload below with `true` silently becoming id 1 — every column appended under
		// the same id, the flags shifted one place along, and not a word from the compiler.
		//
		// ⚠ IT HAPPENED. Call sites appending an attribute with its flags quietly bound here once, and the
		// lists they built showed every column under one header and could not find a single value
		// (2026-09-06). A refactor driven by the COMPILER's error list cannot see this by
		// construction: nothing failed to compile.
		//
		// ⭐⭐ AND THE COUNT IS THE POINT. A grep for the shape found NINE; this line found FOURTEEN
		// MORE, in files the search had not thought to look at — a catalogue's Code, a document's
		// Number, a constant, a register's dimensions. The neighbouring call was often already
		// correct, because it took ONE argument and so failed to compile; the two-argument one beside
		// it did not, and stayed.
		//
		// ⚠ ITS PRICE, so nobody removes it wondering: an id passed as anything but `ibSourceId` is now
		// AMBIGUOUS rather than silently converted, and has to be said as one (valueTable.cpp). That
		// is a cast at a call site against a class of defect that costs a day, and the cast makes the
		// parameter read as what it is.
		void AppendColumn(const ibBackendSourceColumn* col, bool enabled, bool visible = true,
			const ibString& group = ibEmptyString, bool select = true) = delete;

		void AppendColumn(const ibBackendSourceColumn* col, const ibSourceId& id, bool enabled = true, bool visible = true,
			const ibString& group = ibEmptyString, bool select = true) {
			if (col == nullptr || !col->IsAllowed()) return;
			m_arraySource.emplace_back(ibSourceExplorer{ col->GetName(), col->GetSynonym(), id,
				col->GetTypeDesc(), col->GetTypeValueDesc(), /*tableSection*/false, select, enabled, visible });
			m_arraySource.back().m_sourceInfo.m_owner = m_sourceInfo.m_owner;
			m_arraySource.back().m_sourceInfo.m_col = col;
			m_arraySource.back().m_sourceInfo.m_srcGroup = group;
		}

		// Append a TABLE-SECTION node (tableSection = true). Returns a reference so the caller adds the
		// section's own columns to it via AppendColumn (the form builder reads them as a sub-tablebox).
		ibSourceExplorer& AppendTable(const ibString& name, const ibString& synonym, const ibSourceId& id,
			const ibTypeDescription& typeDesc) {
			ibSourceExplorer& table = m_arraySource.emplace_back(ibSourceExplorer{ name, synonym, id, typeDesc, /*tableSection*/true });
			table.m_sourceInfo.m_owner = m_sourceInfo.m_owner;
			return table;
		}

		// …and a FIELD node — one value, not a table, and under a table not a column of its rows (a column's total). It
		// may have fields of its own, what it leads to (a table box's current row: the columns of its model). Returns a
		// reference so the caller adds them via AppendColumn.
		ibSourceExplorer& AppendField(const ibString& name, const ibString& synonym, const ibSourceId& id,
			const ibTypeDescription& typeDesc, bool select = true) {
			ibSourceExplorer& field = m_arraySource.emplace_back(ibSourceExplorer{ name, synonym, id, typeDesc, /*tableSection*/false, select });
			field.m_sourceInfo.m_owner = m_sourceInfo.m_owner;
			field.m_sourceInfo.m_flags |= eSrcField;
			return field;
		}

		// By POINTER — no copy of the node + its child vector (the no-allocation discipline). An out-of-
		// range idx returns nullptr.
		const ibSourceExplorer* GetHelper(unsigned int idx) const {
			return idx < m_arraySource.size() ? &m_arraySource[idx] : nullptr;
		}

		unsigned int GetHelperCount() const { return static_cast<unsigned int>(m_arraySource.size()); }

		// Find a direct child node by its SourceId — the per-hop lookup the structure walk uses (the
		// design-time twin of GetValueByMetaId). A miss returns nullptr, so the caller tells "found"
		// from "broken binding" by null.
		const ibSourceExplorer* FindById(const ibSourceId& id) const {
			for (size_t i = 0; i < m_arraySource.size(); ++i)
				if (m_arraySource[i].m_sourceInfo.m_mid == id) return &m_arraySource[i];
			return nullptr;
		}

		// The NAME form of the same lookup — for the walks that arrive with a written path segment rather
		// than an id (a RAM filter / sort key, a dotted field typed into a list's settings). CASE-INSENSITIVE,
		// like every other name resolution in the model layer (GetColumnByName). It exists because three
		// call sites wrote this loop by hand and only two of them agreed on the case rule: the third
		// compared exactly, so a filter written `Supplier.region` against a field named `Region` silently
		// stopped filtering instead of matching. One rule, in one place.
		const ibSourceExplorer* FindByName(const ibString& name) const {
			for (size_t i = 0; i < m_arraySource.size(); ++i)
				if (m_arraySource[i].GetSourceName().IsSameAs(name, false)) return &m_arraySource[i];
			return nullptr;
		}

		// In-place refill: drop the children but KEEP capacity (no realloc) and KEEP the owner (bound once
		// at construction). Only a subclass mutates m_sourceExplorer; external code holds a const ref.
		void Clear() {
			m_arraySource.clear();
			ibSourceDataObject* owner = m_sourceInfo.m_owner;
			m_sourceInfo = ibSourceInfo{};
			m_sourceInfo.m_owner = owner;
			m_sourceVersion = 0;
		}

		// Reset to a fresh ROOT with this info for an in-place rebuild — drops children (KEEPS capacity) and
		// KEEPS the owner (bound at construction). A subclass calls this at the top of GetSourceExplorer,
		// Appends its columns into *this, then returns *this (now a const& to the owner-bound member).
		ibSourceExplorer& Reset(const ibString& name, const ibString& synonym, const ibSourceId& id,
			const ibTypeDescription& typeDesc, bool tableSection = false, bool select = true) {
			ibSourceDataObject* owner = m_sourceInfo.m_owner;
			m_arraySource.clear();
			m_sourceInfo = ibSourceInfo{};
			m_sourceInfo.m_srcName = name;
			m_sourceInfo.m_srcSynonym = synonym;
			m_sourceInfo.m_mid = id;
			m_sourceInfo.m_typeDesc = typeDesc;
			m_sourceInfo.m_flags = eSrcEnabled | eSrcVisible | (tableSection ? eSrcTableSection : 0) | (select ? eSrcSelect : 0);
			m_sourceInfo.m_owner = owner;
			m_sourceVersion = 0;
			return *this;
		}

		// ⭐ …AT THE VERSION OF THE METADATA IT DESCRIBES (ibMetaData::GetFactoryCountChanges) — what a source the
		// metadata describes resets with. Built at that version already: nothing is reset, false — read it as it is.
		// Built at another: reset, true — fill it.
		bool Reset(unsigned int sourceVersion, const ibString& name, const ibString& synonym, const ibSourceId& id,
			const ibTypeDescription& typeDesc, bool tableSection = false, bool select = true) {
			if (m_sourceVersion == sourceVersion)
				return false;
			Reset(name, synonym, id, typeDesc, tableSection, select);
			m_sourceVersion = sourceVersion;
			return true;
		}

		// The version of the metadata it was built at — 0: none (built without one, or not built yet).
		unsigned int GetSourceVersion() const { return m_sourceVersion; }

	private:

		// The owner is set ONLY through this PRIVATE ctor — friend ibSourceDataObject builds its member
		// explorer with itself; external code can neither construct an owned explorer nor re-point it. Child
		// nodes inherit the owner at Append (all of a source's columns fetch through that same source).
		friend class ibSourceDataObject;
		explicit ibSourceExplorer(ibSourceDataObject* owner) { m_sourceInfo.m_owner = owner; }
		ibSourceDataObject* GetOwner() const { return m_sourceInfo.m_owner; }

	protected:

		ibSourceInfo m_sourceInfo;
		std::vector<ibSourceExplorer> m_arraySource;
		unsigned int m_sourceVersion = 0;
	};


	// The per-instance explorer is bound to THIS source — owner passed to the explorer's
	// PRIVATE ctor (friend access). Subclasses fill m_sourceExplorer's nodes; external code only READS
	// it via GetSourceExplorer.
	ibSourceDataObject() : m_sourceExplorer(this) {}
	virtual ~ibSourceDataObject() {}

	//counter
	virtual void SourceIncrRef() = 0;
	virtual void SourceDecrRef() = 0;

	// THE SOURCE'S OWN LOCK — the script's Lock() / Unlock(), and whoever edits the source asks the same: taken at
	// once or refused (ibBackendLockException), held until Unlock or the source's end. Default = no-op (sources
	// without a lock identity — DataTool, Report — succeed). Concrete data-bound sources override:
	//   ibValueRecordDataObjectRef      → keys by its Ref
	//   ibValueRecordDataObjectConstant → keys by its namespace
	//
	// Storage lives on the base (m_lockHandle below) — overrides reuse the same field for RAII release on the
	// source's dtor. See docs/private/record-locks.md.
	virtual bool TryLock(ibLockMode /*mode*/ = ibLockMode::Exclusive) { return true; }
	virtual void Unlock() { m_lockHandle.reset(); }

	//override default type object
	virtual bool IsNewObject() const { return true; }

	//standart override 
	virtual bool IsEmpty() const = 0;

	//standart override 
	virtual bool IsModified() const { return false; }
	virtual void Modify(bool mod) {}

	//save source modify  
	virtual bool SaveModify() { return true; }

	//read the source from the database again: what was changed and not written is replaced (false — nothing of it is there)
	virtual bool ReadSource() { return false; }

	//check is changes data in db
	virtual bool ModifiesData() { return false; }

	// THE MODEL'S OWN KEY — this object, this set, this window's list: what a form is found by and "already open" asks.
	virtual const ibUniqueKey& GetSourceGuid() const = 0;

	// THE KIND OF MODEL, the same in every window — what its settings and a write's refresh are keyed by
	// (UpdateFormByTypeGuid). The model's own by default; a table answers the metaobject it reads (ibTabularDataObject).
	virtual const ibUniqueKey& GetTypeGuid() const { return GetSourceGuid(); }

	//get metadata
	virtual const class BACKEND_API ibMetaData* GetSourceMetaData() const = 0;

	// THE OBJECT A FORM STANDS ON — the metaobject of an object, a list, a register, a manager: its forms, its
	// commands, its manager. None by default: a table (a section) is no object, and a source of no metaobject has none.
	virtual const class BACKEND_API ibValueMetaObjectGenericData* GetSourceGenericObject() const { return nullptr; }

	// …and THE METAOBJECT ANY SOURCE HAS — the object's above, or a table's own (a section's, ibTabularDataObject).
	virtual const class BACKEND_API ibValueMetaObjectCompositeData* GetSourceMetaObject() const;   // srcDataObject.cpp

	//Get ref class
	virtual ibClassId GetSourceClassType() const = 0;

	//Get presentation
	virtual ibString GetSourceCaption() const = 0;

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const = 0;

	// get reference — what names this source's record outside it: what a typed command runs on, what a write tells
	// the lists. A source with no reference of its own (a list, a register record, a data tool) answers none.
	virtual ibValue* GetSourceReference() const { return nullptr; }

	// ⭐ IS THIS NODE THE SOURCE'S MAIN ONE — the field that IS what the source is about, when the
	// source has such a thing. A report has one: its DEFAULT composer, the thing a generated form is
	// built from. Everything else answers false and nothing changes for it.
	//
	// Asked so that a CONTROL bound to that node can behave as the form's main view — the toolbar
	// then serves its verbs and the control carries no second bar (Max, 2026-08-20: "when it is the
	// main one it suppresses its own interface"). The control asks the SOURCE instead of knowing
	// which kinds have a main node, exactly as it asks for columns rather than listing metatypes.
	virtual bool IsMainSourceNode(const ibSourceId& id) const { return false; }

	// THE hop gate — read/write a value addressed by a HOP (id + the type the path pinned) instead of a bare
	// id. The dot-walk fetches THROUGH these; every other caller (runtime, object-to-object value copy) still
	// uses the id-only primitives above, which these sit on. A hop is really {metaId, clsid}: the id-only call
	// never knew the target type, so it could not tell a COMPOSITE reference apart — this can. Gateway bool =
	// did the hop RESOLVE, independent of whether `out` ends up undefined: true + undefined `out` means
	// "resolved, legitimately empty, contract met" (a composite fork with no live value and no usable pin);
	// false means the id is not a field here. Where the field yields a value of a DIFFERENT branch than the
	// pin (or empty), the gate hands back an EMPTY TYPED twin of the pin so the hop steps into the right
	// branch — generated INSIDE the value (this virtual), from the source's own metaData, so the walk stays
	// metadata-free. A live value already of the pinned type is returned AS IS (never fabricated over).
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const { return false; }
	virtual bool SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value) { return false; }

	// ⭐⭐ WHAT A FIELD OF THIS SOURCE SAYS ABOUT ITS VALUE — by id, the key the hop gate above reads it by:
	// what its type is taken from, what narrows its choice, how it is shown, what choosing it opens on, and
	// the field's own adjustment of a value written into it. A binding is made through a source, so the
	// questions a binding asks are the source's to answer: a choice link asked them of the metaobject's
	// attribute instead, and a field that is not an attribute — a form's own — had nobody to ask.
	//
	// Answered by the OBJECT behind the source, for its own fields — a record and a record manager by their
	// attributes. The base says nothing (srcDataObject.cpp): empty, and the value as it is.
	virtual const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const;
	virtual const struct ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const;
	virtual const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const;
	virtual const ibTranslateString& GetFormat(const ibSourceId& id) const;
	virtual ibString GetMask(const ibSourceId& id) const;
	virtual ibSelectMode GetSelectMode(const ibSourceId& id) const;
	virtual ibAppMetaId GetChoiceForm(const ibSourceId& id) const;
	virtual ibValue AdjustValue(const ibSourceId& id, const ibValue& value) const;

	// ⭐ WHO HOLDS THE FIELD AT `path` — this source for a field of its own; for one deeper, what the path reaches a hop
	// short of the leaf: a source, or a table with this source above its row. Asked by a control of the source it is bound
	// in and by an attribute of the record it is declared in, so the walk is the source's and nobody repeats it. Not
	// const: the holder it hands out writes. Body in srcDataObject.cpp; a form walks by its own door (formAttribute.cpp).
	virtual struct ibChoiceHolder GetChoiceHolderByPath(const ibSourceDescription& path);

	// …AND WHICH OF THEM ARE LINKED TO `edited` — the fields a value written there leaves stale
	// (ibChoiceLinkResolver::ClearLinked). The source answers it off its explorer and the questions above
	// (srcDataObject.cpp), so whatever answers those by id has it; an object that finds each field by a walk
	// of its own says it in one walk over its fields instead (a record, by its attributes).
	virtual std::vector<ibSourceId> GetLinked(const ibSourceId& edited) const;

	// Is this source a TABLE (renders as a tablebox) or a scalar object? A pure TYPE fact,
	// answered by the class factory through the source's own CLSID — the metaobject ctor
	// registry first (a metatype List / TabularSection / RecordSet), else the global value
	// registry (any ibValueModel, incl. the queryable-based dynamic list, which carries no
	// metaobject). No dynamic_cast, and no dependence on the source's data / queryable being
	// populated — a dynamic list with no source picked yet still reports a table.
	bool IsTableSource() const;

	// Path access: the same source fed an ordered metaId path instead of a single id.
	// The first id is read off the source itself (GetValueByMetaId); each further id
	// steps into the previous reference value. A one-id path is just GetValueByMetaId.
	// The path is a plain lightweight vector — no property-side description type leaks
	// into the source. The walker lives on the source so every kind (RAM / list /
	// object / record set / manager) inherits one traversal — read-only navigation.
	bool GetValueByPath(const std::vector<ibSourceHop>& path, ibValue& pvarMetaVal) const;

	// THE shared deep-hop — ONE code path for fetching data along a dotted source path. Each step's
	// value IS a source object (a reference now inherits ibSourceDataObject), so it self-describes the
	// next id: value -> ConvertToValue<ibSourceDataObject> -> GetValueByMetaId(id) -> next value. Static
	// because the starting value need not be THIS source — the tablebox renderer feeds the row's
	// reference cell (resolved through its dumb model), GetValueByPath feeds its own first hop. Gateway
	// boolean: false = a hop hit a non-source (a primitive mid-path) or a missing id; `out` is the final
	// value only on true. Metadata-free — no metaId -> name -> FindProp round-trip.
	static bool ResolvePath(const ibValue& start, const std::vector<ibSourceHop>& path, size_t from, ibValue& out)
	{
		ibValue current = start;
		for (size_t i = from; i < path.size(); ++i) {
			ibSourceDataObject* source = nullptr;
			current.ConvertToValue<ibSourceDataObject>(source);
			if (source == nullptr)
				return false;   // a non-source value (a primitive) ends the walk: you cannot dot into it
			ibValue next;
			if (!source->GetValueBySourceHop(path[i], next))   // THE hop gate — the live value, or an empty typed twin of the pin
				return false;
			current = next;
		}
		out = current;
		return true;
	}


	// THE structure-resolve hop — the design-time twin of ResolvePath, the ONE gate WalkSource and the
	// picker resolve a dotted path through. Walks path[from..] through the source EXPLORERS: this source's
	// explorer -> node by id -> the node's value (an empty-but-TYPED reference at design time) is the next
	// source -> repeat. The SAME mechanism as the runtime value-hop, only it collects the leaf column +
	// dotted name instead of a value. Gateway boolean: true iff every hop resolved (a plain-value leaf with
	// no column is still a VALID binding); `leaf` is the last node's descriptor (may be null), `outText`
	// (optional) accumulates the dotted display name. `outLeafIsTable` / `outContainerIsTable` (optional)
	// report the leaf's own table-ness and whether the container it sits in is a table (then the leaf is
	// that table's per-row COLUMN) — the facts a control-class choice needs but `leaf` (null for a section)
	// cannot carry. `outAvailable` (optional) — every hop may be shown (feature options): a reference the
	// options take away takes the field behind it too, so the leaf alone does not answer.
	bool WalkColumns(const std::vector<ibSourceHop>& path, size_t from, const ibBackendSourceColumn*& leaf,
		ibString* outText = nullptr, bool* outLeafIsTable = nullptr, bool* outContainerIsTable = nullptr,
		bool* outAvailable = nullptr) const;
	// …AND THE SAME WALK READ FROM WORDS: `text` is a dotted path as a module writes it (`Supplier.Region`), the node on
	// each level found BY NAME, and a hop appended to `path` for each, as the picker writes one. Returns the level the
	// walk stands on past the last name — a section's columns, the fields of what a reference points at, or the plain
	// value's own node with nothing under it — kept alive in `held` while the caller reads it. RAISES for a name its
	// level has nothing called, saying what that level offers; `walked` is what the path before `text` is called.
	const ibSourceExplorer* WalkColumns(const ibString& text, const ibString& walked, ibSourceDescription& path,
		std::vector<ibValue>& held) const;
	// …AND THE SAME LEVEL, READ FROM THE HOPS a binding already holds (from `from` on): what a table box bound to a
	// section lists, what the inspector offers as a bound table's columns. Null when a hop no longer resolves. They
	// walked it by hand, id after id, and could not step through a reference.
	const ibSourceExplorer* WalkColumns(const std::vector<ibSourceHop>& path, size_t from,
		std::vector<ibValue>& held) const;

protected:
	
	// Storage for TryLock / Unlock. RAII-released on the source's destruction (its holders keep it by refcount; the
	// last one gone → the handle's dtor DELETEs the sys_lock row). Empty by default; filled by the concrete
	// sources' overrides of TryLock.
	std::unique_ptr<ibLockHandle> m_lockHandle;
	// The source's own lock was asked for (TryLock — whoever asked: the script's Lock, an editor of it).
	// Its write keeps to that lock, taken at once or refused at once; a source nobody asked to lock has its write hold
	// it for the transaction and wait a held one out (docs/private/record-locks.md, stage 14).
	bool m_lockAsked = false;

	// THE EXPLORER, MADE WHEN IT IS FIRST ASKED FOR. A reference is a source as well, and there are tens of thousands of them
	// behind a report or a list whose fields nobody ever walked: made with each, it was a third of a reference's weight.
	class ibSourceExplorerPtr {
	public:
		explicit ibSourceExplorerPtr(ibSourceDataObject* owner) : m_owner(owner) {}
		ibSourceExplorer& operator*() {
			if (m_explorer == nullptr)
				m_explorer.reset(new ibSourceExplorer(m_owner));
			return *m_explorer;
		}
		ibSourceExplorer* operator->() { return &**this; }
		operator ibSourceExplorer*() { return &**this; }
	private:
		ibSourceDataObject* m_owner;
		std::unique_ptr<ibSourceExplorer> m_explorer;
	};

	// Per-instance self-description, owner-bound. ONLY
	// subclasses fill it (each source builds its own nodes); external code reads it via GetSourceExplorer.
	mutable ibSourceExplorerPtr m_sourceExplorer;

private:

	// ONE STEP DOWN THE EXPLORER TREE — the one both walks (WalkColumns) take: from `node`, found on the level the walk
	// stands on, to the level the next segment is looked up on. `standing` — the source the walk stepped into and asks
	// the next hop of (a section); none, and the node's owner is asked. Null when the hop no longer resolves.
	static const ibSourceExplorer* StepInto(const ibSourceExplorer* node, const ibSourceHop& hop,
		const ibSourceDataObject*& standing, std::vector<ibValue>& held);
};

// ----------------------------------------------------------------------------
// ibSourcePtr<T>: an owning reference to a SOURCE — ibValuePtr's twin for the interface side. A source
// is not an ibValue, so it cannot sit in an ibValuePtr; it holds through SourceIncrRef / SourceDecrRef,
// which ARE the refcount of the value that implements it. What hands out a new source (a form's
// CreateSourceObject) answers with one — a new data object is born owned — and what borrows a source
// for a while (CreateAndBuildForm) holds it in one.
// ----------------------------------------------------------------------------

template <class T>
class ibSourcePtr {
public:

	constexpr ibSourcePtr() = default;
	constexpr ibSourcePtr(nullptr_t) {}

	explicit ibSourcePtr(T* ptr) { Bind(ptr); }

	ibSourcePtr(const ibSourcePtr& to_copy) { Bind(to_copy.m_ptr); }

	// generalized copy ctor: U* must be convertible to T*
	template <typename U>
	ibSourcePtr(const ibSourcePtr<U>& to_copy) { Bind(static_cast<U*>(to_copy)); }

	~ibSourcePtr() { Reset(); }

	ibSourcePtr& operator = (const ibSourcePtr& other) {
		if (m_ptr != other.m_ptr) { Reset(); Bind(other.m_ptr); }
		return *this;
	}

	inline T* operator->() const { return m_ptr; }
	inline operator T* () const { return m_ptr; }
	inline explicit operator bool() const noexcept { return m_ptr != nullptr; }

private:

	void Bind(T* ptr) {
		m_ptr = ptr;
		if (m_ptr != nullptr) m_ptr->SourceIncrRef();
	}

	void Reset() {
		T* const ptr = m_ptr;
		m_ptr = nullptr;
		if (ptr != nullptr) ptr->SourceDecrRef();
	}

	T* m_ptr = nullptr;
};

// A FIELD MADE OF A COLUMN — one a source offers beside its columns (a value table: a column's total), its id the
// column's own made one of that kind: negative (a declared column's is positive, 0 is none), the id with its sign
// (zigzag) in the digits above the kind, the kind the low octal digit — never 0, so never a negative multiple of 8,
// which a source's own tables are (g_settingsFilterId…). Two equal numbers — one kind over one column.
enum class ibSyntheticKind : ibSourceId {
	Total = 1,   // a column's total
	Field = 2,
	Other = 3,
	// A column added to a tabular section's rows by a form that shows it — kept with the rows while the form is open,
	// never stored with the object; the number it stands over is the form's own id of it (ibFormId), not a column's.
	Added = 4
};

constexpr ibSourceId SyntheticId(ibSyntheticKind kind, ibSourceId value)
{
	const ibSourceId zigzag = value < 0 ? -value * 2 + 1 : value * 2;
	return -(zigzag * 8 + static_cast<ibSourceId>(kind));
}

// …AND BACK: whether `id` is one of that KIND, and the column's id it stands over (`value`).
constexpr bool SyntheticValue(ibSyntheticKind kind, ibSourceId id, ibSourceId& value)
{
	if (id >= 0 || -id % 8 != static_cast<ibSourceId>(kind))
		return false;
	const ibSourceId zigzag = -id / 8;
	value = zigzag % 2 != 0 ? -(zigzag - 1) / 2 : zigzag / 2;
	return true;
}

// Global alias so every existing 'ibSourceExplorer' spelling keeps resolving now the type is nested.
using ibSourceExplorer = ibSourceDataObject::ibSourceExplorer;

#endif
