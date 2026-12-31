////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : enumeration manager
////////////////////////////////////////////////////////////////////////////

#include "enumerationManager.h"
#include "backend/metaData.h"
#include "backend/system/value/valueArray.h"   // ibValueArray — what a walk goes through

#include "commonObject.h"
#include "reference/reference.h"


const ibValueMetaObjectSharedModule* ibValueManagerDataObjectEnumeration::GetManagerModule() const { return m_metaObject->GetManagerModule(); }

ibValueReferenceDataObject* ibValueManagerDataObjectEnumeration::EmptyRef() const
{
	return ibValueReferenceDataObject::Create(m_metaObject);
}

enum Func {
	eGetForm,
	eGetListForm,
	eGetSelectForm,
	eGetTemplate,
	eEmptyRef
};

void ibValueManagerDataObjectEnumeration::FillManagerMethods(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("GetForm"), 3, ibT("GetForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetListForm"), 3, ibT("GetListForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetSelectForm"), 3, ibT("GetSelectForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetTemplate"), 1, ibT("GetTemplate(name : string)"));
	helper.AppendFunc(ibT("EmptyRef"), ibT("EmptyRef()"));

	//fill custom attributes
	for (auto object : m_metaObject->GetEnumObjectArray()) {

		helper.AppendProp(
			object->GetName(),
			true, false,
			object->GetAppMetaId(),
			ibNOT_FOUND
		);
	}
}

//****************************************************************************
//*                              Override attribute                          *
//****************************************************************************
bool ibValueManagerDataObjectEnumeration::SetPropVal(const long lPropNum, const ibValue& cValue)
{
	return false;
}

bool ibValueManagerDataObjectEnumeration::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibValueMetaObject* valueObject =
		m_metaObject->FindEnumObjectByFilter(m_members.GetPropData(lPropNum));

	if (valueObject == nullptr)
		return false;

	pvarPropVal = ibValueReferenceDataObject::Create(m_metaObject, valueObject->GetGuid());
	return true;
}

// ⭐ AN ENUMERATION IS WALKED BY ITS OWN NAME: `foreach (rate In Enumerations.VatRates)`. Its values are the application's and not
// rows of the base, which are walked through Data - and were sent there by the refusal, where an enumeration has nothing.
std::shared_ptr<ibValueIteratorState> ibValueManagerDataObjectEnumeration::CreateIterator()
{
	std::vector<ibValue> values;
	for (const auto object : m_metaObject->GetEnumObjectArray())
		values.push_back(ibValueReferenceDataObject::Create(m_metaObject, object->GetGuid()));
	return ibValuePtr<ibValueArray>(new ibValueArray(values))->CreateIterator();
}

bool ibValueManagerDataObjectEnumeration::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueManagerDataObjectEnumeration::FillManagerMethods))
	{
	case eGetForm:
	{
		ibValueGuid* guidVal = CastValue<ibValueGuid>(paParams, lSizeArray, 2);
		pvarRetValue = m_metaObject->GetListForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			CastValue<ibBackendControlFrame>(paParams, lSizeArray, 1));
		return true;
	}
	case eGetListForm:
	{
		ibValueGuid* guidVal = CastValue<ibValueGuid>(paParams, lSizeArray, 2);
		pvarRetValue = m_metaObject->GetListForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			CastValue<ibBackendControlFrame>(paParams, lSizeArray, 1));
		return true;
	}
	case eGetSelectForm:
	{
		ibValueGuid* guidVal = CastValue<ibValueGuid>(paParams, lSizeArray, 2);
		pvarRetValue = m_metaObject->GetSelectForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			CastValue<ibBackendControlFrame>(paParams, lSizeArray, 1));
		return true;
	}
	case eGetTemplate:
		pvarRetValue = m_metaObject->GetTemplate(paParams[0]->GetString());
		return true;
	case eEmptyRef:
		pvarRetValue = EmptyRef();
		return true;

	}

	return ibValueManagerDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}