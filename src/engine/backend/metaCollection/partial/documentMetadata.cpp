////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : document metaData
////////////////////////////////////////////////////////////////////////////

#include "document.h"
#include "documentJournal.h"   // ibValueMetaObjectDocumentJournal — a journal listing this document reads it anew on its reload
#include "core/serialize/dataBuilder.h"
#include "backend/system/value/valueDynamicList.h"   // ibValueDynamicList — the document list migrates onto the universal dynamic list
#include "backend/metaData.h"
#include "backend/moduleManager/moduleManager.h"


// (ibValueListDataObjectRefDocument REMOVED — the document list IS the dynamic list now; its default sort by number
//  is a creation-time setting (ibCreateList + GetDocumentNumber), serialized and user-removable. Lists-as-a-class abolished.)

//********************************************************************************************
//*                                      metaData                                            *
//********************************************************************************************

ibValueMetaObjectDocument::ibValueMetaObjectDocument() : ibValueMetaObjectRecordDataRecorderRef()
{
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectDocument::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Object || kind == ibStandartProcedureKind::Form) {
		list.SetDefaultProcedure(ibT("BeforeWrite"),  ibContentHelper::eProcedureHelper, { ibT("Cancel"), ibT("WriteMode"), ibT("PostingMode") });
		list.SetDefaultProcedure(ibT("OnWrite"),      ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("BeforeDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnDelete"),     ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		if (kind == ibStandartProcedureKind::Form) {
			list.SetDefaultProcedure(ibT("AfterWrite"), ibContentHelper::eProcedureHelper);   // the form's alone (#770)
			return;
		}
		list.SetDefaultProcedure(ibT("Filling"),      ibContentHelper::eProcedureHelper, { ibT("FillingData"), ibT("StandardProcessing") });
		list.SetDefaultProcedure(ibT("OnCopy"),       ibContentHelper::eProcedureHelper, { ibT("CopiedObject") });
		list.SetDefaultProcedure(ibT("Posting"),      ibContentHelper::eProcedureHelper, { ibT("Cancel"), ibT("PostingMode") });
		list.SetDefaultProcedure(ibT("UndoPosting"),  ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("SetNewNumber"), ibContentHelper::eProcedureHelper, { ibT("Prefix"), ibT("StandardProcessing") });
	}
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
		list.SetDefaultProcedure(ibT("ChoiceDataGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("ChoiceData"), ibT("Parameters"), ibT("StandardProcessing") });
	}
}

ibValueMetaObjectDocument::~ibValueMetaObjectDocument()
{
	//wxDELETE((*m_propertyAttributeNumber));
	//wxDELETE((*m_propertyAttributeDate));
	//wxDELETE((*m_propertyAttributePosted));
}

ibValueMetaObjectFormBase* ibValueMetaObjectDocument::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormObject && m_propertyDefFormObject->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormObject->GetValueAsInteger());
	}
	else if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	}
	else if (id == eFormSelect && m_propertyDefFormSelect->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormSelect->GetValueAsInteger());
	}

	return nullptr;
}

#include "documentManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectDocument::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectDocument(this));
}

#include "backend/appData.h"
#include "backend/metaCollection/partial/declaredPresentation.h"   // how a reference reads in the studio

ibValuePtr<ibValueRecordDataObjectRef> ibValueMetaObjectDocument::CreateObjectRefValue(const ibGuid& objGuid) const
{
	ibValueRecordDataObjectDocument* pDataRef = nullptr;
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef))
			pDataRef = new ibValueRecordDataObjectDocument(this, objGuid);
	}
	else {
		pDataRef = new ibValueRecordDataObjectDocument(this, objGuid);
	}

	return ibValuePtr<ibValueRecordDataObjectRef>(pDataRef);
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectDocument::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormObject: return ibSourcePtr<ibSourceDataObject>(CreateObjectValue()); break;
	case eFormList:
		return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, GetQueryable(), GetDocumentNumber()->GetQueryColumn()));   // migrated onto the universal dynamic list
		break;
	case eFormSelect:
		return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, GetQueryable(), GetDocumentNumber()->GetQueryColumn(), ibDynamicListView_Choice));   // select front-driven — choice mode
		break;
	}

	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectDocument::GetObjectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectDocument::eFormObject,
		ownerControl, CreateObjectValue()
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectDocument::GetListForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectDocument::eFormList,
		ownerControl, ibCreateList(request.m_create, GetQueryable(), GetDocumentNumber()->GetQueryColumn())   // migrated onto the universal dynamic list
	);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectDocument::GetSelectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectDocument::eFormSelect,
		ownerControl, CreateSourceObject(request.m_create, eFormSelect)   // select front-driven — choice mode
	);
}
#pragma endregion

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectDocument::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyNumberPeriodicity->GetName(), m_propertyNumberPeriodicity->GetNodeValue());
	node.SetProperty(m_propertyNumerator->GetName(), m_propertyNumerator->GetNodeValue());
	node.SetProperty(m_propertyAttributePosted->GetName(), m_propertyAttributePosted->GetNodeValue());

	node.SetProperty(m_propertyObjectModule->GetName(), m_propertyObjectModule->GetNodeValue());
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	node.SetValue(m_propertyDefFormObject->GetName(), GetGuidById(m_propertyDefFormObject->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());
	node.SetValue(m_propertyDefFormSelect->GetName(), GetGuidById(m_propertyDefFormSelect->GetValueAsInteger()).str());

	return ibValueMetaObjectRecordDataRecorderRef::WriteData(node);
}

bool ibValueMetaObjectDocument::ReadData(const ibDataNode& node)
{
	// The number, the same way every other enumeration is stored. Absent: the default stands.
	m_propertyNumberPeriodicity->SetNodeValue(node.GetProperty(m_propertyNumberPeriodicity->GetName()));
	// …and the numerator. Absent from a configuration saved before numerators existed: none, a series of its own.
	m_propertyNumerator->SetNodeValue(node.GetProperty(m_propertyNumerator->GetName()));

	m_propertyAttributePosted->SetNodeValue(node.GetProperty(m_propertyAttributePosted->GetName()));

	m_propertyObjectModule->SetNodeValue(node.GetProperty(m_propertyObjectModule->GetName()));
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	m_propertyDefFormObject->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormObject->GetName())));
	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));
	m_propertyDefFormSelect->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormSelect->GetName())));


	return ibValueMetaObjectRecordDataRecorderRef::ReadData(node);
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectDocument::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataRecorderRef::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributePosted)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyObjectModule)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectDocument::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributePosted)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataRecorderRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectDocument::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributePosted)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataRecorderRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectDocument::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributePosted)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataRecorderRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectDocument::OnReloadMetaObject()
{
	// A journal listing this document reads it and is typed by it: retyped or deleted, the journal reads anew.
	for (ibValueMetaObjectDocumentJournal* journal : m_metaData->GetAnyArrayObject<ibValueMetaObjectDocumentJournal>())
		if (journal->GetRegisteredDocuments().ContainMetaType(GetAppMetaId()))
			journal->OnReloadMetaObject();

	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordDataObjectDocument* pDataRef = nullptr;
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef)) {
			return true;
		}

		if (pDataRef->InitializeObject()) {
			if (IsDeleted()) pDataRef->ClearRecordSet();
			else pDataRef->UpdateRecordSet();
			return true;
		}

		return false;
	}

	return true;
}

#include "backend/objCtor.h"

bool ibValueMetaObjectDocument::OnBeforeRunMetaObject(int flags)
{

	if (!(*m_propertyAttributePosted)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags))
		return false;

	registerSelection();
	return ibValueMetaObjectRecordDataRecorderRef::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectDocument::OnAfterRunMetaObject(int flags)
{
	// Every object is loaded by now, the numerator too, whichever came first in the file.
	RestateNumerator();

	if (!(*m_propertyAttributePosted)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags))
		return false;


	if (auto* cc = m_metaData->GetCompileCache()) {

		if (ibValueMetaObjectRecordDataRecorderRef::OnAfterRunMetaObject(flags)) {
			return cc->AddCompileModule(m_propertyObjectModule->GetMetaObject(), [this]() -> ibValue { return CreateObjectValue(); });
		}

		return false;
	}

	return ibValueMetaObjectRecordDataRecorderRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectDocument::OnBeforeCloseMetaObject()
{
	// The Number answers its own type again: what it was handed belongs to a configuration that is closing.
	GetDocumentNumber()->SetOwnerTypeSource(nullptr);

	if (!(*m_propertyAttributePosted)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject())
		return false;


	if (auto* cc = m_metaData->GetCompileCache()) {

		if (ibValueMetaObjectRecordDataRecorderRef::OnBeforeCloseMetaObject()) {
			{ cc->RemoveCompileModule(m_propertyObjectModule->GetMetaObject()); return true; }
		}

		return false;
	}

	return ibValueMetaObjectRecordDataRecorderRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectDocument::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributePosted)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject())
		return false;

	unregisterSelection();

	return ibValueMetaObjectRecordDataRecorderRef::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                             form events                             *
//***********************************************************************

void ibValueMetaObjectDocument::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectDocument::eFormObject
		&& m_propertyDefFormObject->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectDocument::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectDocument::eFormSelect
		&& m_propertyDefFormSelect->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, metaForm->GetAppMetaId());
	}
}

void ibValueMetaObjectDocument::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectDocument::eFormObject
		&& m_propertyDefFormObject->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectDocument::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
	}
	else if (metaForm->GetTypeForm() == ibValueMetaObjectDocument::eFormSelect
		&& m_propertyDefFormSelect->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormSelect, ibNOT_FOUND);
	}
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectDocument, "Document", g_metaDocumentCLSID);
