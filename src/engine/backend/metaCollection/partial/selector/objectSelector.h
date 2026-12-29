#ifndef _SELECTOR_H__
#define _SELECTOR_H__

#include "backend/metaCollection/partial/commonObject.h"
#include "backend/objCtor.h"                  // the selection's type ctor names the value
#include "backend/query/dataQueryBuilder.h"   // L3 door — the shared keyset-cursor engine

// ibValueSelectorDataObject — a script-facing forward cursor (the selection surface)
// over ONE queryable. Pure keyset: the statement is built ONCE (lazily, on the first
// fetch), and every Next() fetches the single row after the anchor and re-anchors on
// it; Reset() rewinds the anchor to the start. No buffer, no full scan. The base owns
// the whole cursor drive; a subclass supplies only the anchor transport + the value
// surface (3 small hooks). A template over the value its row is — an object's data
// (ibValueDataObjectDynamicMembers) for a record's selection, plain members for a register's and a
// journal's — so the row is ONE value: no second ibValue beside the cursor's.
template <class TValue> requires std::derived_from<TValue, ibValue>
class ibValueSelectorDataObject : public TValue {
	public:

	template <class... TArgs>
	ibValueSelectorDataObject(TArgs&&... args) : TValue(std::forward<TArgs>(args)...) {}

	// Not copyable: the cursor and the row it stands on are this selector's alone. Said out loud because the
	// forwarding constructor above would otherwise be taken for the copy and the move an exported subclass
	// defines (MSVC defines every implicit member of an exported class) — and the value below copies neither.
	ibValueSelectorDataObject(const ibValueSelectorDataObject&) = delete;
	ibValueSelectorDataObject(ibValueSelectorDataObject&&) = delete;
	ibValueSelectorDataObject& operator = (const ibValueSelectorDataObject&) = delete;

	// Advance to the next row after the anchor (false = exhausted / studio mode).
	bool Next() {
		// Universal cursor drive: studio mode never iterates; otherwise advance one row
		// past the anchor through the shared keyset step.
		if (appData->StudioMode())
			return false;
		return FetchNext();
	}

	//is empty
	virtual bool IsEmpty() const override {
		return false;
	}

	//get metaData from object
	virtual const ibValueMetaObjectGenericData* GetMetaObject() const = 0;

	//Get ref class
	virtual ibClassId GetClassType() const override {
		return GetMetaObject()->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_Selection);
	}

	//types
	virtual ibString GetClassName() const override {
		return GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Selection);
	}

	virtual ibString GetString() const override { return GetClassName(); }

protected:

	// Rewind the cursor to the start (anchor cleared). Per-subclass: clears its anchor
	// + current row (and, in studio mode, populates studio values).
	virtual void Reset() = 0;

	// The shared keyset-cursor step: build the statement once (From + page cache +
	// effective sort), then fetch the ONE row after the anchor, re-anchor on it, and
	// materialise it. The SQL renders once per shape and only the anchor params rebind,
	// so the build-once page cache hits across calls. False = exhausted.
	bool FetchNext() {
		if (!m_query) {
			// Build the statement once: From the source + the effective ORDER BY (identity
			// tail). Reused across every Next() — only the anchor (a bound param) changes.
			m_query = std::make_unique<ibDataQueryBuilder>();
			m_query->From(GetQueryable());
			ApplyFilter(*m_query);
			m_effective = ibDataQueryBuilder::EffectiveSort(GetQueryable(),
				std::vector<ibQuerySortItem>());
		}

		ibReadPageRequest page;
		page.m_direction = ibFetchDirection::Forward;
		page.m_count     = 1;
		ApplyAnchor(page);   // sets the keyset anchor (no-op on the first row)

		ibDataQueryResult selection = m_query->Execute(page);
		if (!selection.Next())
			return false;   // exhausted / empty — anchor untouched

		CaptureAnchor(selection);    // re-anchor on the fetched row (before MaterialiseRow uses the key)
		MaterialiseRow(selection);
		return true;
	}

	// --- per-metatype hooks (the only parts that differ) ---------------------
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const = 0;          // the source to page
	virtual void ApplyFilter(ibDataQueryBuilder& query) const {}         // the selection's own conditions, once, after From
	virtual bool ApplyAnchor(ibReadPageRequest& page) const = 0;         // anchor -> page; false = no anchor (first row)
	virtual void CaptureAnchor(const ibDataQueryResult& selection) = 0;  // current row -> anchor
	virtual void MaterialiseRow(const ibDataQueryResult& selection) = 0; // current row -> value surface

	// --- shared cursor state (built once on the first FetchNext) -------------
	std::unique_ptr<ibDataQueryBuilder>  m_query;       // the statement (null = not built yet)
	std::vector<ibQuerySortItem>         m_effective;   // effective ORDER BY (identity tail)
};

class BACKEND_API ibValueSelectorRecordDataObject : public ibValueSelectorDataObject<ibValueDataObjectDynamicMembers> {
	public:

	// `filter` — what the manager's Select was given to narrow to: a structure, a field to its value. Undefined narrows
	// nothing.
	ibValueSelectorRecordDataObject(const ibValueMetaObjectRecordDataMutableRef* metaObject, const ibValue& filter = ibValue());

	virtual ibValuePtr<ibValueRecordDataObjectRef> GetObject(const ibGuid& guid) const;

	//get metaData from object
	virtual const ibValueMetaObjectRecordData* GetMetaObject() const {
		return m_metaObject;
	}

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call

	//attribute
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

protected:

	virtual void Reset();

	// The anchor IS m_objGuid (catalog row-key tiebreaker; invalid = from the start).
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const { return m_metaObject->GetQueryable(); }
	virtual void ApplyFilter(ibDataQueryBuilder& query) const;
	virtual bool ApplyAnchor(ibReadPageRequest& page) const;
	virtual void CaptureAnchor(const ibDataQueryResult& selection);
	virtual void MaterialiseRow(const ibDataQueryResult& selection);

protected:

	const ibValueMetaObjectRecordDataMutableRef* m_metaObject;
	ibValue                                      m_filter;       // a structure, a field to its value — empty narrows nothing

	// The keyset cursor: the fetched row's value for every effective-sort column, in that order.
	std::vector<ibValue> m_anchorSort;
};

// A recorder's selection — a record's, over a period as well: both bounds its date's and inclusive, an empty one
// bounding nothing, as a journal's.
class BACKEND_API ibValueSelectorRecorderDataObject : public ibValueSelectorRecordDataObject {
	public:
	ibValueSelectorRecorderDataObject(const ibValueMetaObjectRecordDataRecorderRef* metaObject,
		const ibValue& from = ibValue(), const ibValue& to = ibValue(), const ibValue& filter = ibValue());

protected:

	virtual void ApplyFilter(ibDataQueryBuilder& query) const override;

	std::shared_ptr<const ibBackendQueryColumn> m_date;   // the recorder's date
	ibValue                                     m_from;   // the period — empty bounds nothing
	ibValue                                     m_to;
};

/////////////////////////////////////////////////////////////////////////////

class BACKEND_API ibValueSelectorRegisterDataObject :
	public ibValueSelectorDataObject<ibValueDynamicMembers> {
	public:
	// `period` — the attribute the records are dated by (null: they are not); the bounds are its, both included, an empty
	// one bounding nothing; `filter` — a structure, a field to its value.
	ibValueSelectorRegisterDataObject(const ibValueMetaObjectRegisterData* metaObject, const ibValueMetaObjectAttributeBase* period,
		const ibValue& from = ibValue(), const ibValue& to = ibValue(), const ibValue& filter = ibValue());

	virtual ibValuePtr<ibValueRecordManagerObject> GetRecordManager(const ibRowMetaValues& keyValues) const;

	//get metaData from object
	virtual const ibValueMetaObjectRegisterData* GetMetaObject() const {
		return m_metaObject;
	}

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call

	//attribute
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

protected:

	virtual void Reset();

	// A register has no single row-key, so the anchor is the row's value at every
	// effective-sort column (m_anchorSort; empty = from the start).
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const { return m_metaObject->GetQueryable(); }
	virtual void ApplyFilter(ibDataQueryBuilder& query) const override;
	virtual bool ApplyAnchor(ibReadPageRequest& page) const;
	virtual void CaptureAnchor(const ibDataQueryResult& selection);
	virtual void MaterialiseRow(const ibDataQueryResult& selection);

protected:

	const ibValueMetaObjectRegisterData* m_metaObject;
	std::shared_ptr<const ibBackendQueryColumn> m_date;     // the records' date — null where they have none
	ibValue                                     m_from;     // the period — empty bounds nothing
	ibValue                                     m_to;
	ibValue                                     m_filter;   // a structure, a field to its value — empty narrows nothing

	ibRowMetaValues      m_keyValues;    // current row identity (GetRecordManager / GetPropVal)
	ibRowMetaValues      m_current;      // current row attributes — GetPropVal's SSOT
	std::vector<ibValue> m_anchorSort;   // keyset anchor (effective-sort values; empty = start)
};

/////////////////////////////////////////////////////////////////////////////

// A journal's selection — a row per document of every kind it lists, with the journal's columns; GetObject is the
// object of the document the row is, of the kind its reference names. Over a period, both bounds the date's and
// inclusive, an empty one bounding nothing. Over the reading it was made on: a journal whose documents change
// reads anew, and whoever still reads the old one keeps it until done.
class BACKEND_API ibValueSelectorDocumentJournalDataObject :
	public ibValueSelectorDataObject<ibValueDynamicMembers> {
	public:
	ibValueSelectorDocumentJournalDataObject(const class ibValueMetaObjectDocumentJournal* metaObject,
		const ibValue& from = ibValue(), const ibValue& to = ibValue(), const ibValue& filter = ibValue());

	virtual ibValuePtr<ibValueRecordDataObjectRef> GetObject() const;

	//get metaData from object
	virtual const ibValueMetaObjectGenericData* GetMetaObject() const;

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call

	//attribute
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

protected:

	virtual void Reset();

	// No single row-key either — the anchor is the row's value at every effective-sort column, as a register's.
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const { return m_queryable; }
	virtual void ApplyFilter(ibDataQueryBuilder& query) const;
	virtual bool ApplyAnchor(ibReadPageRequest& page) const;
	virtual void CaptureAnchor(const ibDataQueryResult& selection);
	virtual void MaterialiseRow(const ibDataQueryResult& selection);

protected:

	const class ibValueMetaObjectDocumentJournal* m_metaObject;
	std::shared_ptr<const ibBackendQueryable>     m_queryable;    // the reading this selection is made on
	std::shared_ptr<const ibBackendQueryColumn>   m_date;         // …and its rows' date
	ibValue                                       m_from;         // the period — empty bounds nothing
	ibValue                                       m_to;
	ibValue                                       m_filter;       // a structure, a field to its value — empty narrows nothing

	ibRowMetaValues      m_current;      // current row, by the journal's column ids — GetPropVal's SSOT
	std::vector<ibValue> m_anchorSort;   // keyset anchor (effective-sort values; empty = start)
};

#endif
