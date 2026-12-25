////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the managers' own reads — FindByCode / FindByDescription
//	              of a manager with predefined items, FindByAttribute of it
//	              and of a recorder's (a document's) manager, and
//	              ibValueRecordManagerObject's manager-style operations
//	              over a record-set (Exist / Read / Save / Delete). Thin
//	              wrappers over m_recordSet that adapt the unique-key API
//	              to the manager surface.
//
//	              ⚠ NO CONNECTION IS TAKEN HERE ANY MORE. Three functions
//	              opened with `const auto db = ses_query;` and never read
//	              it — residue of the pre-L3 code. Not inert: ses_query
//	              acquires a pool connection and RAISES when there is no
//	              active session, so a dead local could fail a read that
//	              needs no database of its own. The record set reaches its
//	              own connection through the door.
////////////////////////////////////////////////////////////////////////////

#include "commonObject.h"
#include "commonObjectManager.h"

#include "backend/backend_exception.h"   // IsEvalComplete — the caret's walk reads nothing
#include "backend/session/session.h"

#include "backend/query/dataQueryBuilder.h"   // L3 door — composite-key existence probe, FindBy*
#include "backend/query/provider/database/registerQueryLowering.h"  // ibRegWhereKeyValue — a key value as a condition

#include "backend/metaCollection/attribute/metaAttributeObject.h"   // FindBy* — the attribute read
#include "backend/metaCollection/partial/reference/reference.h"     // …and the reference it answers with

#include "backend/system/systemManager.h"
#include "backend/system/value/valueMap.h"   // ibValueStructure — what Select narrows by

#include "selector/objectSelector.h"           // …and the selection it answers with

#include <algorithm>

// ⭐⭐ FIND BY CODE / BY DESCRIPTION — ONE BODY. Five managers (catalog, the charts of accounts,
// calculation types and characteristic types, the parameterized job) each carried a copy of this, and
// all five handed back FREED MEMORY: the row's reference was held by a local value, the Create that
// followed found that very instance in the session's register and returned it bare, and the local let
// go of it on the way out — the last hold. The caller's first method call on the result took the
// application down (2026-09-10, `Catalogs.Employees.FindByDescription(...).IsEmpty()`, heap corruption),
// and a report parameter worked out through it came back empty. One copy (the calculation types') also
// still read the identity out of the reference's TEXT — its presentation — and so found nothing ever.
//
// The answer leaves as a VALUE: the row's own reference, held by the value that carries it out. The
// query goes through the L3 door (the engine's FIRST / LIMIT fork is L2's), the value bound.
//
// ⭐ EXACT IS BY EQUALITY — the value is the one looked for, not a pattern. It was `LIKE ?` for every lookup, and
// Firebird reaches no index through a LIKE whose pattern is a parameter: every call read the whole catalog, some
// 50 ms a lookup at tens of thousands of items (perf night, PR #219), while the code has had an index of its own
// all along. And a `_` or `%` in a code matched as a wildcard, so the lookup was not even exact. A LIKE is what a
// lookup that is NOT exact asks — the first item whose value begins with the one given.
// `within` is where to look — the parent, the owner: each an attribute and the value it must hold.
using ibFindWithin = std::vector<std::pair<const ibValueMetaObjectAttributeBase*, ibValue>>;

static ibValue ibFindRefByAttribute(const ibValueMetaObjectRecordDataRef* meta,
                                    const ibValueMetaObjectAttributeBase* attribute, const ibValue& value, bool exact,
                                    const ibFindWithin& within = {})
{
	if (meta == nullptr)
		return ibValue();
	// The caret's walk for completion reads nothing: it CALLS this to learn what the answer is, and an empty
	// reference of the type says that without a statement on every keystroke. Asked of the evaluation, not of
	// the process — the client's editors complete with the same walk (2026-10-01).
	// (An EMPTY VALUE is looked for: False, 0 or an empty reference is an attribute's value like any other. A code
	// or a description left empty names no item, and those two say so themselves, below.)
	if (attribute == nullptr || ibBackendException::IsEvalComplete())
		return ibValueReferenceDataObject::Create(meta);
	try {
		ibDataQueryBuilder q;
		q.From(meta->GetQueryable());
		if (exact)
			q.Where(attribute->GetQueryColumn(), attribute->AdjustValue(value));
		else
			q.WhereLike(attribute->GetQueryColumn(), ibValue(value.GetString() + ibT("%")));
		for (const auto& [narrowing, holds] : within)
			q.Where(narrowing->GetQueryColumn(), narrowing->AdjustValue(holds));
		ibReadPageRequest page;
		page.m_count = 1;
		ibDataQueryResult sel = q.Execute(page);
		if (sel.Next()) {
			// The identity column by NAME, not the last item of the identity sort (an ordering of the
			// object's own puts something else there).
			const ibValue found = sel.GetValue(meta->GetDataReference()->GetQueryColumn());
			if (found.ConvertToType<ibValueReferenceDataObject>() != nullptr)
				return found;
		}
	}
	catch (...) { /* fall through to an empty reference */ }
	return ibValueReferenceDataObject::Create(meta);
}

ibValue ibValueManagerDataObjectPredefined::FindByCode(const ibValue& code) const
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* meta = GetMetaObject();
	// An empty code names no item: nothing to look by, the empty reference.
	return ibFindRefByAttribute(meta, meta != nullptr && !code.IsEmpty() ? meta->GetDataCode() : nullptr, code, true);
}

ibValue ibValueManagerDataObjectPredefined::FindByDescription(const ibValue& description, const ibValue& exact) const
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* meta = GetMetaObject();
	// Not given is exact. Asked of the TYPE, not IsEmpty(): False is "empty" there, and an explicit False is
	// exactly the one answer that must not read as "not given".
	const bool isExact = exact.GetType() == ibValueTypes::TYPE_EMPTY || exact.GetBoolean();
	return ibFindRefByAttribute(meta, meta != nullptr && !description.IsEmpty() ? meta->GetDataDescription() : nullptr,
	                            description, isExact);
}

// The attribute by its NAME, as the rows have it — the code and the description among them, a shared attribute's
// copy too (FindAnyAttributeObjectByFilter asks by type). A name the rows do not have is refused: the empty reference
// would read as "no row has it"; so is a string of no length, which no value is compared by.
static const ibValueMetaObjectAttributeBase* ibFindByAttributeNamed(const ibValueMetaObjectRecordDataRef* meta, const ibValue& name)
{
	const ibValueMetaObjectAttributeBase* attribute = meta->FindAnyAttributeObjectByFilter(name.GetString());
	if (attribute == nullptr)
		ibBackendRuntimeException::Error(_("'%s' has no attribute '%s'"), meta->GetName(), name.GetString());
	const ibTypeDescription& type = attribute->GetTypeDesc();
	const std::vector<ibClassId>& types = type.GetClsidList();
	if (type.GetLength() == 0 && std::find(types.begin(), types.end(), GetIdByVT(ibValueTypes::TYPE_STRING)) != types.end())
		ibBackendRuntimeException::Error(_("'%s' of '%s' is a string of no length, which is not looked for"), attribute->GetName(), meta->GetName());
	return attribute;
}

ibValue ibValueManagerDataObjectRecorder::FindByAttribute(const ibValue& name, const ibValue& value) const
{
	const ibValueMetaObjectRecordDataRecorderRef* meta = GetMetaObject();
	if (meta == nullptr)
		return ibValue();
	return ibFindRefByAttribute(meta, ibFindByAttributeNamed(meta, name), value, true);
}

ibValue ibValueManagerDataObjectPredefined::FindByAttribute(const ibValue& name, const ibValue& value,
                                                            const ibValue& parent, const ibValue& owner) const
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* meta = GetMetaObject();
	if (meta == nullptr)
		return ibValue();
	const ibValueMetaObjectAttributeBase* attribute = ibFindByAttributeNamed(meta, name);
	// Under a parent and of an owner, each when given — refused where the items have none, as Select refuses it.
	ibFindWithin within;
	if (parent.GetType() != ibValueTypes::TYPE_EMPTY) {
		if (!meta->HasParentLink())
			ibBackendRuntimeException::Error(_("FindByAttribute: '%s' has no hierarchy - there is no parent to look under"), meta->GetName());
		within.emplace_back(meta->GetDataParent(), parent);
	}
	if (owner.GetType() != ibValueTypes::TYPE_EMPTY) {
		const ibValueMetaObjectAttributePredefined* ownerAttribute = meta->GetDataOwner();
		if (ownerAttribute == nullptr || ownerAttribute->GetClsidCount() == 0)
			ibBackendRuntimeException::Error(_("FindByAttribute: '%s' has no list owner - there is no owner to look by"), meta->GetName());
		within.emplace_back(ownerAttribute, owner);
	}
	return ibFindRefByAttribute(meta, attribute, value, true, within);
}

// `Select(Parent, Owner, Filter)` — every argument given narrows the selection (#698: they were taken and dropped, and
// every item came back; #992: the chart of accounts took none of them, and its `Select(Parent)` gave the whole chart).
// The parent and the owner are two more fields of the filter. Undefined, or one left out (`Select(, Owner)`), narrows
// nothing; an empty reference is a value like any other — the items at the top, the items of no owner.
ibValue ibValueManagerDataObjectPredefined::Select(const ibValue& parent, const ibValue& owner, const ibValue& filter) const
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* meta = GetMetaObject();
	const ibValuePtr<ibValueStructure> fields(new ibValueStructure());
	ibValueStructure* given = nullptr;
	if (filter.ConvertToValue(given) && given != nullptr) {
		for (long key = 0; key < given->GetNProps(); ++key) {
			ibValue value;
			given->GetPropVal(key, value);
			fields->Insert(given->GetPropName(key), value);
		}
	}
	if (parent.GetType() != ibValueTypes::TYPE_EMPTY) {
		if (!meta->HasParentLink())
			ibBackendRuntimeException::Error(_("Select: '%s' has no hierarchy - there is no parent to select by"), meta->GetName());
		fields->Insert(meta->GetDataParent()->GetName(), parent);
	}
	if (owner.GetType() != ibValueTypes::TYPE_EMPTY) {
		const ibValueMetaObjectAttributePredefined* ownerAttribute = meta->GetDataOwner();
		if (ownerAttribute == nullptr || ownerAttribute->GetClsidCount() == 0)
			ibBackendRuntimeException::Error(_("Select: '%s' has no list owner - there is no owner to select by"), meta->GetName());
		fields->Insert(ownerAttribute->GetName(), owner);
	}
	return ibValue(new ibValueSelectorRecordDataObject(meta, ibValue(fields)));
}

// …and a document's, by its date: `Select(From, To, Filter)`.
ibValue ibValueManagerDataObjectRecorder::Select(const ibValue& from, const ibValue& to, const ibValue& filter) const
{
	return ibValue(new ibValueSelectorRecorderDataObject(GetMetaObject(), from, to, filter));
}

// …and a register's, by what it dates its records by.
ibValue ibValueManagerDataObjectRegister::Select(const ibValueMetaObjectAttributeBase* period, const ibValue& from,
	const ibValue& to, const ibValue& filter) const
{
	const ibValueMetaObjectRegisterData* meta = GetMetaObject();
	if (period == nullptr && (!from.IsEmpty() || !to.IsEmpty()))
		ibBackendRuntimeException::Error(_("Select: '%s' has no period - there is no date to select by"), meta->GetName());
	return ibValue(new ibValueSelectorRegisterDataObject(meta, period, from, to, filter));
}

bool ibValueRecordManagerObject::ExistData()
{
	bool success = false;

	if (m_recordLine != nullptr) {
		// Composite-key existence probe through the L3 door: each dimension is the key's
		// condition (ibRegWhereKeyValue — a period as the whole of it), decomposed inside L3
		// across all its physical fields. The door owns the borrow and the binding.
		try {
			ibDataQueryBuilder q;
			q.From(m_metaObject->GetQueryable());
			for (const auto object : m_metaObject->GetGenericDimensionArrayObject()) {
				ibValue retValue; m_recordLine->GetValueByMetaId(object->GetAppMetaId(), retValue);
				ibRegWhereKeyValue(q, m_metaObject, object, retValue);
			}
			ibReadPageRequest page;
			page.m_count = 1;
			ibDataQueryResult selection = q.Execute(page);
			success = selection.Next();
		}
		catch (...) {}
	}

	return success;
}

// ⭐⭐ A RECORD IS READ BY ITS KEY, AND WHAT IS READ IS WHAT THE MANAGER THEN HOLDS. The set is read afresh under
// the key — which clears the line the manager was holding — so the manager takes the record found, and the set
// remembers the key it was found under: a Write after it replaces THAT record, a Delete removes THAT record.
// Nothing under the key leaves the manager as the caller filled it, and not read.
//
// 🛑 It used to keep the old line pointer: after a script's Read the fields still showed what had been set (a
// price of 0), and the set, read with no key at all, was marked read — so the Delete that followed removed every
// record of the register (measured 2026-09-17: twenty deletes of one price each left a table of five rows).
bool ibValueRecordManagerObject::ReadData(const ibUniqueKeyPair& key)
{
	std::vector<std::pair<ibAppMetaId, ibValue>> filled;
	if (m_recordLine != nullptr)
		for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
			ibValue value;
			m_recordLine->GetValueByMetaId(object->GetAppMetaId(), value);
			filled.emplace_back(object->GetAppMetaId(), value);
		}
	m_recordLine = nullptr;   // the set is read afresh; the line it held goes with it

	if (m_recordSet->ReadData(key)) {
		m_recordLine = m_recordSet->GetRowAt(m_recordSet->GetItem(0));
		m_recordSet->m_keyValues = key.GetKeyValues();
		m_objGuid.SetKeyValues(key.GetKeyValues());
		return true;
	}

	m_recordSet->m_selected = ibValueRecordSetObject::ibSelection::NotSelected;
	PrepareEmptyObject(nullptr);
	for (const auto& field : filled)
		m_recordLine->SetValueByMetaId(field.first, field.second);
	return false;
}

// The record by the key it was read by, whatever the form changed since (#946).
bool ibValueRecordManagerObject::ReadSource()
{
	if (IsNewObject())
		return false;
	const ibUniqueKeyPair key = m_objGuid;
	if (!ReadData(key))
		ibBackendRuntimeException::Error(_("%s is no longer in the database"), GetSourceCaption());
	Modify(false);
	return true;
}

// The key the manager's own fields name — every dimension of the register, the period among them.
ibUniqueKeyPair ibRecordKeyOf(const ibValueMetaObjectRegisterData* meta, ibValueModel::ibValueModelReturnLine* line)
{
	ibUniqueKeyPair key = meta->CreateUniqueKeyPair();
	ibRowMetaValues values;
	if (line != nullptr)
		for (const auto object : meta->GetGenericDimensionArrayObject()) {
			ibValue value;
			line->GetValueByMetaId(object->GetAppMetaId(), value);
			values.insert_or_assign(object->GetColumnId(), value);
		}
	key.SetKeyValues(values);
	return key;
}

bool ibValueRecordManagerObject::SaveData(bool replace)
{
	// ⭐ A RECORD WRITTEN AGAIN TAKES ITS OLD ROW OUT AT THE DATA LEVEL, NOT BY DELETING THE RECORD: under the key it was
	// read by (ReadData), in the write's own transaction, and no delete event fires for what is a write. The manager's
	// Delete() empties the set once the delete is durable (aae07b089), and the set is where this record's line lives:
	// the write below found no line and stored nothing - a record read and written again was gone, without a word (#910).
	if (m_recordSet->Selected()
		&& !m_recordSet->DeleteData())
		return false;

	// ⭐⭐ A RECORD UNDER A KEY THAT IS TAKEN IS A REPLACEMENT WHEN REPLACEMENT WAS ASKED FOR. `Write(True)`
	// means "this is the record under this key now", whether one was there or not, and the set's write below
	// replaces by the key. The probe used to refuse it regardless: a price written again for the same item, a
	// rate for a month already rated, failed with "failed to store the record" and a message box nobody reads
	// in a script (measured 2026-09-17, both kinds of information register). `Write(False)` asks to add and
	// nothing else — and the door then says why it will not, in words.
	//
	// ⚠ AND ADDING IS WHAT IS ASKED UNLESS REPLACING IS SAID: the form and a bare `Write()` both write False
	// (2026-09-24). With True as the default a record given another one's dimensions overwrote it silently.
	if (!replace && ExistData()) {
		ibBackendException::Error(
			_("Register '%s': a record with these key values already exists. Write(True) replaces it."),
			m_metaObject != nullptr ? m_metaObject->GetSynonym() : ibString());
		return false;
	}

	m_recordSet->m_keyValues.clear();
	ibASSERT(m_recordLine);
	for (const auto object : m_metaObject->GetGenericDimensionArrayObject()) {
		ibValue retValue; m_recordLine->GetValueByMetaId(object->GetAppMetaId(), retValue);
		m_recordSet->m_keyValues.insert_or_assign(
			object->GetColumnId(), retValue
		);
	}
	if (m_recordSet->WriteRecordSet(replace, false)) {
		m_objGuid.SetKeyValues(m_recordSet->m_keyValues);
		return true;
	}
	return false;
}

// A manager deletes ONE record: the one it read, or — never read — the one its fields name. Never the set with no
// key, which is the whole register (see ReadData).
bool ibValueRecordManagerObject::DeleteData()
{
	if (!m_recordSet->Selected() || m_recordSet->m_keyValues.empty())
		m_recordSet->m_keyValues = ibRecordKeyOf(m_metaObject, m_recordLine).GetKeyValues();
	return m_recordSet->DeleteRecordSet();
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////
