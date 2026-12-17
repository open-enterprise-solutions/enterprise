#include "accumulationRegister.h"
#include "core/serialize/dataBuilder.h"
#include "backend/system/value/valueDynamicList.h"   // ibValueDynamicList — the standard list migrates onto the universal dynamic list
#include "backend/metadataApplication.h"
#include "backend/moduleManager/moduleManager.h"
#include "backend/metaData.h"   // ibMetaData::RegisterSource — the register registers its balance / turnover into its OWN application

//***********************************************************************
//*                         metaData                                    * 
//***********************************************************************


/////////////////////////////////////////////////////////////////////////

ibValueMetaObjectAccumulationRegister::ibValueMetaObjectAccumulationRegister() : ibValueMetaObjectRegisterData()
{
	// The two totals tables. Created HERE, as predefined children — which is what reserves their ids:
	// GenerateNewId walks every child in the tree, so from this point on nothing else can be handed
	// the same number. They carry no state beyond that identity, so there is no property to hang them
	// on; the reference is the whole of what the register needs.
	m_totalsBalances = CreateMetaObjectAndSetParent<ibValueMetaObjectTotals>(ibT("BalanceTotals"), _("Balance totals"));
	m_totalsTurnovers = CreateMetaObjectAndSetParent<ibValueMetaObjectTotals>(ibT("TurnoverTotals"), _("Turnover totals"));
}

// The standard procedures it declares (ibValueMetaObject::GetStandartProcedures).
void ibValueMetaObjectAccumulationRegister::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Object) {
		list.SetDefaultProcedure(ibT("BeforeWrite"), ibContentHelper::eProcedureHelper, { ibT("Cancel"), ibT("Replacing") });
		list.SetDefaultProcedure(ibT("OnWrite"), ibContentHelper::eProcedureHelper, { ibT("Cancel"), ibT("Replacing") });
		list.SetDefaultProcedure(ibT("BeforeDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
		list.SetDefaultProcedure(ibT("OnDelete"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
	}
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("FormGetProcessing"), ibContentHelper::eProcedureHelper, { ibT("Form"), ibT("Cancel") });
	}
}

ibValueMetaObjectAccumulationRegister::~ibValueMetaObjectAccumulationRegister()
{
	//wxDELETE((*m_propertyAttributeRecordType));
}

ibValueMetaObjectFormBase* ibValueMetaObjectAccumulationRegister::GetDefaultFormById(const ibFormType& id) const
{
	if (id == eFormList && m_propertyDefFormList->GetValueAsInteger() != ibNOT_FOUND) {
		return FindFormObjectByFilter(m_propertyDefFormList->GetValueAsInteger());
	}

	return nullptr;
}

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectAccumulationRegister::GetListForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return ibValueMetaObjectGenericData::CreateAndBuildForm(
		request,
		ibValueMetaObjectAccumulationRegister::eFormList,
		ownerControl, ibCreateList(request.m_create, GetQueryable(), GetRegisterPeriod()->GetQueryColumn())   // migrated onto the universal dynamic list
	);
}
#pragma endregion

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectAccumulationRegister::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeRecordType->GetName(), m_propertyAttributeRecordType->GetNodeValue());

	node.SetValue(m_propertyDefFormList->GetName(), GetGuidById(m_propertyDefFormList->GetValueAsInteger()).str());

	node.SetProperty(m_propertyRegisterType->GetName(), m_propertyRegisterType->GetNodeValue());

	node.SetProperty(m_propertySplitTotals->GetName(), m_propertySplitTotals->GetNodeValue());

	// The two totals tables are written for their IDENTITY alone: the sub-node carries each object's
	// metaId, which is what makes the id survive a save and what the schema differ matches the
	// physical table by. Losing them here would hand every register the same (zero) id on the next
	// load, and ibSchemaSnapshot::Shared would then pour one register's columns into another's table.
	m_totalsBalances->SaveNode(node.Child(ibT("BalanceTotals")));
	m_totalsTurnovers->SaveNode(node.Child(ibT("TurnoverTotals")));

	node.SetProperty(m_propertyObjectModule->GetName(), m_propertyObjectModule->GetNodeValue());
	node.SetProperty(m_propertyManagerModule->GetName(), m_propertyManagerModule->GetNodeValue());

	return ibValueMetaObjectRegisterData::WriteData(node);
}

bool ibValueMetaObjectAccumulationRegister::ReadData(const ibDataNode& node)
{
	m_propertyAttributeRecordType->SetNodeValue(node.GetProperty(m_propertyAttributeRecordType->GetName()));

	m_propertyDefFormList->SetValue(GetIdByGuid(node.GetValue<ibString>(m_propertyDefFormList->GetName())));

	m_propertyRegisterType->SetNodeValue(node.GetProperty(m_propertyRegisterType->GetName()));

	m_propertySplitTotals->SetNodeValue(node.GetProperty(m_propertySplitTotals->GetName()));

	// Absent sub-node = an application written before the totals tables existed. The object keeps
	// the id it was given at construction rather than being left at zero.
	if (auto totals = node.FindChild(ibT("BalanceTotals")))
		m_totalsBalances->LoadNode(*totals);
	if (auto totals = node.FindChild(ibT("TurnoverTotals")))
		m_totalsTurnovers->LoadNode(*totals);

	m_propertyObjectModule->SetNodeValue(node.GetProperty(m_propertyObjectModule->GetName()));
	m_propertyManagerModule->SetNodeValue(node.GetProperty(m_propertyManagerModule->GetName()));

	return ibValueMetaObjectRegisterData::ReadData(node);
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

#include "backend/appData.h"

bool ibValueMetaObjectAccumulationRegister::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRegisterData::OnCreateMetaObject(metaData, flags))
		return false;

	// The totals tables are stamped HERE and only here: this is where a predefined child takes its
	// metaId from the application's counter, which is also what reserves it against every later
	// GenerateNewId. On a load the id comes from the saved sub-node instead, which is why both
	// directions of WriteData / ReadData carry them.
	return (*m_propertyAttributeRecordType)->OnCreateMetaObject(metaData, flags) &&
		m_totalsBalances->OnCreateMetaObject(metaData, flags) &&
		m_totalsTurnovers->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyManagerModule)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyObjectModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectAccumulationRegister::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeRecordType)->OnLoadMetaObject(metaData))
		return false;

	if (!m_totalsBalances->OnLoadMetaObject(metaData))
		return false;

	if (!m_totalsTurnovers->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyManagerModule)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyObjectModule)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRegisterData::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectAccumulationRegister::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeRecordType)->OnSaveMetaObject(flags))
		return false;

	if (!m_totalsBalances->OnSaveMetaObject(flags))
		return false;

	if (!m_totalsTurnovers->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRegisterData::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectAccumulationRegister::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeRecordType)->OnDeleteMetaObject())
		return false;

	if (!m_totalsBalances->OnDeleteMetaObject())
		return false;

	if (!m_totalsTurnovers->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRegisterData::OnDeleteMetaObject();
}

bool ibValueMetaObjectAccumulationRegister::OnReloadMetaObject()
{
	// ⭐⭐ WHICH TABLES THIS REGISTER OFFERS IS DECIDED BY ITS TYPE, AND THE TYPE CAN CHANGE.
	//
	// The registration below (OnAfterRunMetaObject) already asks — `.Balance` and
	// `.BalanceAndTurnovers` only for a register that keeps balances. But it asks ONCE, when the
	// metaobject runs. Switch the register to turnovers afterwards and the two tables stay
	// registered: the catalogue goes on offering a balance the register no longer has, and the
	// property panel and the query constructor say different things about the same object.
	//
	// So the answer is re-taken on reload, which is what a studio edit ends in. Unregistering is
	// unconditional (removing what is not there is a no-op) and registering follows the type as it
	// is NOW — same rule, asked again rather than remembered. A DELETED register offers nothing: the
	// delete reloads it too, and the two tables outlived it (see the accounting register's reload).
	if (m_metaData != nullptr) {
		m_metaData->UnregisterSource(&m_balance);
		m_metaData->UnregisterSource(&m_balanceAndTurnover);
		if (GetRegisterType() == ibRegisterType::eBalances && !IsDeleted()) {
			m_metaData->RegisterSource(&m_balance);
			m_metaData->RegisterSource(&m_balanceAndTurnover);
		}
	}

	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordSetObjectAccumulationRegister* recordSet = nullptr;
		if (cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), recordSet)) {
			if (!recordSet->InitializeObject())
				return false;
		}
	}

	return true;
}

#include "backend/objCtor.h"

bool ibValueMetaObjectAccumulationRegister::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeRecordType)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeRunMetaObject(flags))
		return false;

	registerSelection();

	return ibValueMetaObjectRegisterData::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectAccumulationRegister::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeRecordType)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyManagerModule)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyObjectModule)->OnAfterRunMetaObject(flags))
		return false;

	// Custom virtual-table descriptors (balances / turnovers). The base records descriptor is registered by
	// ibValueMetaObjectRegisterData::OnAfterRunMetaObject below. Registered into the application's OWN factory —
	// it is per-application, so a read-only DB load (onlyLoadFlag) still registers its own sources.
	//
	// ⚠ ONLY THE TABLES THIS REGISTER ACTUALLY HAS. A turnover-only register keeps no balance: its
	// view carries no opening / closing / expense column at all (accumulationRegisterSchema.cpp gates
	// them on eBalances). Registering `.Balance` and `.BalanceAndTurnovers` for it anyway put two
	// tables in every catalogue that answered with dimensions and not one resource column — a source
	// a person can pick, join and select nothing from. What a register does not have, it does not offer.
	m_metaData->RegisterSource(&m_turnover);
	if (GetRegisterType() == ibRegisterType::eBalances) {
		m_metaData->RegisterSource(&m_balance);
		m_metaData->RegisterSource(&m_balanceAndTurnover);
	}

	if (auto* cc = m_metaData->GetCompileCache()) {

		if (ibValueMetaObjectRegisterData::OnAfterRunMetaObject(flags)) {

			if (!cc->AddCompileModule(m_propertyObjectModule->GetMetaObject(), [this]() -> ibValue { return CreateRecordSetObjectValue(); }))
				return false;

			return true;
		}
	}

	return ibValueMetaObjectRegisterData::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectAccumulationRegister::OnBeforeCloseMetaObject()
{
	// ⚠ ALL THREE, UNCONDITIONALLY — deliberately not mirroring the registration's condition. The
	// register type can be changed while the application is open, and a close that asked the
	// CURRENT type would leave behind whatever was registered under the previous one. Unregistering
	// something never registered is a no-op (the factory just does not find it), so the asymmetry
	// costs nothing and removes a whole class of dangling descriptor.
	m_metaData->UnregisterSource(&m_balance);
	m_metaData->UnregisterSource(&m_turnover);
	m_metaData->UnregisterSource(&m_balanceAndTurnover);

	if (!(*m_propertyAttributeRecordType)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnBeforeCloseMetaObject())
		return false;


	if (auto* cc = m_metaData->GetCompileCache()) {

		if (ibValueMetaObjectRegisterData::OnBeforeCloseMetaObject()) {

			cc->RemoveCompileModule(m_propertyObjectModule->GetMetaObject());

			return true;
		}
	}

	return ibValueMetaObjectRegisterData::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectAccumulationRegister::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeRecordType)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyManagerModule)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyObjectModule)->OnAfterCloseMetaObject())
		return false;

	unregisterSelection();

	return ibValueMetaObjectRegisterData::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                             form events                             *
//***********************************************************************

void ibValueMetaObjectAccumulationRegister::OnCreateFormObject(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectAccumulationRegister::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == ibNOT_FOUND)
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, metaForm->GetAppMetaId());
	}
}

void ibValueMetaObjectAccumulationRegister::OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm)
{
	if (metaForm->GetTypeForm() == ibValueMetaObjectAccumulationRegister::eFormList
		&& m_propertyDefFormList->GetValueAsInteger() == metaForm->GetAppMetaId())
	{
		ibPropertyGate::SetValue(this, m_propertyDefFormList, ibNOT_FOUND);
	}
}
#include "accumulationRegisterManager.h"

ibValuePtr<ibValueManagerDataObject> ibValueMetaObjectAccumulationRegister::CreateManagerDataObjectValue() const
{
	return ibValuePtr<ibValueManagerDataObject>(new ibValueManagerDataObjectAccumulationRegister(this));
}

ibValuePtr<ibValueRecordSetObject> ibValueMetaObjectAccumulationRegister::CreateRecordSetObjectRegValue(const ibUniqueKeyPair& uniqueKey) const
{
	if (auto* cc = m_metaData->GetCompileCache()) {
		ibValueRecordSetObject* pDataRef = nullptr;
		if (!cc->FindCompileModule(m_propertyObjectModule->GetMetaObject(), pDataRef)) {
			return ibValuePtr<ibValueRecordSetObject>(new ibValueRecordSetObjectAccumulationRegister(this, uniqueKey));
		}
		return ibValuePtr<ibValueRecordSetObject>(pDataRef);
	}
	return ibValuePtr<ibValueRecordSetObject>(new ibValueRecordSetObjectAccumulationRegister(this, uniqueKey));
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectAccumulationRegister::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	switch (form_id)
	{
	case eFormList:
		return ibSourcePtr<ibSourceDataObject>(ibCreateList(request, GetQueryable(), GetRegisterPeriod()->GetQueryColumn()));   // migrated onto the universal dynamic list
	}

	return nullptr;
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectAccumulationRegister, "AccumulationRegister", g_metaAccumulationRegisterCLSID);

// The totals table's own type. Registered because every metaobject is built through the factory —
// CreateMetaObjectAndSetParent goes through it too — not because anything ever asks for one by name:
// it is nested in the register, absent from ResolveChild, and therefore unreachable from the
// metadata tree, from copy/paste and from script. Hence no named clsid constant either: the id is
// the hash of the name right here, and there is no second place that needs to spell it.
METADATA_TYPE_REGISTER(ibValueMetaObjectAccumulationRegister::ibValueMetaObjectTotals, "AccumulationRegisterTotals");
