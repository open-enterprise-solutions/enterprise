////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : enumeration metaData
////////////////////////////////////////////////////////////////////////////

#include "enumeration.h"
#include "core/serialize/dataBuilder.h"
#include "backend/metaData.h"
#include "backend/system/value/valueDynamicList.h"   // ibValueDynamicList — the standard list migrates onto the universal dynamic list


//********************************************************************************************

#include "databaseLayer/databaseLayer.h"
#include "backend/appData.h"
#include "backend/metaCollection/partial/declaredPresentation.h"   // how a reference reads in the studio

//********************************************************************************************
//*                                      metaData                                            *
//********************************************************************************************

ibValueMetaObjectEnumeration::ibValueMetaObjectEnumeration() : ibValueMetaObjectRecordDataEnumRef()
{
	m_propertyQuickChoice->SetValue(true);
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectEnumeration::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
		list.SetDefaultProcedure(ibT("ChoiceDataGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("ChoiceData"), ibT("Parameters"), ibT("StandardProcessing") });
	}
}

ibValueMetaObjectEnumeration::~ibValueMetaObjectEnumeration()
{
}

ibValueMetaObjectFormBase* ibValueMetaObjectEnumeration::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	}
	else if (id == eFormSelect && m_propertyDefFormSelect->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormSelect->GetValueAsInteger());
	}

	return nullptr;
}

#include "enumerationManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectEnumeration::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectEnumeration(this));
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectEnumeration::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormList:
		return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, GetQueryable(), GetDataOrder()->GetQueryColumn()));   // migrated onto the universal dynamic list
	case eFormSelect:
		return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, GetQueryable(), GetDataOrder()->GetQueryColumn(), ibDynamicListView_Choice));   // select front-driven — choice mode
	}

	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectEnumeration::GetListForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectEnumeration::eFormList,
		ownerControl, ibCreateList(request.m_create, GetQueryable(), GetDataOrder()->GetQueryColumn())   // migrated onto the universal dynamic list
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectEnumeration::GetSelectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectEnumeration::eFormSelect,
		ownerControl, CreateSourceObject(request.m_create, eFormSelect)   // select front-driven — choice mode
	);
}
#pragma endregion


//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectEnumeration::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormSelect->GetName(), GetGuidById(m_propertyDefFormSelect->GetValueAsInteger()).str());

	return ibValueMetaObjectRecordDataEnumRef::WriteData(node);
}

bool ibValueMetaObjectEnumeration::ReadData(const ibDataNode& node)
{
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));
	m_propertyDefFormSelect->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormSelect->GetName())));

	return ibValueMetaObjectRecordDataEnumRef::ReadData(node);
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectEnumeration::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataEnumRef::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectEnumeration::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataEnumRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectEnumeration::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
		return false;

#if _USE_SAVE_METADATA_IN_TRANSACTION == 1
	if (GetEnumObjectArray().size() == 0) {
		RestructureError(_("! Doesn't have any enumeration ") + GetFullName());
		return false;
	}
#endif 

	return ibValueMetaObjectRecordDataEnumRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectEnumeration::OnDeleteMetaObject()
{
	if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataEnumRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectEnumeration::OnReloadMetaObject()
{
	return true;
}

bool ibValueMetaObjectEnumeration::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataEnumRef::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectEnumeration::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataEnumRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectEnumeration::OnBeforeCloseMetaObject()
{
	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataEnumRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectEnumeration::OnAfterCloseMetaObject()
{
	if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataEnumRef::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                             form events                             *
//***********************************************************************

void ibValueMetaObjectEnumeration::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectEnumeration::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectEnumeration::eFormSelect
		&& m_propertyDefFormSelect->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, metaForm->GetAppMetaId());
	}
}

void ibValueMetaObjectEnumeration::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectEnumeration::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectEnumeration::eFormSelect
		&& m_propertyDefFormSelect->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, ibNOT_FOUND);
	}
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectEnumeration, "Enumeration", g_metaEnumerationCLSID);
