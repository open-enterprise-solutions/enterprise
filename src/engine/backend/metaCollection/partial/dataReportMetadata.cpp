////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : report - metaData
////////////////////////////////////////////////////////////////////////////

#include "dataReport.h"
#include "core/serialize/dataBuilder.h"
#include "backend/metaData.h"
#include "backend/metadataReport.h"
#include "backend/moduleManager/moduleManagerExt.h"
#include "backend/session/session.h"


//********************************************************************************************
//*                                      metaData                                            *
//********************************************************************************************

ibValueMetaObjectReport::ibValueMetaObjectReport() : ibValueMetaObjectRecordDataExt()
{
}

// NO HANDLER IN THE OBJECT MODULE. A report used to offer `Composing(StandartProcessing)`, back
// when the object itself composed; it does not — it points at the composer it declares, and the
// box showing that composer runs it. Declaring a handler nothing raises is worse than none: the
// studio would list it, an author would write into it, and it would never be called.
void ibValueMetaObjectReport::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
	}
}

ibValueMetaObjectReport::~ibValueMetaObjectReport()
{
}

ibValueMetaObjectFormBase* ibValueMetaObjectReport::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormReport && m_propertyDefFormObject->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormObject->GetValueAsInteger());
	}

	return nullptr;
}

#include "dataReportManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectReport::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectReport(this));
}

#include "backend/appData.h"

ibValuePtr<ibValueRecordDataObjectExt> ibValueMetaObjectReport::CreateObjectExtValue() const
{
	if (IsExternalCreate()) {
		// External data tool — m_objectValue lives on the data tool's own moduleManager,
		// not on session's main-application mm. Pull it from m_metaData
		// (= ibMetaDataDataTool for external data tools).
		auto* extMeta = dynamic_cast<ibMetaDataReport*>(m_metaData);
		ibValueModuleManager* mm = extMeta ? extMeta->GetManagerModule() : nullptr;
		return ibValuePtr<ibValueRecordDataObjectExt>(mm ? dynamic_cast<ibValueRecordDataObjectExt*>(mm->GetObjectValue()) : nullptr);
	}

	ibValueRecordDataObjectReport* pDataRef = nullptr;
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef))
			return ibValuePtr<ibValueRecordDataObjectExt>(pDataRef);
	}
	return ibValuePtr<ibValueRecordDataObjectExt>(new ibValueRecordDataObjectReport(this));
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectReport::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormReport:
		return ibSourcePtr<ibSourceDataObject>(CreateObjectValue());
	}

	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectReport::GetObjectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectReport::eFormReport,
		ownerControl, CreateObjectValue()
	);
}
#pragma endregion

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectReport::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyObjectModule->GetName(), m_propertyObjectModule->GetNodeValue());
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	node.SetValue(m_propertyDefFormObject->GetName(), GetGuidById(m_propertyDefFormObject->GetValueAsInteger()).str());

	// 🛑 …AND THE DEFAULT COMPOSER, by the same road (Max, 2026-08-20: "you missed it when you did the
	// main composer"). A report declares TWO things about itself — the form it opens with and the
	// composer it composes by — and the second was given a property, a choice in the header and a
	// first-one-wins rule, but never a line here: it was set, used, saved nowhere, and came back
	// "<not selected>" on the next open.
	//
	// BY GUID, not by metaId: an id is only unique inside the container that stamped it, and an
	// external report is carried between applications — which is exactly why the form beside it
	// travels this way.
	node.SetValue(m_propertyDefComposer->GetName(), GetGuidById(m_propertyDefComposer->GetValueAsInteger()).str());

	return true;
}

bool ibValueMetaObjectReport::ReadData(const ibDataNode& node)
{
	m_propertyObjectModule->SetNodeValue(node.GetProperty(m_propertyObjectModule->GetName()));
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	m_propertyDefFormObject->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormObject->GetName())));
	m_propertyDefComposer->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefComposer->GetName())));

	return true;
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectReport::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataExt::OnCreateMetaObject(metaData, flags))
		return false;

	return (!IsExternalCreate() ? (*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags) : true) &&
		(*m_propertyObjectModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectReport::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!IsExternalCreate()) {

		if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
			return false;

		if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData))
			return false;
	}
	else {

		if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData))
			return false;
	}

	return ibValueMetaObjectRecordDataExt::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectReport::OnSaveMetaObject(int flags)
{
	if (!IsExternalCreate()) {
		if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
			return false;
	}

	if (!(*m_propertyObjectModule)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataExt::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectReport::OnDeleteMetaObject()
{
	if (!IsExternalCreate()) {
		if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
			return false;
	}

	if (!(*m_propertyObjectModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataExt::OnDeleteMetaObject();
}

bool ibValueMetaObjectReport::OnReloadMetaObject()
{
	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordDataObjectReport* pDataRef = nullptr;
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef)) {
			return true;
		}
		return pDataRef->InitializeObject();
	}

	return true;
}

bool ibValueMetaObjectReport::OnBeforeRunMetaObject(int flags)
{
	if (!IsExternalCreate()) {
		if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags)) {
			return false;
		}
	}

	if (!(*m_propertyObjectModule)->OnBeforeRunMetaObject(flags)) {
		return false;
	}

	return ibValueMetaObjectRecordDataExt::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectReport::OnAfterRunMetaObject(int flags)
{
	if (!IsExternalCreate()) {
		if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags)) {
			return false;
		}
	}

	if (!(*m_propertyObjectModule)->OnAfterRunMetaObject(flags)) {
		return false;
	}

	if (auto* cc = m_metaData->GetCompileCache()) {
		if (ibValueMetaObjectRecordDataExt::OnAfterRunMetaObject(flags))
			return cc->AddCompileModule(m_propertyObjectModule->GetMetaObject(), [this]() -> ibValue { return CreateObjectValue(); });
		return false;
	}

	return ibValueMetaObjectRecordDataExt::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectReport::OnBeforeCloseMetaObject()
{
	if (!IsExternalCreate()) {
		if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject()) {
			return false;
		}
	}

	if (!(*m_propertyObjectModule)->OnBeforeCloseMetaObject()) {
		return false;
	}

	if (auto* cc = m_metaData->GetCompileCache()) {
		if (ibValueMetaObjectRecordDataExt::OnBeforeCloseMetaObject())
			{ cc->RemoveCompileModule(m_propertyObjectModule->GetMetaObject()); return true; }
		return false;
	}

	return ibValueMetaObjectRecordDataExt::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectReport::OnAfterCloseMetaObject()
{
	if (!IsExternalCreate()) {
		if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject())
			return false;
	}

	if (!(*m_propertyObjectModule)->OnAfterCloseMetaObject()) {
		return false;
	}

	return ibValueMetaObjectRecordDataExt::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                             form events                             *
//***********************************************************************

void ibValueMetaObjectReport::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectReport::eFormReport
		&& m_propertyDefFormObject->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, metaForm->GetAppMetaId());
	}
}

// ⭐ THE FIRST COMPOSER IS THE DEFAULT ONE. A report declares a composer because it wants a report;
// making them then hunt for a "default composer" property to fill in would be asking a question
// whose answer is already obvious. The same pair of hooks the default FORM has, for the same reason.
void ibValueMetaObjectReport::OnCreateComposerObject(ibValueMetaObjectTemplate* metaComposer)
{
	if (metaComposer != nullptr && m_propertyDefComposer->GetValueAsInteger() == ibNOT_FOUND)
		ibPropertyGate::SetValue(this, m_propertyDefComposer, metaComposer->GetAppMetaId());
}

void ibValueMetaObjectReport::OnRemoveComposerObject(ibValueMetaObjectTemplate* metaComposer)
{
	if (metaComposer != nullptr && m_propertyDefComposer->GetValueAsInteger() == metaComposer->GetAppMetaId())
		ibPropertyGate::SetValue(this, m_propertyDefComposer, ibNOT_FOUND);
}

void ibValueMetaObjectReport::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectReport::eFormReport
		&& m_propertyDefFormObject->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormObject, ibNOT_FOUND);
	}
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectReport, "Report", g_metaReportCLSID);
METADATA_TYPE_REGISTER(ibValueMetaObjectExternalReport, "ExternalReport", g_metaExternalReportCLSID);
