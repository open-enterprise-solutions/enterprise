////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : document manager
////////////////////////////////////////////////////////////////////////////

#include "documentManager.h"
#include "backend/metaData.h"

#include "commonObject.h"


const ibValueMetaObjectSharedModule* ibValueManagerDataObjectDocument::GetManagerModule() const
{
	return m_metaObject->GetManagerModule();
}

#include "reference/reference.h"
#include "backend/system/value/valueGuid.h"   // GuidOf - the identifier GetRef and the creators read

ibValueReferenceDataObject* ibValueManagerDataObjectDocument::EmptyRef()
{
	return ibValueReferenceDataObject::Create(m_metaObject);
}

enum Func {
	eCreateDocument = 0,
	eSelect,
	eFindByNumber,
	eFindByAttribute,
	eGetForm,
	eGetListForm,
	eGetSelectForm,
	eGetTemplate,
	eEmptyRef,
	eGetRef
};

#include "backend/metaData.h"

void ibValueManagerDataObjectDocument::FillManagerMethods(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("CreateDocument"), 1, ibT("CreateDocument(id? : guid)"));
	helper.AppendFunc(ibT("Select"), 3, ibT("Select(from? : date, to? : date, filter? : structure)"));
	helper.AppendFunc(ibT("FindByNumber"), 2, ibT("FindByNumber(number : string, date)"));
	helper.AppendFunc(ibT("FindByAttribute"), 2, ibT("FindByAttribute(name : string, value : any)"));
	helper.AppendFunc(ibT("GetForm"), 3, ibT("GetForm(name : string, owner, id : guid)"));
	helper.AppendFunc(ibT("GetListForm"), 3, ibT("GetListForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetSelectForm"), 3, ibT("GetSelectForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetTemplate"), 1, ibT("GetTemplate(name : string)"));
	helper.AppendFunc(ibT("EmptyRef"), ibT("EmptyRef()"));
	helper.AppendFunc(ibT("GetRef"), 1, ibT("GetRef(id : guid)"));
}

#include "selector/objectSelector.h"

bool ibValueManagerDataObjectDocument::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueManagerDataObjectDocument::FillManagerMethods))
	{
	case eCreateDocument:
		pvarRetValue = m_metaObject->CreateObjectValue(lSizeArray > 0 ? GuidOf(*paParams[0]) : ibNullGuid, true);
		return true;
	case eSelect:
		// `Select(From, To, Filter)` — a period, as a journal's, and a structure of fields (#698: the arguments were taken
		// and dropped, and every document came back).
		pvarRetValue = new ibValueSelectorRecorderDataObject(m_metaObject, lSizeArray > 0 ? *paParams[0] : ibValue(),
			lSizeArray > 1 ? *paParams[1] : ibValue(), lSizeArray > 2 ? *paParams[2] : ibValue());
		return true;
	case eFindByNumber:
	{
		pvarRetValue = FindByNumber(*paParams[0],
			lSizeArray > 1 ? *paParams[1] : ibValue()
		);
		return true;
	}
	case eFindByAttribute:
		pvarRetValue = FindByAttribute(*paParams[0], lSizeArray > 1 ? *paParams[1] : ibValue());
		return true;
	case eGetForm:
	{
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetObjectForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr);
		return true;
	}
	case eGetListForm:
	{
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetListForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr);
		return true;
	}
	case eGetSelectForm:
	{
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetSelectForm(ibFormRequest(paParams[0]->GetString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr);
		return true;
	}
	case eGetTemplate:
		pvarRetValue = m_metaObject->GetTemplate(paParams[0]->GetString());
		return true;
	case eEmptyRef:
		pvarRetValue = EmptyRef();
		return true;
	case eGetRef:
		pvarRetValue = ibValueReferenceDataObject::Create(m_metaObject, GuidOf(*paParams[0]));
		return true;
	}

	return ibValueManagerDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}