#include "objectSelector.h"

#include "backend/metaCollection/partial/tabularSection/tabularSection.h"

#include "backend/appData.h"
#include "backend/session/session.h"
#include "backend/query/queryException.h"   // ibBackendQueryNameException — a filter naming no field
#include "backend/query/dataQueryBuilder.h"   // L3 door — selector reads
#include "backend/system/value/valueMap.h"    // ibValueStructure — the filter a record's Select is given

/////////////////////////////////////////////////////////////////////////
// What a selection is narrowed by — said once, for every kind of it.
/////////////////////////////////////////////////////////////////////////

// The filter: each field by the name a query's WHERE writes it, the source resolving it — and a name it does not know
// is refused, not dropped: a dropped condition is a wrong answer that looks right.
static void WhereFields(ibDataQueryBuilder& query, const std::shared_ptr<const ibBackendQueryable>& source,
	const ibValueMetaObject* metaObject, const ibValue& filter)
{
	ibValueStructure* fields = nullptr;
	if (!filter.ConvertToValue(fields) || fields == nullptr)
		return;
	for (long key = 0; key < fields->GetNProps(); ++key) {
		const ibString name = fields->GetPropName(key);
		const std::shared_ptr<const ibBackendQueryColumn> col = source->ResolveColumnByName(name);
		if (col == nullptr)
			ibBackendQueryNameException::Error(_("filter names '%s', which is not a field of '%s'"), name, metaObject->GetName());
		ibValue value;
		fields->GetPropVal(key, value);
		query.Where(col, value);
	}
}

// The period, by the rows' date: both bounds inclusive, an empty one bounding nothing.
static void WherePeriod(ibDataQueryBuilder& query, const std::shared_ptr<const ibBackendQueryColumn>& date,
	const ibValue& from, const ibValue& to)
{
	if (!from.IsEmpty())
		query.WhereCompare(date, ibQueryFilterOp::GreaterEqual, from);
	if (!to.IsEmpty())
		query.WhereCompare(date, ibQueryFilterOp::LessEqual, to);
}

/////////////////////////////////////////////////////////////////////////
// Record selector (catalog / document / chart) — anchor = m_objGuid.
/////////////////////////////////////////////////////////////////////////

void ibValueSelectorRecordDataObject::Reset()
{
	// Anchor = the start (m_objGuid invalid). The statement / page cache persist.
	m_objGuid.reset(); m_newObject = false;
	m_anchorSort.clear();
	ClearAll();
	// Studio mode never iterates (Next() returns false); GetPropVal reads these
	// studio values directly, so populate them up front.
	if (appData->StudioMode()) {
		for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
			if (m_metaObject->IsDataReference(object->GetAppMetaId()))
				continue;
			SetObjectValue(object->GetAppMetaId(), object->CreateValue());
		}
		for (const auto object : m_metaObject->GetTableArrayObject())
			SetObjectValue(object->GetAppMetaId(), new ibValueTabularSectionDataObjectRef(this, object));
	}
}

void ibValueSelectorRecordDataObject::ApplyFilter(ibDataQueryBuilder& query) const
{
	WhereFields(query, GetQueryable(), m_metaObject, m_filter);
}

// …and a recorder's period, by its date.
void ibValueSelectorRecorderDataObject::ApplyFilter(ibDataQueryBuilder& query) const
{
	ibValueSelectorRecordDataObject::ApplyFilter(query);
	WherePeriod(query, m_date, m_from, m_to);
}

bool ibValueSelectorRecordDataObject::ApplyAnchor(ibReadPageRequest& page) const
{
	if (!m_objGuid.isValid())
		return false;   // first row — no keyset clause
	page.m_hasAnchor        = true;
	page.m_anchorSortValues = m_anchorSort;   // effective-sort order, the way the door binds it
	return true;
}

void ibValueSelectorRecordDataObject::CaptureAnchor(const ibDataQueryResult& selection)
{
	// The row's key is a REFERENCE - the primary key EffectiveSort appends. Read as a string it
	// gave the presentation, so the guid never parsed and the anchor was never taken to exist.
	// The value is held in a local because ConvertToValue hands out a pointer it owns.
	const ibValue key = selection.GetValue(m_effective.back().m_col);
	ibValueReferenceDataObject* reference = nullptr;
	if (key.ConvertToValue(reference) && reference != nullptr)
		m_objGuid = reference->GetGuid().GetGuid();
	else
		m_objGuid.reset();

	// And the values the keyset compares against, one per effective-sort column: the page
	// request carried m_hasAnchor with nothing to compare it to.
	m_anchorSort.clear();
	m_anchorSort.reserve(m_effective.size());
	for (const auto& c : m_effective)
		if (c.m_col != nullptr)
			m_anchorSort.push_back(selection.GetValue(c.m_col));
}

void ibValueSelectorRecordDataObject::MaterialiseRow(const ibDataQueryResult& selection)
{
	// Self reference (keyed by the object's metaId, the way GetPropVal expects) + every
	// non-reference attribute + the row's tabular sections.
	ClearAll();
	SetObjectValue(m_metaObject->GetAppMetaId(), selection.GetValue(m_metaObject->GetDataReference()->GetQueryColumn()));
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject())
		if (!m_metaObject->IsDataReference(object->GetAppMetaId()) && object->GetQueryColumn() != nullptr)
			SetObjectValue(object->GetAppMetaId(), selection.GetValue(object->GetQueryColumn()));
	// The previous row's sections are let go here; one somebody still holds keeps this selector with it
	// (valueInfo.h), and keeps the rows it was read with.
	for (const auto object : m_metaObject->GetTableArrayObject()) {
		auto* const table = new ibValueTabularSectionDataObjectRef(this, object);
		SetObjectValue(object->GetAppMetaId(), table);
		table->LoadData(m_objGuid);
	}
}

/////////////////////////////////////////////////////////////////////////
// Register selector (info / accum / accounting) — anchor = effective-sort values.
/////////////////////////////////////////////////////////////////////////

void ibValueSelectorRegisterDataObject::Reset()
{
	// Anchor = the start. No buffer, no key->row map — just the current row + anchor.
	m_keyValues.clear();
	m_current.clear();
	m_anchorSort.clear();
}

void ibValueSelectorRegisterDataObject::ApplyFilter(ibDataQueryBuilder& query) const
{
	WhereFields(query, GetQueryable(), m_metaObject, m_filter);
	WherePeriod(query, m_date, m_from, m_to);
}

bool ibValueSelectorRegisterDataObject::ApplyAnchor(ibReadPageRequest& page) const
{
	if (m_anchorSort.empty())
		return false;   // first row — no keyset clause
	page.m_hasAnchor        = true;
	page.m_anchorSortValues = m_anchorSort;   // effective-sort order; no row-key guid
	return true;
}

void ibValueSelectorRegisterDataObject::CaptureAnchor(const ibDataQueryResult& selection)
{
	// A register has no single row-key — anchor on every effective-sort column, bound
	// in EXACTLY this order by the door's BuildAnchorPredicate.
	m_anchorSort.clear();
	m_anchorSort.reserve(m_effective.size());
	for (const auto& c : m_effective)
		if (c.m_col != nullptr)
			m_anchorSort.push_back(selection.GetValue(c.m_col));
}

void ibValueSelectorRegisterDataObject::MaterialiseRow(const ibDataQueryResult& selection)
{
	// Identity (the shape GetRecordManager / GetPropVal expect) + the row's attributes.
	m_keyValues.clear();
	if (m_metaObject->HasRecorder()) {
		ibValueMetaObjectAttributePredefined* attrRecorder = m_metaObject->GetRegisterRecorder();
		ibValueMetaObjectAttributePredefined* attrLine     = m_metaObject->GetRegisterLineNumber();
		ibASSERT(attrRecorder && attrLine);
		m_keyValues[attrRecorder->GetColumnId()] = selection.GetValue(attrRecorder->GetQueryColumn());
		m_keyValues[attrLine->GetColumnId()]     = selection.GetValue(attrLine->GetQueryColumn());
	}
	else {
		for (const auto object : m_metaObject->GetGenericDimensionArrayObject())
			m_keyValues[object->GetColumnId()] = selection.GetValue(object->GetQueryColumn());
	}

	m_current.clear();
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject())
		m_current[object->GetColumnId()] = selection.GetValue(object->GetQueryColumn());
}

/////////////////////////////////////////////////////////////////////////
// Journal selector — anchor = effective-sort values, as a register's.
/////////////////////////////////////////////////////////////////////////

void ibValueSelectorDocumentJournalDataObject::Reset()
{
	m_current.clear();
	m_anchorSort.clear();
}

void ibValueSelectorDocumentJournalDataObject::ApplyFilter(ibDataQueryBuilder& query) const
{
	WhereFields(query, m_queryable, GetMetaObject(), m_filter);
	WherePeriod(query, m_date, m_from, m_to);
}

bool ibValueSelectorDocumentJournalDataObject::ApplyAnchor(ibReadPageRequest& page) const
{
	if (m_anchorSort.empty())
		return false;   // first row — no keyset clause
	page.m_hasAnchor        = true;
	page.m_anchorSortValues = m_anchorSort;
	return true;
}

void ibValueSelectorDocumentJournalDataObject::CaptureAnchor(const ibDataQueryResult& selection)
{
	m_anchorSort.clear();
	m_anchorSort.reserve(m_effective.size());
	for (const auto& c : m_effective)
		if (c.m_col != nullptr)
			m_anchorSort.push_back(selection.GetValue(c.m_col));
}

void ibValueSelectorDocumentJournalDataObject::MaterialiseRow(const ibDataQueryResult& selection)
{
	// Every column of the reading, the document's type among them, by its id.
	m_current.clear();
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : m_queryable->GetQueryColumns())
		m_current[column->GetColumnId()] = selection.GetValue(column);
}
