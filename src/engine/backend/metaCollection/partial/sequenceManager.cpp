////////////////////////////////////////////////////////////////////////////
//	Description : sequence manager — the border, read and said
////////////////////////////////////////////////////////////////////////////

#include "sequenceManager.h"

#include "backend/metaData.h"
#include "backend/backend_exception.h"        // ibBackendRuntimeException — a refusal says WHO refused
#include "backend/system/value/valueMap.h"    // ibValueStructure — the key is said by name
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "commonObject.h"
// The registrations are written as a recorder's set, so the set and the key are here as they are for
// any register; the two verbs of a sequence are the border's. `GetBorder` / `SetBorder` are declared
// here and answered in the step that builds the borders table — until then they refuse rather than
// answer a border nothing keeps (docs/private/sequence-arc.md, steps 2 and 5).
enum {
	eCreateRecordSet,
	eCreateRecordKey,
	eSelect,
	eGetBorder,
	eSetBorder,
	eRestore,
	eGetListForm,
};

void ibValueManagerDataObjectSequence::FillManagerMethods(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("CreateRecordSet"), ibT("CreateRecordSet()"));
	helper.AppendFunc(ibT("CreateRecordKey"), 1, ibT("CreateRecordKey(key? : structure)"));
	helper.AppendFunc(ibT("Select"), 3, ibT("Select(from? : date, to? : date, filter? : structure)"));
	// The key is a STRUCTURE, name to value — `GetBorder(New Structure("Organisation", org))`. Left
	// out, a sequence that keeps no dimensions has its one border.
	helper.AppendFunc(ibT("GetBorder"), 1, ibT("GetBorder(Key : structure)"));
	helper.AppendFunc(ibT("SetBorder"), 2, ibT("SetBorder(Border, Key : structure)"));
	// Posts again, in sequence order, every registered document after the border up to the boundary (all
	// of them, left out), of the keys the structure names (every key, left out) — ibSequenceRestore.
	helper.AppendProc(ibT("Restore"), 2, ibT("Restore(Boundary : date|pointInTime|boundary, Key : structure)"));
	helper.AppendFunc(ibT("GetListForm"), 3, ibT("GetListForm(string, owner, guid)"));
}

// ⭐ WHICH BORDER — SAID BY A STRUCTURE, name to value, the way every register reading takes its
// filter (`New Structure("Organisation", org)`). Not by position: a sequence's dimensions are a set,
// not an argument list, and a caller that names them cannot silently pass them in the wrong order.
//
// A NAME THAT IS NOT A DIMENSION IS REFUSED rather than ignored — the same discipline
// ibRegFilterPredicate keeps, and for the same reason: a dropped key is a wrong answer that looks
// right. A dimension the structure leaves out is empty, which is a value like any other: the border
// of "no organisation named" is its own row.
//
// The dimensions the structure names, each with its value — in the structure's order.
static ibSequenceKeyFilter NamedDimensions(const ibValueMetaObjectSequence* seq, const ibValue& filter)
{
	ibSequenceKeyFilter named;
	ibValueStructure* structure = nullptr;
	if (!filter.ConvertToValue(structure) || structure == nullptr)
		return named;

	for (long at = 0; at < structure->GetNProps(); ++at) {
		const ibString name = structure->GetPropName(at);
		const ibValueMetaObjectDimension* found = nullptr;
		for (const ibValueMetaObjectDimension* dimension : seq->GetDimensionArrayObject())
			if (dimension != nullptr && stringUtils::IsSameAs(name, dimension->GetName())) {
				found = dimension;
				break;
			}
		if (found == nullptr)
			ibBackendRuntimeException::Error(_("the key names '%s', which is not a dimension of '%s'"), name, seq->GetName());
		ibValue value;
		structure->GetPropVal(at, value);
		named.emplace_back(found, value);
	}
	return named;
}

// The whole key, a value per dimension in the sequence's order — what one border is addressed by.
static std::vector<ibValue> KeyFromStructure(const ibValueMetaObjectSequence* seq, const ibValue& filter)
{
	const ibSequenceKeyFilter named = NamedDimensions(seq, filter);
	std::vector<ibValue> key;
	for (const ibValueMetaObjectDimension* dimension : seq->GetDimensionArrayObject()) {
		ibValue value;
		for (const auto& [one, given] : named)
			if (one == dimension) {
				value = given;
				break;
			}
		key.push_back(value);
	}
	return key;
}

bool ibValueManagerDataObjectSequence::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueManagerDataObjectSequence::FillManagerMethods))
	{
	case eRestore:
		// Here, unlike the border's key, a dimension left out is NOT looked at: the run narrows by what is
		// named, and `Restore()` restores every key.
		ibSequenceRestore(m_metaObject, lSizeArray > 0 ? *paParams[0] : ibValue(),
			NamedDimensions(m_metaObject, lSizeArray > 1 ? *paParams[1] : ibValue()));
		return true;
	}

	return ibValueManagerDataObject::CallAsProc(lMethodNum, paParams, lSizeArray);
}

bool ibValueManagerDataObjectSequence::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueManagerDataObjectSequence::FillManagerMethods))
	{
	case eCreateRecordSet:
		pvarRetValue = m_metaObject->CreateRecordSetObjectValue();
		return true;
	case eCreateRecordKey:
		pvarRetValue = m_metaObject->CreateRecordKeyObjectValue(lSizeArray > 0 ? *paParams[0] : ibValue());
		return true;
	case eSelect:
		pvarRetValue = Select(m_metaObject->GetRegisterPeriod(), lSizeArray > 0 ? *paParams[0] : ibValue(),
			lSizeArray > 1 ? *paParams[1] : ibValue(), lSizeArray > 2 ? *paParams[2] : ibValue());
		return true;
	case eGetBorder:
		pvarRetValue = ibSequenceBorderGet(m_metaObject,
			KeyFromStructure(m_metaObject, lSizeArray > 0 ? *paParams[0] : ibValue()));
		return true;
	case eSetBorder:
		// The moment first, the key after it: `SetBorder(Border, New Structure("Organisation", org))`.
		// An empty moment takes the border away — the key has nothing anybody has vouched for.
		ibSequenceBorderSet(m_metaObject,
			KeyFromStructure(m_metaObject, lSizeArray > 1 ? *paParams[1] : ibValue()),
			lSizeArray > 0 ? *paParams[0] : ibValue());
		return true;
	case eGetListForm:
	{
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetListForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr);
		return true;
	}
	}

	return ibValueManagerDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}
