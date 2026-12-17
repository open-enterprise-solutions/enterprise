////////////////////////////////////////////////////////////////////////////
//	Description : parameterized scheduled job — metaData
////////////////////////////////////////////////////////////////////////////

#include "parameterizedJob.h"

#include "backend/appData.h"                       // appData->StudioMode(), GetJobManager
#include "backend/metaData.h"
#include "backend/moduleManager/moduleManager.h"
#include "core/serialize/dataBuilder.h"
#include "backend/system/value/valueDynamicList.h"   // ibCreateHierarchyList / ibCreateFolderList
#include "backend/userInfo.h"                        // ibUserInfo — the identity the job inherits
#include "backend/job/jobManager.h"                  // ibJobManager / ibJobDescription

//********************************************************************************************
//*                                      metaData                                            *
//********************************************************************************************

ibValueMetaObjectParameterizedJob::ibValueMetaObjectParameterizedJob()
	: ibValueMetaObjectRecordDataHierarchyMutableRef()
{
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectParameterizedJob::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Object || kind == ibStandartProcedureKind::Form) {
		// The write hooks a reference object has — the object module is where "may this be saved"
		// lives, exactly as a catalog's.
		list.SetDefaultProcedure(ibT("BeforeWrite"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnWrite"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("BeforeDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		if (kind == ibStandartProcedureKind::Form) {
			list.SetDefaultProcedure(ibT("AfterWrite"), ibContentHelper::eProcedureHelper);   // the form's alone (#770)
			return;
		}
		list.SetDefaultProcedure(ibT("Filling"), ibContentHelper::eProcedureHelper, { ibT("FillingData"), ibT("StandardProcessing") });
		list.SetDefaultProcedure(ibT("OnCopy"), ibContentHelper::eProcedureHelper, { ibT("CopiedObject") });
		list.SetDefaultProcedure(ibT("SetNewCode"), ibContentHelper::eProcedureHelper, { ibT("Prefix"), ibT("StandardProcessing") });
	}
	if (kind == ibStandartProcedureKind::Manager) {
		// THE HANDLER — in the MANAGER module, taking the row's own reference. The name is deliberately
		// the same one a predefined job uses (where it takes nothing), so the two kinds are described,
		// documented and debugged as one thing.
		list.SetDefaultProcedure(ibT("JobProcessing"), ibContentHelper::eProcedureHelper, { ibT("Job") });
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
		list.SetDefaultProcedure(ibT("ChoiceDataGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("ChoiceData"), ibT("Parameters"), ibT("StandardProcessing") });
	}
}

ibValueMetaObjectParameterizedJob::~ibValueMetaObjectParameterizedJob()
{
}

ibValueMetaObjectFormBase* ibValueMetaObjectParameterizedJob::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormObject && m_propertyDefFormObject->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormObject->GetValueAsInteger());
	else if (id == eFormFolder && m_propertyDefFormFolder->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormFolder->GetValueAsInteger());
	else if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	else if (id == eFormSelect && m_propertyDefFormSelect->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormSelect->GetValueAsInteger());
	else if (id == eFormFolderSelect && m_propertyDefFormFolderSelect->GetValueAsInteger() != ibNOT_FOUND)
		return FindFormObjectByFilter(m_propertyDefFormFolderSelect->GetValueAsInteger());

	return nullptr;
}

#include "parameterizedJobManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectParameterizedJob::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectJob(this));
}

ibValuePtr<ibValueRecordDataObjectHierarchyRef> ibValueMetaObjectParameterizedJob::CreateObjectRefValue(ibObjectMode mode, const ibGuid& guid) const
{
	ibValueRecordDataObjectParameterizedJob* pDataRef = nullptr;
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef))
			pDataRef = new ibValueRecordDataObjectParameterizedJob(this, guid, mode);
	}
	else {
		pDataRef = new ibValueRecordDataObjectParameterizedJob(this, guid, mode);
	}

	return ibValuePtr<ibValueRecordDataObjectHierarchyRef>(pDataRef);
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectParameterizedJob::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormObject:
		return ibSourcePtr<ibSourceDataObject>(CreateObjectValue(ibObjectMode::OBJECT_ITEM));
	case eFormFolder:
		return ibSourcePtr<ibSourceDataObject>(CreateObjectValue(ibObjectMode::OBJECT_FOLDER));
	case eFormList:
		return ibSourcePtr<ibSourceDataObject>(ibCreateHierarchyList(request, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn()));
	case eFormSelect:
		return ibSourcePtr<ibSourceDataObject>(ibCreateHierarchyList(request, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn(), ibDynamicListView_Choice));
	case eFormFolderSelect:
		return ibSourcePtr<ibSourceDataObject>(ibCreateFolderList(request, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn(), ibDynamicListView_Choice));
	}

	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectParameterizedJob::GetObjectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(request, eFormObject,
		ownerControl, CreateObjectValue(ibObjectMode::OBJECT_ITEM));
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectParameterizedJob::GetFolderForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(request, eFormFolder,
		ownerControl, CreateObjectValue(ibObjectMode::OBJECT_FOLDER));
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectParameterizedJob::GetListForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(request, eFormList,
		ownerControl, ibCreateHierarchyList(request.m_create, GetQueryable(), GetDataIsFolder()->GetQueryColumn(), GetDataPresentationAttribute()->GetQueryColumn()));
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectParameterizedJob::GetSelectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(request, eFormSelect,
		ownerControl, CreateSourceObject(request.m_create, eFormSelect));
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectParameterizedJob::GetFolderSelectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(request, eFormFolderSelect,
		ownerControl, CreateSourceObject(request.m_create, eFormFolderSelect));
}
#pragma endregion

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectParameterizedJob::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataHierarchyMutableRef::OnCreateMetaObject(metaData, flags))
		return false;

	// The job's OWN attributes first — they are declared on this leaf, so this leaf is what gives
	// them their metadata. An attribute that never got it has no factory behind it, and the first
	// empty object built from this metatype asserts in CreateValue.
	if (!(*m_propertyAttributeActive)->OnCreateMetaObject(metaData, flags) ||
		!(*m_propertyAttributeSchedule)->OnCreateMetaObject(metaData, flags) ||
		!(*m_propertyAttributeLastRun)->OnCreateMetaObject(metaData, flags) ||
		!(*m_propertyAttributeNextRun)->OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyObjectModule)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectParameterizedJob::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeActive)->OnLoadMetaObject(metaData) ||
		!(*m_propertyAttributeSchedule)->OnLoadMetaObject(metaData) ||
		!(*m_propertyAttributeLastRun)->OnLoadMetaObject(metaData) ||
		!(*m_propertyAttributeNextRun)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData))
		return false;
	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectParameterizedJob::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeActive)->OnSaveMetaObject(flags) ||
		!(*m_propertyAttributeSchedule)->OnSaveMetaObject(flags) ||
		!(*m_propertyAttributeLastRun)->OnSaveMetaObject(flags) ||
		!(*m_propertyAttributeNextRun)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnSaveMetaObject(flags))
		return false;
	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectParameterizedJob::OnDeleteMetaObject()
{
	// NOTHING IS FORGOTTEN HERE — see the predefined kind for why. This is the Studio's mark,
	// not the end of the job: the table is still there, its rows are still there, and the user may
	// yet close without saving. What actually ends a job is the RESTRUCTURING, which drops the
	// table in its own transaction; the orphaned records are swept at start-up, when the surviving
	// jobs are known.

	if (!(*m_propertyAttributeActive)->OnDeleteMetaObject() ||
		!(*m_propertyAttributeSchedule)->OnDeleteMetaObject() ||
		!(*m_propertyAttributeLastRun)->OnDeleteMetaObject() ||
		!(*m_propertyAttributeNextRun)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnDeleteMetaObject())
		return false;
	if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectParameterizedJob::OnReloadMetaObject()
{
	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordDataObjectParameterizedJob* pDataRef = nullptr;
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef))
			return true;
		return pDataRef->InitializeObject();
	}

	return true;
}

#include "backend/objCtor.h"

bool ibValueMetaObjectParameterizedJob::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeActive)->OnBeforeRunMetaObject(flags) ||
		!(*m_propertyAttributeSchedule)->OnBeforeRunMetaObject(flags) ||
		!(*m_propertyAttributeLastRun)->OnBeforeRunMetaObject(flags) ||
		!(*m_propertyAttributeNextRun)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeRunMetaObject(flags))
		return false;
	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags))
		return false;

	registerSelection();

	if (!ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeRunMetaObject(flags))
		return false;

	// Parent points at this same list — the hierarchy's own reference type, resolved once the
	// reference ctor exists (registered by the record base above).
	const ibCtorMetaValueType* typeCtor =
		m_metaData->GetTypeCtor(this, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);

	if (typeCtor != nullptr && !(*m_propertyAttributeParent)->ContainType(typeCtor->GetClassType()))
		(*m_propertyAttributeParent)->SetDefaultMetaType(typeCtor->GetClassType());

	return true;
}

bool ibValueMetaObjectParameterizedJob::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeActive)->OnAfterRunMetaObject(flags) ||
		!(*m_propertyAttributeSchedule)->OnAfterRunMetaObject(flags) ||
		!(*m_propertyAttributeLastRun)->OnAfterRunMetaObject(flags) ||
		!(*m_propertyAttributeNextRun)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnAfterRunMetaObject(flags))
		return false;
	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags))
		return false;

	if (auto* cc = m_metaData->GetCompileCache()) {

		if (!ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterRunMetaObject(flags))
			return false;

		// The studio builds the compile value and stops — it must not declare a job.
		return cc->AddCompileModule(m_propertyObjectModule->GetMetaObject(),
			[this]() -> ibValue { return CreateObjectValue(ibObjectMode::OBJECT_ITEM); });
	}

	if (!ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterRunMetaObject(flags))
		return false;

	// AFTER = resolve: the manager module is registered, the table exists, the reference ctor is
	// in the factory — everything the body reaches for is in place.
	return RegisterJobs();
}

bool ibValueMetaObjectParameterizedJob::OnBeforeCloseMetaObject()
{
	// NOTHING IS WITHDRAWN ON THE WAY OUT: the rows' entries are the base's, and go with its manager (as a scheduled
	// job's do, ibValueMetaObjectScheduledJob::OnBeforeCloseMetaObject); a row switched off or deleted withdraws itself.
	if (!(*m_propertyAttributeActive)->OnBeforeCloseMetaObject() ||
		!(*m_propertyAttributeSchedule)->OnBeforeCloseMetaObject() ||
		!(*m_propertyAttributeLastRun)->OnBeforeCloseMetaObject() ||
		!(*m_propertyAttributeNextRun)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeCloseMetaObject())
		return false;
	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject())
		return false;

	if (auto* cc = m_metaData->GetCompileCache()) {
		if (ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeCloseMetaObject())
			{ cc->RemoveCompileModule(m_propertyObjectModule->GetMetaObject()); return true; }
		return false;
	}

	return ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectParameterizedJob::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeActive)->OnAfterCloseMetaObject() ||
		!(*m_propertyAttributeSchedule)->OnAfterCloseMetaObject() ||
		!(*m_propertyAttributeLastRun)->OnAfterCloseMetaObject() ||
		!(*m_propertyAttributeNextRun)->OnAfterCloseMetaObject())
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

void ibValueMetaObjectParameterizedJob::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == eFormObject && m_propertyDefFormObject->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, metaForm->GetAppMetaId());
	else if (metaForm->GetTypeForm() == eFormFolder && m_propertyDefFormFolder->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormFolder, metaForm->GetAppMetaId());
	else if (metaForm->GetTypeForm() == eFormList && m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
	else if (metaForm->GetTypeForm() == eFormSelect && m_propertyDefFormSelect->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, metaForm->GetAppMetaId());
	else if (metaForm->GetTypeForm() == eFormFolderSelect && m_propertyDefFormFolderSelect->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefFormFolderSelect, metaForm->GetAppMetaId());
}

void ibValueMetaObjectParameterizedJob::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == eFormObject && m_propertyDefFormObject->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, ibNOT_FOUND);
	else if (metaForm->GetTypeForm() == eFormFolder && m_propertyDefFormFolder->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormFolder, ibNOT_FOUND);
	else if (metaForm->GetTypeForm() == eFormList && m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
	else if (metaForm->GetTypeForm() == eFormSelect && m_propertyDefFormSelect->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, ibNOT_FOUND);
	else if (metaForm->GetTypeForm() == eFormFolderSelect && m_propertyDefFormFolderSelect->GetValueAsInteger() == metaForm->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefFormFolderSelect, ibNOT_FOUND);
}

//***********************************************************************
//*                       Save & load metaData                          *
//***********************************************************************

bool ibValueMetaObjectParameterizedJob::WriteData(ibDataNode& node) const
{
	// The job's own attributes are SERIALISED, like the catalog's Owner — an attribute that is not
	// written comes back with a fresh metaId on the next load, and a column is addressed by that
	// id: the stored Schedule / LastRun of every row would then belong to no requisite at all.
	node.SetProperty(m_propertyAttributeActive->GetName(), m_propertyAttributeActive->GetNodeValue());
	node.SetProperty(m_propertyAttributeSchedule->GetName(), m_propertyAttributeSchedule->GetNodeValue());
	node.SetProperty(m_propertyAttributeLastRun->GetName(), m_propertyAttributeLastRun->GetNodeValue());
	node.SetProperty(m_propertyAttributeNextRun->GetName(), m_propertyAttributeNextRun->GetNodeValue());

	node.SetProperty(m_propertyObjectModule->GetName(), m_propertyObjectModule->GetNodeValue());
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	node.SetValue(m_propertyDefFormObject->GetName(), GetGuidById(m_propertyDefFormObject->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormFolder->GetName(), GetGuidById(m_propertyDefFormFolder->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormSelect->GetName(), GetGuidById(m_propertyDefFormSelect->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormFolderSelect->GetName(), GetGuidById(m_propertyDefFormFolderSelect->GetValueAsInteger()).str());

	// Both sides in the same commit — a property declared and never serialised is "the one failure
	// mode that looks like the feature working" (SplitTotals, docs/private/scheduled-jobs.md § 12).
	node.SetProperty(m_propertyUse->GetName(), m_propertyUse->GetNodeValue());
	node.SetProperty(m_propertySchedule->GetName(), m_propertySchedule->GetNodeValue());
	node.SetProperty(m_propertyRetryCount->GetName(), m_propertyRetryCount->GetNodeValue());
	node.SetProperty(m_propertyRetryInterval->GetName(), m_propertyRetryInterval->GetNodeValue());

	return ibValueMetaObjectRecordDataHierarchyMutableRef::WriteData(node);
}

bool ibValueMetaObjectParameterizedJob::ReadData(const ibDataNode& node)
{
	m_propertyAttributeActive->SetNodeValue(node.GetProperty(m_propertyAttributeActive->GetName()));
	m_propertyAttributeSchedule->SetNodeValue(node.GetProperty(m_propertyAttributeSchedule->GetName()));
	m_propertyAttributeLastRun->SetNodeValue(node.GetProperty(m_propertyAttributeLastRun->GetName()));
	m_propertyAttributeNextRun->SetNodeValue(node.GetProperty(m_propertyAttributeNextRun->GetName()));

	m_propertyObjectModule->SetNodeValue(node.GetProperty(m_propertyObjectModule->GetName()));
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	m_propertyDefFormObject->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormObject->GetName())));
	m_propertyDefFormFolder->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormFolder->GetName())));
	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));
	m_propertyDefFormSelect->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormSelect->GetName())));
	m_propertyDefFormFolderSelect->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormFolderSelect->GetName())));

	m_propertyUse->SetNodeValue(node.GetProperty(m_propertyUse->GetName()));
	m_propertySchedule->SetNodeValue(node.GetProperty(m_propertySchedule->GetName()));
	m_propertyRetryCount->SetNodeValue(node.GetProperty(m_propertyRetryCount->GetName()));
	m_propertyRetryInterval->SetNodeValue(node.GetProperty(m_propertyRetryInterval->GetName()));

	return ibValueMetaObjectRecordDataHierarchyMutableRef::ReadData(node);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectParameterizedJob, "ScheduledJob", g_metaParameterizedJobCLSID);
