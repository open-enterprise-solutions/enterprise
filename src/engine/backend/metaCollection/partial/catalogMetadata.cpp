////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : catalog metaData
////////////////////////////////////////////////////////////////////////////

#include "catalog.h"
#include "core/serialize/dataBuilder.h"
#include "backend/system/value/valueDynamicList.h"   // ibValueDynamicList — the catalog list is migrating onto the universal dynamic list
#include "backend/metaData.h"
#include "backend/moduleManager/moduleManager.h"

//********************************************************************************************
//*										 metaData											 * 
//********************************************************************************************


//********************************************************************************************
//*                                      metaData                                            *
//********************************************************************************************

ibValueMetaObjectCatalog::ibValueMetaObjectCatalog() : ibValueMetaObjectRecordDataHierarchyMutableRef()
{
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectCatalog::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Object || kind == ibStandartProcedureKind::Form) {
		list.SetDefaultProcedure(ibT("BeforeWrite"),  ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnWrite"),      ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("BeforeDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnDelete"),     ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		if (kind == ibStandartProcedureKind::Form) {
			list.SetDefaultProcedure(ibT("AfterWrite"), ibContentHelper::eProcedureHelper);   // the form's alone (#770)
			return;
		}
		list.SetDefaultProcedure(ibT("Filling"),      ibContentHelper::eProcedureHelper, { ibT("FillingData"), ibT("StandardProcessing") });
		list.SetDefaultProcedure(ibT("OnCopy"),       ibContentHelper::eProcedureHelper, { ibT("CopiedObject") });
		list.SetDefaultProcedure(ibT("SetNewCode"), ibContentHelper::eProcedureHelper, { ibT("Prefix"), ibT("StandardProcessing") });
	}
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
		list.SetDefaultProcedure(ibT("ChoiceDataGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("ChoiceData"), ibT("Parameters"), ibT("StandardProcessing") });
	}
}

ibValueMetaObjectCatalog::~ibValueMetaObjectCatalog()
{
	//wxDELETE((*m_propertyAttributeOwner));
}

ibValueMetaObjectFormBase* ibValueMetaObjectCatalog::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormObject && m_propertyDefFormObject->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormObject->GetValueAsInteger());
	}
	else if (id == eFormFolder && m_propertyDefFormFolder->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormFolder->GetValueAsInteger());
	}
	else if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	}
	else if (id == eFormSelect && m_propertyDefFormSelect->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormSelect->GetValueAsInteger());
	}
	else if (id == eFormFolderSelect && m_propertyDefFormFolderSelect->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormFolderSelect->GetValueAsInteger());
	}

	return nullptr;
}

#include "catalogManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectCatalog::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectCatalog(this));
}

#include "backend/appData.h"
#include "backend/metaCollection/partial/declaredPresentation.h"   // how a reference reads in the studio

ibValuePtr<ibValueRecordDataObjectHierarchyRef> ibValueMetaObjectCatalog::CreateObjectRefValue(ibObjectMode mode, const ibGuid& guid) const
{
	ibValueRecordDataObjectCatalog* pDataRef = nullptr;
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef)) {
			pDataRef = new ibValueRecordDataObjectCatalog(this, guid, mode);
		}
	}
	else {
		pDataRef = new ibValueRecordDataObjectCatalog(this, guid, mode);
	}

	return ibValuePtr<ibValueRecordDataObjectHierarchyRef>(pDataRef);
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectCatalog::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormObject:
		return ibSourcePtr<ibSourceDataObject>(CreateObjectValue(ibObjectMode::OBJECT_ITEM));
	case eFormFolder:
		return ibSourcePtr<ibSourceDataObject>(CreateObjectValue(ibObjectMode::OBJECT_FOLDER));
	case eFormList:
		// Every catalog form is the universal dynamic list over the catalog's queryable + source descriptor
		// (columns / commands / open / select). The TREE comes from the queryable's hierarchy (parent) column;
		// folders are ordinary creation-time settings — folder-first sort here, an IsFolder = true filter for
		// the folder-select variant — not a structural column.
		return ibSourcePtr<ibSourceDataObject>(ibCreateHierarchyList(request, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn()));
	case eFormSelect:
		return ibSourcePtr<ibSourceDataObject>(ibCreateHierarchyList(request, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn(), ibDynamicListView_Choice));   // select is front-driven — the list is the dynamic list in choice mode
	case eFormFolderSelect:
		return ibSourcePtr<ibSourceDataObject>(ibCreateFolderList(request, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn(), ibDynamicListView_Choice));   // folder-select = choice list + fixed IsFolder = true predicate (added at generation)
	}

	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectCatalog::GetObjectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectCatalog::eFormObject,
		ownerControl, CreateObjectValue(ibObjectMode::OBJECT_ITEM)
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectCatalog::GetFolderForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectCatalog::eFormFolder,
		ownerControl, CreateObjectValue(ibObjectMode::OBJECT_FOLDER)
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectCatalog::GetListForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectCatalog::eFormList,
		ownerControl, ibCreateHierarchyList(request.m_create, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn())   // PILOT — catalog main list on the universal dynamic list
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectCatalog::GetSelectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectCatalog::eFormSelect,
		ownerControl, CreateSourceObject(request.m_create, eFormSelect)   // select front-driven — dynamic list, choice mode
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectCatalog::GetFolderSelectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectCatalog::eFormFolderSelect,
		ownerControl, CreateSourceObject(request.m_create, eFormFolderSelect)   // folder-select = choice list + fixed IsFolder = true predicate
	);
}
#pragma endregion

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectCatalog::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeOwner->GetName(), m_propertyAttributeOwner->GetNodeValue());

	node.SetProperty(m_propertyObjectModule->GetName(), m_propertyObjectModule->GetNodeValue());
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	node.SetValue(m_propertyDefFormObject->GetName(), GetGuidById(m_propertyDefFormObject->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormFolder->GetName(), GetGuidById(m_propertyDefFormFolder->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormSelect->GetName(), GetGuidById(m_propertyDefFormSelect->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormFolderSelect->GetName(), GetGuidById(m_propertyDefFormFolderSelect->GetValueAsInteger()).str());

	node.SetProperty(m_propertyOwner->GetName(), m_propertyOwner->GetNodeValue());

	return ibValueMetaObjectRecordDataHierarchyMutableRef::WriteData(node);
}

bool ibValueMetaObjectCatalog::ReadData(const ibDataNode& node)
{
	m_propertyAttributeOwner->SetNodeValue(node.GetProperty(m_propertyAttributeOwner->GetName()));

	m_propertyObjectModule->SetNodeValue(node.GetProperty(m_propertyObjectModule->GetName()));
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	m_propertyDefFormObject->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormObject->GetName())));
	m_propertyDefFormFolder->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormFolder->GetName())));
	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));
	m_propertyDefFormSelect->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormSelect->GetName())));
	m_propertyDefFormFolderSelect->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormFolderSelect->GetName())));

	m_propertyOwner->SetNodeValue(node.GetProperty(m_propertyOwner->GetName()));

	return ibValueMetaObjectRecordDataHierarchyMutableRef::ReadData(node);
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectCatalog::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataHierarchyMutableRef::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributeOwner)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyObjectModule)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectCatalog::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeOwner)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectCatalog::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeOwner)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectCatalog::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeOwner)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectCatalog::OnReloadMetaObject()
{

	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordDataObjectCatalog* pDataRef = nullptr;
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef)) {
			return true;
		}
		return pDataRef->InitializeObject();
	}

	return true;
}

#include "backend/objCtor.h"

bool ibValueMetaObjectCatalog::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeOwner)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags))
		return false;

	registerSelection();

	if (!ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeRunMetaObject(flags))
		return false;

	const ibCtorMetaValueType* typeCtor =
		m_metaData->GetTypeCtor(this, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);

	if (typeCtor != nullptr && !(*m_propertyAttributeParent)->ContainType(typeCtor->GetClassType())) {
		(*m_propertyAttributeParent)->SetDefaultMetaType(typeCtor->GetClassType());
	}

	return true;
}

bool ibValueMetaObjectCatalog::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeOwner)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags))
		return false;


	const ibMetaDescription& metaDesc = m_propertyOwner->GetValueAsMetaDesc(); ibTypeDescription typeDesc;
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* catalog = m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx));
		if (catalog != nullptr) {
			const ibCtorMetaValueType* so = m_metaData->GetTypeCtor(catalog, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
			ibASSERT(so);
			typeDesc.AppendMetaType(so->GetClassType());
		}
	}

	(*m_propertyAttributeOwner)->SetDefaultMetaType(typeDesc);

	if ((*m_propertyAttributeOwner)->GetClsidCount() > 0)
		(*m_propertyAttributeOwner)->ClearFlag(metaDisableFlag);
	else
		(*m_propertyAttributeOwner)->SetFlag(metaDisableFlag);

	if (auto* cc = m_metaData->GetCompileCache()) {

		if (ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterRunMetaObject(flags))
			return cc->AddCompileModule(m_propertyObjectModule->GetMetaObject(), [this]() -> ibValue { return CreateObjectValue(ibObjectMode::OBJECT_ITEM); });

		return false;
	}

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectCatalog::OnBeforeCloseMetaObject()
{
	if (!(*m_propertyAttributeOwner)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject())
		return false;


	const ibMetaDescription& metaDesc = m_propertyOwner->GetValueAsMetaDesc();
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* catalog = m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx));
		if (catalog != nullptr) {
			const ibCtorMetaValueType* so = m_metaData->GetTypeCtor(catalog, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
			ibASSERT(so);
			(*m_propertyAttributeOwner)->GetTypeDesc().ClearMetaType(so->GetClassType());
		}
	}

	if (auto* cc = m_metaData->GetCompileCache()) {

		if (ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeCloseMetaObject())
			{ cc->RemoveCompileModule(m_propertyObjectModule->GetMetaObject()); return true; }

		return false;
	}

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectCatalog::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeOwner)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject())
		return false;

	unregisterSelection();

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                             form events                             *
//***********************************************************************

void ibValueMetaObjectCatalog::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormObject
		&& m_propertyDefFormObject->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormFolder
		&& m_propertyDefFormFolder->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormFolder, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormSelect
		&& m_propertyDefFormSelect->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormFolderSelect
		&& m_propertyDefFormFolderSelect->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormFolderSelect, metaForm->GetAppMetaId());
	}
}

void ibValueMetaObjectCatalog::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormObject
		&& m_propertyDefFormObject->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormFolder
		&& m_propertyDefFormFolder->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormFolder, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormSelect
		&& m_propertyDefFormSelect->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectCatalog::eFormFolderSelect
		&& m_propertyDefFormFolderSelect->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormFolderSelect, ibNOT_FOUND);
	}
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectCatalog, "Catalog", g_metaCatalogCLSID);
