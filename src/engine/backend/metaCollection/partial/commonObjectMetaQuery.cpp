////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : metadata-side DATA glue - the queryable face and the row dump /
//	              restore, DELEGATED to the L3-3 mover (ibDataMover): this file only
//	              vends the table + columns + key shape. db_query (the local channel),
//	              no ses_query. The structure DECLARATION (ContributeTables ->
//	              ibSchemaSnapshot) moved out to commonObjectSchema.cpp.
////////////////////////////////////////////////////////////////////////////

#include "commonObject.h"

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseErrorCodes.h"

#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/partial/reference/reference.h"       // ibValueReferenceDataObject (materialisation)
#include "backend/query/dataQueryBuilder.h"                           // L3 write door (predefined seeding) + ibBackendColumnRawDB
#include "backend/objCtor.h"                                          // ibCtorMetaValueType (reference-target resolution)
#include "backend/system/value/valuePointInTime.h"                    // g_valuePointInTimeCLSID — the moment column assembles one
#include "backend/system/value/valueArray.h"                          // ibValueArray — what the order column reads as
#include "backend/system/value/valueType.h"                           // ibValueTypeDescription::AdjustValue — the empty value of a declared type
#include "backend/metaData.h"                                         // ibMetaData::GetTypeCtor
#include "backend/databaseLayer/databaseQueryBuilder.h"               // ibDdlStatement / ibQueryStatement / ibQueryResult (L2)
#include "backend/query/columnLayout.h"                               // ColumnFieldNames (column field list via ibBackendQueryColumn)
#include "backend/query/provider/database/columnCodec.h"              // ibColumnCodec::ReadField — a sort part / a moment read off its field
#include "backend/query/provider/database/structure/schemaBuilder.h"  // ibSchemaBuilder — the L3-2 schema door (DDL apply + barrier)
#include "backend/query/provider/database/structure/structureBatch.h" // ibStructureBatch — per-table DDL/seed batch the Process* fill
#include "backend/query/provider/database/structure/schemaSnapshot.h" // ibSchemaSnapshot / SnapshotOf — declarative structure (the differ's input)

// By the APPLICATION'S metaId — the application's own (package 0) named as always, a package's with its number after
// (ibPhysicalName).
ibString ibValueMetaObjectRecordDataRef::GetPhysicalTableName() const
{
	ibASSERT(m_metaId != 0);
	return ibPhysicalName(GetClassName(), GetAppMetaId());
}

// --- value(<Kind>.<Name>.<Member>) resolution (L4-1 literal reference constant) ------------------------------
// A pure try-resolve: TRUE + the value in `out`, FALSE when the member is unknown (the query engine raises the
// exception, so the error carries the query source span — Max). The GENERIC metaobject has no constants; a
// reference record vends EmptyRef; the hierarchy level adds predefined items. No throw here.

bool ibValueMetaObjectGenericData::ResolveQueryConstant(const ibString& /*member*/, ibValue& /*out*/) const
{
	return false;
}

// ⭐⭐ A METAOBJECT THAT DECLARES NO LIMIT NARROWS TO ITS OWN CLASS — the answer a plain reference field
// gives when it governs another: whoever put a counterparty in the first one sees counterparties offered
// in the second. Written here for every metaobject at once, so the verb's `out` is filled on every road
// and the bool means one thing throughout: the value came through as it was.
//
// ⭐ AND THE EMPTY VALUE IS MADE THE WAY THE TREE ALREADY MAKES IT — the metadata this metaobject belongs
// to, handed to the same adjustment a field's own type uses (Max, 2026-09-24: "you have the metadata, you
// pass it to AdjustValue and it makes the empty reference for you"). Nothing new builds a reference here,
// and a class the registry cannot make — a register, a constant, anything that is not a reference at all —
// comes back undefined, which is the honest answer for a thing no value can narrow to.
bool ibValueMetaObjectGenericData::AdjustOutValue(const ibValueDataObject& /*element*/, const ibValue& varValue,
	ibValue& out) const
{
	const ibTypeDescription mine(reference_to_clsid(GetAppMetaId(), clsid_metaclass(GetClassType())));
	if (mine.ContainType(varValue.GetClassType())) {
		out = varValue;
		return true;
	}

	out = ibValueTypeDescription::AdjustValue(mine, GetMetaData());
	return false;
}

bool ibValueMetaObjectRecordDataRef::ResolveQueryConstant(const ibString& member, ibValue& out) const
{
	if (member.CmpNoCase(ibRefMember::EmptyRef) != 0)
		return false;
	out = ibValue(ibValueReferenceDataObject::Create(this));
	return true;
}

// ADDITIVE, like every other override in this family: the parent answers what it declares
// (EmptyRef, spelled ONCE where the reference itself lives) and the level below adds what it has.
// Re-spelling the base's own constant here would be a second place to change it.
bool ibValueMetaObjectRecordDataEnumRef::ResolveQueryConstant(const ibString& member, ibValue& out) const
{
	if (ibValueMetaObjectRecordDataRef::ResolveQueryConstant(member, out))
		return true;
	// The members ARE this object's constants — the same reference the manager hands a script
	// (ibValueManagerDataObjectEnumeration::GetPropVal), resolved by the name the author wrote.
	for (const ibValueMetaObjectEnum* object : GetEnumObjectArray()) {
		if (object == nullptr || object->GetName().CmpNoCase(member) != 0)
			continue;
		out = ibValue(ibValueReferenceDataObject::Create(this, object->GetGuid()));
		return true;
	}
	return false;
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::ResolveQueryConstant(const ibString& member, ibValue& out) const
{
	if (ibValueMetaObjectRecordDataRef::ResolveQueryConstant(member, out))
		return true;
	if (const ibPredefinedItemDescription* const pv = FindPredefinedValue(member)) {
		out = ibValue(ibValueReferenceDataObject::Create(this, pv->m_guid));
		return true;
	}
	return false;
}


////////////////////////////////////////////////////////////////////////////////////////////////////////////

// (Table-data dump / restore is NOT per-object — the orchestrator drives the whole application's
//  ContributeTables snapshot through the L3-3 mover. See ibMetaDataApplicationStorage::Dump/
//  RestoreDataFromBuffer in metadataApplication.cpp.)

ibString ibValueMetaObjectRegisterData::GetPhysicalTableName() const
{
	ibASSERT(m_metaId != 0);
	return ibPhysicalName(GetClassName(), GetAppMetaId());
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////

// (RegisterData / RecordData dump & restore are GONE — the orchestrator moves every table's rows off
//  the application's ContributeTables snapshot through the L3-3 mover. A register simply declares its table
//  there; the mover reads "no uuid scaffold -> INSERT" off that structure.)

// --- vended queryables — the L3 navigation LIVES here, not on the metaobject ---
// The metaobject vends one of these (a stable member) via GetQueryable() and provides
// only primitives (FindObjectByFilter / GetPhysicalTableName / IsDataReference / guidName);
// the queryable owns the query-interface logic, reaching the concrete leaf through the
// metaobject's virtual primitives. (decouple §22.4e)

// catalog / document / charts / enums — identity = the row-key column (guidName);
// the reference attribute is the row's own key.
// (ibRecordQueryable's bodies are in commonObject.h, at the end — a template's definitions belong
//  where whoever instantiates it can see them.)
// The uniqueness key (UPSERT match + dot-walk self-reference + row identity) — the data-reference
// attribute (the pure-guid self-reference blob the row stores; type is the _RTRef column). The provider reads its
// Reference field for the join key and its fields for the match. No GetRowKeyColumn /
// IsReferenceAttribute / GetReferenceKeyColumn / GetIdentitySort — all of them derive from this one
// authority, and the last of them was retired for pretending to be a second one: it answered with a
// SORT whose tail happened to be the key, so a source that sorts by something else first (an
// enumeration, by Order) handed a number to everyone who wanted identity.
// (docs/private/query-language-arc.md §22.1)
// ⚠ THE ROW KEY IS NOT AN ALTERNATIVE ANSWER HERE, however well it fits a source that stores no reference
// of its own (an enumeration). This key is read by TWO tiers that want different things from it: the cursor
// expands it into PHYSICAL fields, where the row key is exactly right — and the composer writes its NAME into
// query TEXT, where the row key is `Row_RRRef`, a physical field the query language deliberately does not
// know (columnLayout.h § THE ROW KEY). Answering with it made the enum's ordering right and every
// text-rendered read wrong ("unknown attribute 'Row_RRRef'"), which is how the quick choice stopped opening.
// Whatever fixes an enum's ordering belongs at the tier that expands fields, not in what the key IS.

// ⭐⭐ THE ORDER OF A REFERENCE KIND, AS A COLUMN (commonObject.h) — ONE NAME for the whole family, so a walk through
// a reference of several kinds finds each kind's own.
ibString ibBackendColumnSortOrder::GetName()         const { return ibT("SortOrder"); }
ibString ibBackendColumnSortOrder::GetSynonym()      const { return _("Sort order"); }
ibString ibBackendColumnSortOrder::GetPhysicalName() const { return GetName(); }   // none of its own — see the layout

// Nothing declared it, so its id is minted over what it belongs to: its kind's own number, which no other column of
// any source carries (queryColumn.h, SyntheticId).
ibQueryId ibBackendColumnSortOrder::GetColumnId() const
{
	return SyntheticId(SyntheticKind::Derived, m_owner->GetAppMetaId());
}

// IT LIES IN THE FIELDS OF ITS PARTS, one after the other, and nothing else — the moment's rule
// (ibBackendColumnPointInTime::DescribeLayout, below): without the parts' type tags, since each part's type was
// chosen when the kind named it, and two tags under one prefix is a statement Firebird refuses.
std::vector<ibColumnSlot> ibBackendColumnSortOrder::DescribeLayout() const
{
	std::vector<ibColumnSlot> slots;
	for (const std::shared_ptr<const ibBackendQueryColumn>& part : m_parts()) {
		if (part == nullptr) continue;
		for (const ibColumnSlot& slot : DescribeColumnLayout(*part))
			if (slot.m_role != ibColumnRole::Discriminator)
				slots.push_back(slot);
	}
	return slots;
}

// …and it reads as its parts' values, in that order — each by the part's own field name and role, no tag
// consulted, exactly as the moment reads its halves. An ARRAY orders element by element, so in memory a sort by
// this column compares what the server's ORDER BY compares.
bool ibBackendColumnSortOrder::ReadValue(const ibString& /*fieldName*/, const ibMetaData* metaData,
	ibValue& retValue, ibQueryResult& result, bool createData) const
{
	std::vector<ibValue> values;
	for (const std::shared_ptr<const ibBackendQueryColumn>& part : m_parts()) {
		if (part == nullptr) continue;
		const ibColumnSlot slot = FirstValueSlot(*part);
		ibValue value;
		if (slot.m_role == ibColumnRole::ReferenceId)   // a reference takes its own pair off its base name
			ibColumnCodec::ReadField(part->GetPhysicalName(), ibFieldTypes_Reference, *part, metaData, value, result, createData);
		else
			ibColumnCodec::ReadField(slot.m_name, ibPersistedTypeTag(slot.m_role), *part, metaData, value, result, createData);
		values.push_back(value);
	}
	retValue = new ibValueArray(values);
	return true;
}

ibValue ibBackendColumnSortOrder::AdjustValue(const ibValue& varValue) const
{
	ibValueReferenceDataObject* reference = nullptr;
	if (!varValue.ConvertToValue(reference) || reference == nullptr)
		return varValue;
	// By the parts of its OWN kind: a payment past which receipts are asked for has a date of its own.
	if (reference->GetMetaObjectRef() != m_owner) {
		const std::shared_ptr<const ibBackendQueryable> kind = reference->GetMetaObjectRef()->GetQueryable();
		const std::shared_ptr<const ibBackendQueryColumn> order = kind != nullptr ? kind->GetSortColumn() : nullptr;
		return order != nullptr ? order->AdjustValue(varValue) : varValue;
	}
	std::vector<ibValue> held;
	for (const std::shared_ptr<const ibBackendQueryColumn>& part : m_parts()) {
		if (part == nullptr) continue;
		ibValue value;
		if (!reference->GetValueByMetaId(part->GetColumnId(), value))
			return varValue;
		held.push_back(value);
	}
	return ibValue(new ibValueArray(held));
}

void ibBackendColumnSortOrder::BindValue(ibQueryStatement& statement, const ibMetaData* metaData,
	const ibValue& value, int& position) const
{
	ibValueArray* order = nullptr;
	value.ConvertToValue(order);
	size_t at = 0;
	for (const std::shared_ptr<const ibBackendQueryColumn>& part : m_parts()) {
		if (part == nullptr) continue;
		const std::vector<ibColumnSlot> slots = DescribeColumnLayout(*part);
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), ColumnFieldNames(*part));
		int first = 1;
		ibColumnCodec::WriteValue(*part, metaData, order != nullptr && at < order->Values().size() ? order->Values()[at] : ibValue(), &capture, first);
		++at;
		const std::vector<ibQueryExprPtr>& bound = capture.CapturedValues();
		for (size_t i = 0; i < slots.size(); ++i) {
			if (slots[i].m_role == ibColumnRole::Discriminator)
				continue;   // as the layout leaves it out
			const ibQueryExprPtr given = i < bound.size() ? bound[i] : nullptr;
			if (given != nullptr && given->m_blob.GetDataLen() > 0)
				statement.SetParamBlob(position++, given->m_blob.GetData(), static_cast<long>(given->m_blob.GetDataLen()));
			else
				ibBindParam(&statement, position++, given != nullptr ? given->m_const : ibValue());
		}
	}
}

const ibMetaData* ibBackendColumnSortOrder::GetMetaData() const { return m_owner->GetMetaData(); }

// ⭐ AN ENUMERATION IS ORDERED AS ITS AUTHOR DECLARED, then by the reference.
ibEnumQueryable::ibEnumQueryable(const ibValueMetaObjectRecordDataEnumRef* meta)
	: ibRecordQueryable<ibValueMetaObjectRecordDataEnumRef>(meta) {}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibEnumQueryable::GetSortParts() const
{
	return { m_meta->GetDataOrder()->GetQueryColumn(), m_meta->GetDataReference()->GetQueryColumn() };
}

// ⭐⭐ THE DOCUMENT'S READING CARRIES ITS MOMENT — its PointInTime, lying in its date and then in its reference.
ibRecorderQueryable::ibRecorderQueryable(const ibValueMetaObjectRecordDataRecorderRef* meta)
	: ibRecordQueryable<ibValueMetaObjectRecordDataRecorderRef>(meta),
	  m_momentColumn(std::make_shared<ibBackendColumnPointInTime>(meta->GetPointInTime(), meta->GetDocumentDate(), meta->GetDataReference())) {}

// …and it is a field of this source like any other, so `SELECT *` carries it and a query naming it resolves to
// the column that knows how to build it — without it the field tree offered a name the query could not resolve,
// a field that exists only on screen (the tabular section lists `Ref` the same way). Nothing stores it, so the
// projection writes no field for it; the READ constructs it out of the date and the reference, which the same
// select carries anyway.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibRecorderQueryable::GetQueryColumns() const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols =
		ibRecordQueryable<ibValueMetaObjectRecordDataRecorderRef>::GetQueryColumns();
	cols.push_back(m_momentColumn);
	return cols;
}

// ⭐ A DOCUMENT IS ORDERED BY ITS MOMENT — the very two columns the moment lies in (DescribeLayout below).
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibRecorderQueryable::GetSortParts() const
{
	return { m_meta->GetDocumentDate()->GetQueryColumn(), m_meta->GetDataReference()->GetQueryColumn() };
}

// ==========================================================================
// ibRecorderQueryable::ibBackendColumnPointInTime — THE MOMENT READS ITSELF (commonObject.h).
//
// It has no field, so there is no `_TYPE` tag to dispatch on and the default read cannot describe it.
// What it does have is the two columns it stands for: the DATE it happened at and the RECORD standing
// there. Each is read exactly as it is read anywhere else — through its own column, by its own rules —
// and the pair is handed to the value type, which is what knows how to be a moment.
//
// Nothing about moments is written in the codec, and nothing about columns is written in the value:
// the column asks for two values, the type makes one out of them.
// ==========================================================================

ibString ibRecorderQueryable::ibBackendColumnPointInTime::GetName()         const { return m_moment->GetName(); }
ibString ibRecorderQueryable::ibBackendColumnPointInTime::GetSynonym()      const { return m_moment->GetSynonym(); }
ibString ibRecorderQueryable::ibBackendColumnPointInTime::GetPhysicalName() const { return m_moment->GetPhysicalName(); }
ibQueryId ibRecorderQueryable::ibBackendColumnPointInTime::GetColumnId()     const { return m_moment->GetColumnId(); }
ibTypeDescription& ibRecorderQueryable::ibBackendColumnPointInTime::GetTypeDesc() const { return m_moment->GetTypeDesc(); }
bool     ibRecorderQueryable::ibBackendColumnPointInTime::IsAvailable()     const { return m_moment->IsAvailable(); }
ibValue  ibRecorderQueryable::ibBackendColumnPointInTime::CreateValue()     const { return m_moment->CreateValue(); }
ibValue  ibRecorderQueryable::ibBackendColumnPointInTime::AdjustValue()     const { return m_moment->AdjustValue(); }
ibValue  ibRecorderQueryable::ibBackendColumnPointInTime::AdjustValue(const ibValue& varValue) const { return m_moment->AdjustValue(varValue); }
const ibMetaData* ibRecorderQueryable::ibBackendColumnPointInTime::GetMetaData() const { return m_moment->GetMetaData(); }

// THE MOMENT LIES IN TWO OTHER COLUMNS — the date first, then the reference. Each of them already
// describes itself (tag + value for the date; tag, metatype and identifier for the reference), so
// this is their layouts one after the other and nothing else. Sorting by the moment then IS sorting
// by the date and then by the identifier, through the machinery that sorts any reference by its own
// two fields — no new rule anywhere.
std::vector<ibColumnSlot> ibRecorderQueryable::ibBackendColumnPointInTime::DescribeLayout() const
{
	std::vector<ibColumnSlot> slots;
	for (const std::shared_ptr<const ibBackendQueryColumn>& part : { m_date->GetQueryColumn(), m_reference->GetQueryColumn() }) {
		if (part == nullptr) continue;
		for (const ibColumnSlot& slot : DescribeColumnLayout(*part)) {
			// ⚠ WITHOUT THE PARTS' TYPE TAGS. A `_TYPE` field says WHICH of a column's admissible types
			// a row holds — a question the moment does not have: its date is always a date and its
			// reference always a reference, chosen when the pair was named and not per row. Carried
			// over, the two tags would also collide under one prefix, which is what Firebird said:
			// `-104 column POINTINTIME_TYPE was specified multiple times` (2026-08-23).
			if (slot.m_role == ibColumnRole::Discriminator)
				continue;
			slots.push_back(slot);
		}
	}
	return slots;
}

bool ibRecorderQueryable::ibBackendColumnPointInTime::ReadValue(const ibString& fieldName,
	const ibMetaData* metaData, ibValue& retValue, ibQueryResult& result, bool createData) const
{
	const std::shared_ptr<const ibBackendQueryColumn> date = m_date->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> ref = m_reference->GetQueryColumn();
	if (date == nullptr || ref == nullptr)
		return false;

	// ⚠ READ BY THE PARTS' OWN FIELD NAMES — `fld<date>_D`, `fld<ref>_RRRef` — because on a plain read those
	// are the only fields that exist. The moment has none of its own: nothing projects it (its layout names
	// fields that belong to the date and the reference), and a declared query publishes those two columns
	// physically, under exactly the same names they carry in the table. Reading under this column's own name
	// found nothing anywhere (`Field 'fld1672_D' not found in the resultset`, 2026-08-23).
	//
	// 🛑⭐ …UNLESS THE READER WAS GIVEN A NAME, and then that name is the base. A JOIN projects every output
	// under its ALIAS (`out_Border_D`, `out_Border_RRRef`) precisely because two sources may carry the same
	// physical field — so a moment read by its parts' names found nothing there: `Field 'fld1563_D' not found
	// in the resultset`, on any joined query selecting a sequence's moment (2026-09-18). The document's moment
	// was read without this until the two became one column (2026-11-11).
	// ⚠ …AND ITS OWN NAME IS NOT A PREFIX. A reader that holds this column asks it by the name the column
	// answers to (`fld1566`), and NOTHING is stored under that name. Taking it for a prefix sent the list
	// looking for `fld1566_D` (Max, 2026-09-18). A prefix is a name that is NOT ours.
	//
	// The two reads are the ordinary leaves: a DATE field, and a REFERENCE taking its own pair off its
	// base name. No tag is consulted — the moment has none and needs none: what its halves are was
	// decided when the pair was named.
	const bool aliased = !fieldName.IsEmpty() && !fieldName.IsSameAs(GetPhysicalName(), false);
	const ibString dateBase = aliased ? fieldName : date->GetPhysicalName();
	const ibString refBase  = aliased ? fieldName : ref->GetPhysicalName();

	ibValue vDate, vReference;
	ibColumnCodec::ReadField(dateBase + ibFieldSuffix(ibColumnRole::Date), ibFieldTypes_Date,
	                         *date, metaData, vDate, result, createData);
	ibColumnCodec::ReadField(refBase, ibFieldTypes_Reference,
	                         *ref, metaData, vReference, result, createData);

	retValue = new ibValuePointInTime(vDate.GetDate(), vReference);
	return true;
}

// ⭐ THE WRITING SIDE OF THE SAME COLUMN — and the thing that makes `WHERE Moment <= &Point` run.
//
// A comparison against a metadata column is decomposed field by field (DecomposeOrdered): the fields
// come from DescribeLayout above, and the CONSTANTS they are compared against are bound here. So the
// moment's halves must land in the same order the layout names them — the date, then the reference's
// pair — or the statement compares a date against a guid.
//
// ⚠ NOT THE CODEC'S SPREAD. It drives off a value TAG, and a moment has none: every slot would bind
// NULL, the filter would be `unknown` for every row, and a report asking for "everything up to this
// document" would come back empty without a word said. This is why the bind is a question for the
// COLUMN and not for the value's type.
//
// A BARE DATE is a legitimate right-hand side — a moment orders with one (ibValuePointInTime::
// CompareValueLS) — and means the instant ITSELF, before any record standing in it. That falls out of
// the encoding rather than being special-cased: an empty reference binds the empty key and the type 0, which sort ahead of
// every real one, so `>= <date>` takes the whole instant and `<= <date>` stops before it.
void ibRecorderQueryable::ibBackendColumnPointInTime::BindValue(ibQueryStatement& statement,
	const ibMetaData* /*metaData*/, const ibValue& value, int& position) const
{
	ibDateTime   date;
	ibValue      reference;
	ibValuePointInTime* moment = nullptr;
	if (value.ConvertToValue(moment) && moment != nullptr) {
		date      = moment->m_date;
		reference = moment->m_reference;
	}
	else {
		date = value.GetDate();
	}

	// The reference pair, resolved once — the same two things the codec binds for a reference slot:
	// WHICH type (the clsid, as a number) and WHICH row (the key blob). Read off the value itself.
	ibClassId                  refClsid = 0;
	std::optional<ibReference> refKey;
	ibValueReferenceDataObject* refData = nullptr;
	if (reference.ConvertToValue(refData) && refData != nullptr) {
		refClsid = reference.GetClassType();
		refKey   = refData->GetReferenceData();
	}

	for (const ibColumnSlot& slot : DescribeLayout()) {
		switch (slot.m_role) {
		case ibColumnRole::Date:          statement.SetParamDate(position++, date); break;
		case ibColumnRole::ReferenceType: statement.SetParamNumber(position++, refClsid); break;
		case ibColumnRole::ReferenceId:
			if (!refKey) refKey = ibReference{ ibGuidImpl{} };
			statement.SetParamBlob(position++, &*refKey, sizeof(ibReference));
			break;
		// The layout is the date's slots and the reference's, and those are the roles they have.
		// Anything else would be a field this column does not know it has, so it binds nothing
		// rather than guessing — and the position still advances, because the field is in the list.
		default:                          statement.SetParamNull(position++); break;
		}
	}
}


// The hierarchy metaobject's own parent column (a predefined attribute IS-A ibBackendQueryColumn) — defined
// out-of-line HERE where the attribute type is complete. The record queryable (above) forwards to it. (Folder
// column removed — folders are a creation-time sort/filter setting, not a structural column.)
std::shared_ptr<const ibBackendQueryColumn> ibValueMetaObjectRecordDataHierarchyMutableRef::GetHierarchyColumn() const {
	// ⭐⭐ THE HIERARCHY IS THE PARENT. There is exactly ONE arrangement with no hierarchy — the one
	// with no parent at all (`None`), where the field is gone rather than merely unused, and where
	// "in hierarchy" can only ever answer with the value itself. Every other arrangement RECORDS a
	// parent, and a recorded parent IS a hierarchy: something to walk up and something to fold down.
	//
	// ⚠ It used to answer `IsHierarchical()` — the two arrangements the engine NAVIGATES — and that
	// made one accessor carry two different questions under one null: "is there a parent" and "does
	// the list drill". A source that records a parent without navigating it answered NO to both — the chart
	// of accounts, before its mode was the tree it now is — and everything downstream that needed only
	// the FIRST answer went quietly without: `TOTALS BY <account> HIERARCHY` degraded to a flat grouping, and a filter asking in
	// hierarchy had to reach around this accessor into the metaobject to get an answer at all. The
	// enumeration says as much in its own words — *whoever wants the structure asks for it, a query,
	// a grouping* (`commonObjectEnum.h`) — and this is the accessor they ask.
	//
	// A FLAT list still answers null, which is what keeps a tree from being built over a column that
	// is not there.
	return HasParentLink() ? GetDataParent()->GetQueryColumn() : nullptr;
}
// ResolveReferenceTarget / ResolveReferenceTargets moved to ibDbTableProvider (query/provider/database/dbTableProvider.cpp)
// — the ONE provider that owns metadata. The record queryable only vends GetMetaData(); the provider
// reads it off queryable->GetMetaData() and does clsid -> GetTypeCtor -> holder -> GetQueryable. The
// call sites now go through queryable->GetProvider().ResolveReferenceTarget(queryable, col). (docs §22)
// (Auto-join no longer needs dedicated self-reference / find-reference virtuals: the
// composer derives the join keys from the columns — a referencing column resolved by
// ResolveReferenceTarget, matched to the target's IsPrimaryKey column. The data-reference
// attribute reports IsPrimaryKey (it asks this record's IsDataReference).)
// (Row-key + attribute materialisation moved to the DB provider — it receives the column,
// static_casts it to the attribute, and calls GetValueAttribute; the row self-reference is
// built from the row guid + this source's metaId. The queryable names no attribute / L1.)

// registers — no single row-key; composite identity (recorder+line / period?+dims),
// carried as real attributes; the consumer assembles the row identity. No reference.
// ⭐ Answered with the attribute's QUERY FACE throughout this file: an attribute is not a query
// column, it holds one (docs/private/ownership-authority.md). The signatures are untouched.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibRegisterDataQueryable::GetQueryColumns() const {
	// All generic attributes — the register's generic array ALREADY spans the
	// predefineds (recorder / line / period), the dimensions, the resources and
	// the plain attributes. Mirrors ibRecordQueryable. Drives the L5 composer's
	// default projection and SELECT * of a nested subquery.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
	for (const ibValueMetaObjectAttributeBase* a : m_meta->GetGenericAttributeArrayObject())
		if (a != nullptr) cols.push_back(a->GetQueryColumn());
	// …and the moment, built out of two of them, where the record has both: a calculation register keeps no period, and a register
	// written by no document has no document.
	const auto has = [&cols](const ibValueMetaObjectAttributeBase* part) { return std::find(cols.begin(), cols.end(), part->GetQueryColumn()) != cols.end(); };
	if (has(m_meta->GetRegisterPeriod()) && has(m_meta->GetRegisterRecorder()))
		cols.push_back(m_meta->GetMomentColumn());
	return cols;
}
ibString ibRegisterDataQueryable::GetQueryTableName() const { return m_meta->GetPhysicalTableName(); }
ibString ibRegisterDataQueryable::GetQueryName()      const { return m_meta->GetName(); }
ibString ibRegisterDataQueryable::GetQuerySynonym()   const { return m_meta->GetSynonym(); }
const ibMetaData* ibRegisterDataQueryable::GetMetaData() const { return m_meta->GetMetaData(); }
const ibValueMetaObjectGenericData* ibRegisterDataQueryable::GetSourceMetaObject() const { return m_meta; }   // the metaobject behind the source (front reads its icon)
const ibUniqueKey& ibRegisterDataQueryable::GetQueryTableGuid() const { return m_meta->GetGuid(); }       // …its key and number, off the same m_meta
ibQueryId ibRegisterDataQueryable::GetQueryTableId() const { return m_meta->GetAppMetaId(); }
ibClassId ibRegisterDataQueryable::GetClassType() const { return recordKey_to_clsid(m_meta->GetAppMetaId(), clsid_metaclass(m_meta->GetClassType())); }   // as ibCtorMetaValueTypeRecord makes it
bool ibRegisterDataQueryable::CanRead() const { return m_meta->AccessRight_Show(); }   // a reading of the register asks it (ibComputedRegisterQueryable)
// Uniqueness key (UPSERT match): recorder + line number + period for a recorder-based register
// (its dimensions are data); period + dimensions for an information register. The queryable is
// the authority — no per-column / per-attribute flag. (docs/private/query-language-arc.md §22.1)
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibRegisterDataQueryable::GetPrimaryKeyColumns() const {
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
	// The key's parts, each by its query face — asked in one place so a missing one cannot slip in
	// as a null and be discovered by whoever hashes the key.
	auto add = [&cols](const ibValueMetaObjectAttributeBase* a) {
		if (a != nullptr) cols.push_back(a->GetQueryColumn());
	};
	if (m_meta->HasRecorder()) {
		add(m_meta->GetRegisterRecorder());
		add(m_meta->GetRegisterLineNumber());
		// The period only where the register HAS one as a column: a calculation register is dated by its
		// registration period and carries no family Period at all — keyed on it, its every write would
		// name a field the table does not have.
		if (m_meta->HasPeriod())
			add(m_meta->GetRegisterPeriod());
		return cols;
	}
	if (m_meta->HasPeriod())
		add(m_meta->GetRegisterPeriod());
	for (auto* dim : m_meta->GetGenericDimensionArrayObject())
		add(dim);
	return cols;
}


