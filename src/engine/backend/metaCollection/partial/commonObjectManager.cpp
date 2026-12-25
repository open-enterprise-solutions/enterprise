#include "commonObjectManager.h"

#include "backend/metaData.h"
#include "backend/objCtor.h"
#include "backend/session/session.h"
#include "backend/system/systemManager.h"
#include "backend/metaCollection/partial/reference/reference.h"

//***********************************************************************
//*                        ibValueManagerDataObject						*
//***********************************************************************

// The manager module's methods — the base's own filling, bound first, so they come first. 🛑 A subclass
// switches on the rows its own binder appended (GetMethodData with its filler), not on the row's number: read as
// it stands, declaring one procedure shifted every verb onto its neighbour (2026-09-09, a document manager whose module declared one
// procedure: CreateDocument() returned a DocumentSelection, EmptyRef() walked off the end into Undefined).
// A row the subclass does not take is the module's, and goes to it by the name (CallAsProc / CallAsFunc
// below).
void ibValueManagerDataObject::FillMembers(ibMemberTable& helper) const
{
	const ibValueMetaObjectGenericData* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	const ibMetaData* metaData = valueMetaObject->GetMetaData();
	ibASSERT(metaData);

	// Manager module's compiled unit — studio mm in the Studio, session root
	// mm at runtime. FindSharedModule returns the typed descriptor (ibValueModuleUnit).
	auto* moduleManager = ibSession::EditModuleManagerFor(metaData);
	auto* pRefData = moduleManager ? moduleManager->FindSharedModule(GetManagerModule()) : nullptr;

	if (pRefData != nullptr)
		pRefData->ExportMethodsToHelper(&helper);
}

// ⭐⭐ THE MODULE IS ASKED BY THE NAME, AND ANSWERS WITH ITS OWN NUMBER. The entry's data is the
// function's ENTRY POINT in the bytecode (ExportMethodsToHelper writes `(long)fn`, m_lCodeLine), and
// the unit's CallAsFunc takes the index into ITS OWN export table and turns it back into a name. The
// two numbers agree for a function whose entry point happens to be the unit's index of it - the
// first function of a module, and nothing after it: a Public function written below a private helper
// was called as some other function or not at all, and the caller got Undefined without a word
// (the payroll demo's printed forms, 2026-09-10; a probe first in the module answered 42, the same
// probe last answered nothing). The name is the one fact both tables share.
//
// ⚠ AND A NAME THE MODULE DOES NOT HAVE IS SAID OUT LOUD. The runtime reads neither answer of a call
// (procUnit ignores CallAsFunc's bool), so a lookup that found nothing was the same silent Undefined
// the numbering gave — the one symptom that hid this defect for the whole life of the manager.
static long ibModuleMethodNum(const ibValue& unit, const ibString& methodName)
{
	const long found = unit.FindMethod(methodName);
	if (found == ibNOT_FOUND)
		ibBackendRuntimeException::Error(_("The manager module has no Public method '%s'"), methodName);
	return found;
}

bool ibValueManagerDataObject::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	const ibValueMetaObjectGenericData* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	const ibMetaData* metaData = valueMetaObject->GetMetaData();
	ibASSERT(metaData);

	auto* moduleManager = ibSession::EditModuleManagerFor(metaData);
	auto* pRefData = moduleManager ? moduleManager->FindSharedModule(GetManagerModule()) : nullptr;

	if (pRefData != nullptr)
		return pRefData->CallAsProc(ibModuleMethodNum(*pRefData, m_members.GetMethodName(lMethodNum)), paParams, lSizeArray);

	return false;
}

bool ibValueManagerDataObject::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	const ibValueMetaObjectGenericData* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	const ibMetaData* metaData = valueMetaObject->GetMetaData();
	ibASSERT(metaData);

	auto* moduleManager = ibSession::EditModuleManagerFor(metaData);
	auto* pRefData = moduleManager ? moduleManager->FindSharedModule(GetManagerModule()) : nullptr;

	if (pRefData != nullptr)
		return pRefData->CallAsFunc(ibModuleMethodNum(*pRefData, m_members.GetMethodName(lMethodNum)), pvarRetValue, paParams, lSizeArray);

	return false;
}

bool ibValueManagerDataObject::GetParamDefValue(const long lMethodNum, const long lParamNum, ibValue& pvarParamDefValue) const
{
	const ibValueMetaObjectGenericData* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	const ibMetaData* metaData = valueMetaObject->GetMetaData();
	ibASSERT(metaData);

	auto* moduleManager = ibSession::EditModuleManagerFor(metaData);
	auto* pRefData = moduleManager ? moduleManager->FindSharedModule(GetManagerModule()) : nullptr;

	// NOT RAISED, unlike a call: every argument a call leaves out is asked for here, a verb of the
	// manager's own as well, and the module has no default for a name it does not have.
	if (pRefData != nullptr) {
		const long found = pRefData->FindMethod(m_members.GetMethodName(lMethodNum));
		return found != ibNOT_FOUND && pRefData->GetParamDefValue(found, lParamNum, pvarParamDefValue);
	}

	return false;
}

bool ibValueManagerDataObject::IsMethodScoped(const long lMethodNum) const
{
	const ibValueMetaObjectGenericData* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	const ibMetaData* metaData = valueMetaObject->GetMetaData();
	ibASSERT(metaData);

	auto* moduleManager = ibSession::EditModuleManagerFor(metaData);
	auto* pRefData = moduleManager ? moduleManager->FindSharedModule(GetManagerModule()) : nullptr;

	if (pRefData != nullptr) {
		const long found = pRefData->FindMethod(m_members.GetMethodName(lMethodNum));
		return found != ibNOT_FOUND && pRefData->IsMethodScoped(found);
	}

	return false;
}

ibClassId ibValueManagerDataObject::GetClassType() const
{
	return GetMetaObject()->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
}

ibString ibValueManagerDataObject::GetClassName() const
{
	return GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
}

ibString ibValueManagerDataObject::GetString() const
{
	return GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
}

//***********************************************************************
//*                        ibValueManagerDataObjectPredefined			*
//***********************************************************************


// Predefined-value props. Composes ONTO FillMembers (both bound along the ctor
// chain), so no base call here — Build() runs FillMembers first, then this.
void ibValueManagerDataObjectPredefined::FillPredefined(ibMemberTable& helper) const
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	//fill custom values
	for (const ibPredefinedItemDescription& object : valueMetaObject->GetPredefinedValueArray()) {
		helper.AppendProp(object.m_name, true, false);
	}
}

bool ibValueManagerDataObjectPredefined::SetPropVal(const long lPropNum, const ibValue& cValue)
{
	return false;   // predefined values are read-only; the props register as non-writable
}

bool ibValueManagerDataObjectPredefined::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	const ibPredefinedItemDescription* const predefinedValue =
		valueMetaObject->FindPredefinedValue(m_members.GetPropName(lPropNum));
	if (predefinedValue == nullptr)
		return false;
	pvarPropVal = ibValueReferenceDataObject::Create(valueMetaObject, predefinedValue->m_guid);
	return true;
}
