////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : catalog manager
////////////////////////////////////////////////////////////////////////////

#include "catalogManager.h"
#include "backend/metaData.h"

#include "commonObject.h"


const ibValueMetaObjectSharedModule* ibValueManagerDataObjectCatalog::GetManagerModule() const { return m_metaObject->GetManagerModule(); }

#include "reference/reference.h"
#include "backend/system/value/valueGuid.h"   // GuidOf - the identifier GetRef and the creators read

ibValueReferenceDataObject* ibValueManagerDataObjectCatalog::EmptyRef() const
{
	return ibValueReferenceDataObject::Create(m_metaObject);
}

enum Func {
	eCreateItem = 0,
	eCreateFolder,
	eSelect,
	eFindByCode,
	eFindByDescription,
	eFindByAttribute,
	eGetForm,
	eGetListForm,
	eGetSelectForm,
	eGetTemplate,
	eEmptyRef,
	eGetRef
};

void ibValueManagerDataObjectCatalog::FillManagerMethods(ibMemberTable& helper) const
{
	// Composes after FillMembers (shared-module methods) + FillPredefined (props), bound earlier in the
	// ctor chain. Order is load-bearing — a row's data is its place on this binder's level, and CallAsFunc
	// switches on it (eCreateItem = 0 …).
	helper.AppendFunc(ibT("CreateItem"), 1, ibT("CreateItem(id? : guid)"));
	helper.AppendFunc(ibT("CreateFolder"), 1, ibT("CreateFolder(id? : guid)"));
	helper.AppendFunc(ibT("Select"), 3, ibT("Select(parent? : any, owner? : any, filter? : structure)"));
	helper.AppendFunc(ibT("FindByCode"), 1, ibT("FindByCode(code : string)"));
	helper.AppendFunc(ibT("FindByDescription"), 2, ibT("FindByDescription(descr : string, exact = true : boolean)"));
	helper.AppendFunc(ibT("FindByAttribute"), 4, ibT("FindByAttribute(name : string, value : any, parent? : reference, owner? : reference)"));
	helper.AppendFunc(ibT("GetForm"), 3, ibT("GetForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetListForm"), 3, ibT("GetListForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetSelectForm"), 3, ibT("GetSelectForm(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetTemplate"), 1, ibT("GetTemplate(name : string)"));
	helper.AppendFunc(ibT("EmptyRef"), ibT("EmptyRef()"));
	helper.AppendFunc(ibT("GetRef"), 1, ibT("GetRef(id : guid)"));
}

bool ibValueManagerDataObjectCatalog::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueManagerDataObjectCatalog::FillManagerMethods))
	{
	case eCreateItem:
		pvarRetValue = m_metaObject->CreateObjectValue(ibObjectMode::OBJECT_ITEM, lSizeArray > 0 ? GuidOf(*paParams[0]) : ibNullGuid, true);
		return true;
	case eCreateFolder:
		pvarRetValue = m_metaObject->CreateObjectValue(ibObjectMode::OBJECT_FOLDER, lSizeArray > 0 ? GuidOf(*paParams[0]) : ibNullGuid, true);
		return true;
	case eSelect:
		pvarRetValue = Select(lSizeArray > 0 ? *paParams[0] : ibValue(), lSizeArray > 1 ? *paParams[1] : ibValue(),
			lSizeArray > 2 ? *paParams[2] : ibValue());
		return true;
	case eFindByCode:
		pvarRetValue = FindByCode(*paParams[0]);
		return true;
	case eFindByDescription:
		pvarRetValue = FindByDescription(*paParams[0], lSizeArray > 1 ? *paParams[1] : ibValue());
		return true;
	case eFindByAttribute:
		pvarRetValue = FindByAttribute(*paParams[0], lSizeArray > 1 ? *paParams[1] : ibValue(),
			lSizeArray > 2 ? *paParams[2] : ibValue(), lSizeArray > 3 ? *paParams[3] : ibValue());
		return true;
	case eGetForm: {
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetObjectForm(ibFormRequest(lSizeArray > 0 ? paParams[0]->GetString() : ibString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr);
		return true;
	}
	case eGetListForm: {
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetListForm(ibFormRequest(lSizeArray > 0 ? paParams[0]->GetString() : ibString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr);
		return true;
	}
	case eGetSelectForm: {
		ibValueGuid* guidVal = lSizeArray > 2 ? paParams[2]->ConvertToType<ibValueGuid>() : nullptr;
		pvarRetValue = m_metaObject->GetSelectForm(ibFormRequest(lSizeArray > 0 ? paParams[0]->GetString() : ibString(), guidVal ? ((ibGuid)*guidVal) : ibGuid()),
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