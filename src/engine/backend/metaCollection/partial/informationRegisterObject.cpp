#include "informationRegister.h"

#include "backend/appData.h"
#include "backend/metaData.h"   // GetFactoryCountChanges — the version an explorer is built at
#include "backend/session/session.h"
#include "backend/session/sessionException.h"   // ibBackendSessionException — no base open to write the record
#include "backend/databaseLayer/connectionPool.h"
#include "backend/system/systemManager.h"

////////////////////////////////////////////////////////////////////////////////////////////////////

// WriteRecordSet / DeleteRecordSet inherited from ibValueRecordSetObject
// (Phase B template-method) — the scaffold is in commonObject.cpp; the
// Begin/Commit + LockByKeys helpers it calls live in commonObjectRecordSetQuery.cpp.

// A period as the register keeps it — truncated to its periodicity; anything but a date as it is.
static ibValue TruncateToPeriod(const ibValue& period, ibTotalsPeriod unit)
{
	if (period.GetType() != TYPE_DATE)
		return period;
	return ibValue(period.GetDate().BeginOfPeriod(unit));
}

// …and the manager's own line, before anything asks by its key: a write, a read, a delete all name the month a
// monthly register keeps, whatever day the caller set.
template <class TMeta>
static void TruncateLinePeriod(const TMeta* meta, ibValueModel::ibValueModelReturnLine* line)
{
	const ibTotalsPeriod unit = meta->GetPeriodicityUnit();
	if (unit == ibTotalsPeriod::Second || line == nullptr || meta->GetRegisterPeriod() == nullptr)
		return;
	const ibAppMetaId period = meta->GetRegisterPeriod()->GetAppMetaId();
	ibValue written;
	line->GetValueByMetaId(period, written);
	line->SetValueByMetaId(period, TruncateToPeriod(written, unit));
}

// The key the manager's fields name (commonObjectManagerQuery.cpp).
ibUniqueKeyPair ibRecordKeyOf(const ibValueMetaObjectRegisterData* meta, ibValueModel::ibValueModelReturnLine* line);

// The set's own part of it: every line's period and the key's, truncated first — the delete by the key and the lines
// written after it then name the same month.
bool ibValueRecordSetObjectInformationRegister::SaveData(bool replace, bool clearTable)
{
	const ibTotalsPeriod unit = m_metaObject->GetPeriodicityUnit();
	if (unit != ibTotalsPeriod::Second) {
		const ibAppMetaId period = m_metaObject->GetRegisterPeriod()->GetAppMetaId();
		for (long row = 0; row < GetRowCount(); row++)
			if (ibComposerNode* node = GetViewData<ibComposerNode>(GetItem(row)))
				node->SetValue(period.GetValue(), TruncateToPeriod(node->GetTableValue(period.GetValue()), unit), true);
		if (FindKeyValue(period))
			SetKeyValue(period, TruncateToPeriod(GetKeyValue(period), unit));
	}
	return ibValueRecordSetObject::SaveData(replace, clearTable);
}

////////////////////////////////////////////////////////////////////////////////////////////////////

const ibSourceExplorer* ibValueRecordManagerObjectInformationRegister::GetSourceExplorer() const
{
	if (!m_sourceExplorer->Reset(m_metaObject->GetMetaData()->GetFactoryCountChanges(),
		ibT("Ref"), _("Ref"), m_metaObject->GetAppMetaId(), GetClassType(),
		false, false))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is

	ibValueMetaObjectInformationRegister* metaRef = nullptr;

	if (m_metaObject->ConvertToValue(metaRef)) {
		if (metaRef->GetPeriodicity() != ibPeriodicity::eNonPeriodic) {
			m_sourceExplorer->AppendColumn(metaRef->GetRegisterPeriod(), metaRef->GetRegisterPeriod()->GetColumnId());
		}
	}

	for (const auto object : m_metaObject->GetDimensionArrayObject()) {
		m_sourceExplorer->AppendColumn(object, object->GetColumnId());
	}

	for (const auto object : m_metaObject->GetResourceArrayObject()) {
		m_sourceExplorer->AppendColumn(object, object->GetColumnId());
	}

	for (const auto object : m_metaObject->GetAttributeArrayObject()) {
		m_sourceExplorer->AppendColumn(object, object->GetColumnId());
	}

	return m_sourceExplorer;
}

#pragma region _form_builder_h_
void ibValueRecordManagerObjectInformationRegister::ShowFormValue(const ibFormRequest& request, ibBackendControlFrame* ownerControl)
{
	ibBackendValueForm* const foundedForm = GetForm();

	if (foundedForm && foundedForm->IsShown()) {
		foundedForm->ActivateForm();
		return;
	}

	//if form is not initialized then generate  
	const ibFormPtr<ibBackendValueForm> valueForm =
		GetFormValue(request, ownerControl);

	if (valueForm) {
		valueForm->Modify(m_recordSet->IsModified());
		valueForm->ShowForm();
	}
}

ibFormPtr<ibBackendValueForm> ibValueRecordManagerObjectInformationRegister::GetFormValue(const ibFormRequest& request, ibBackendControlFrame* ownerControl)
{
	ibBackendValueForm* const foundedForm = GetForm();

	if (foundedForm == nullptr) {

		// A record's window is keyed by the record: one window per record.
		ibFormRequest recordRequest = request;
		recordRequest.m_formGuid = m_objGuid;

		const ibFormPtr<ibBackendValueForm> createdForm = m_metaObject->CreateAndBuildForm(
			recordRequest,
			ibValueMetaObjectInformationRegister::eFormRecord,
			ownerControl,
			this
		);

		if (createdForm)
			createdForm->CloseOnOwnerClose(false);

		return createdForm;
	}

	return ibFormPtr<ibBackendValueForm>(foundedForm);   // the open one — its window holds it
}
#pragma endregion

bool ibValueRecordManagerObjectInformationRegister::WriteRegister(bool replace)
{
	if (!appData->StudioMode())
	{
		ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();

		if (!scope || !scope->IsOpen())
			ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));

		if (!ibBackendException::IsEvalMode())
		{
			{
				scope.SafeBeginTransaction();

				bool newObject = ibValueRecordManagerObjectInformationRegister::IsNewObject();

				// The record's period truncated before anything asks by it — the probe for a record already there asks
				// by the month a monthly register keeps.
				TruncateLinePeriod(m_metaObject, m_recordLine);

				// A REGISTER'S KEY FLOATS OVER ITS DIMENSIONS, so editing one does not modify a record — it
				// REPLACES it: the old key is gone from the table and a row under a new key is what remains.
				// SaveData rewrites m_objGuid's composite in place (SetKeyValues), so the previous one has to be
				// taken now, before the write.
				const ibRowMetaValues keyBefore = m_objGuid.GetKeyValues();

				if (!SaveData(replace)) {   // Write(False) adds and nothing else — SaveData refuses a taken key
					scope.SafeRollBackTransaction();
					ibBackendException::Error(_("Register '%s': failed to store the record"),
						m_metaObject != nullptr ? m_metaObject->GetSynonym() : ibString());
					return false;
				}

				ibBackendValueForm::UpdateFormUniqueKey(m_objGuid);

				scope.SafeCommitTransaction();

				// Told afterwards if there is anybody to tell — ibFormToNotify (backend_form.h).
				ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });

				// WHICH NEWS THE LIST NEEDS is not "was this new" but "can the list still find the row it knows".
				// It identifies rows by their key, so only an identity that APPEARED or MOVED is worth an anchor;
				// a plain re-write leaves every key where it was and must not drag the user's cursor to it (an
				// object form sits open while the list is browsed elsewhere). A key change is, for the list,
				// exactly a create: the row it held is gone, this one is new.
				const bool keyMoved = !newObject && m_objGuid.GetKeyValues() != keyBefore;

				if ((newObject || keyMoved) && valueForm != nullptr) valueForm->NotifyCreate(GetValue());
				else if (valueForm != nullptr) valueForm->NotifyChange(GetValue());
			}

			m_recordSet->Modify(false);
		}
	}

	return true;
}

bool ibValueRecordManagerObjectInformationRegister::DeleteRegister()
{
	if (!appData->StudioMode())
	{
		ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();

		if (!scope || !scope->IsOpen())
			ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));

		if (!ibBackendException::IsEvalMode())
		{
			{
				// Told afterwards if there is anybody to tell — ibFormToNotify (backend_form.h).
				ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });
				{
					scope.SafeBeginTransaction();

					TruncateLinePeriod(m_metaObject, m_recordLine);   // deleted by the month it is kept under
					if (!DeleteData()) {
						scope.SafeRollBackTransaction();
						ibBackendException::Error(_("Register '%s': failed to delete the record"),
							m_metaObject != nullptr ? m_metaObject->GetSynonym() : ibString());
						return false;
					}

					scope.SafeCommitTransaction();

					if (valueForm != nullptr) valueForm->NotifyDelete(GetValue());
				}
				m_recordSet->Modify(false);
			}
		}
	}

	return true;
}

enum recordManager
{
	enCopyRecordManager,
	enWriteRecordManager,
	enDeleteRecordManager,
	enModifiedRecordManager,
	enReadRecordManager,
	enSelectedRecordManager,
	enGetFormRecord,
	enGetTemplate,
	enGetMetadataRecordManager
};

// 🛑 THIS ORDER IS FillMembers' ORDER. A row's data is its place on its binder's level (counted from 0 for each
// binder), and CallAsFunc switches on it — so an enumerator out of step runs a different verb: `Write` landed on
// Load, `Load` on Unload and `Unload` on Write (2026-09-03, posting a goods receipt from the sandbox).
enum recordSet
{
	enAdd = 0,
	enCount,
	enClear,
	enWriteRecordSet,
	enLoad,
	enUnload,
	enModifiedRecordSet,
	enReadRecordSet,
	enSelectedRecordSet,
	enGetMetadataRecordSet,
};

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

void ibValueRecordSetObjectInformationRegister::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Add"), ibT("Add()"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));
	helper.AppendFunc(ibT("Clear"), ibT("Clear()"));
	helper.AppendFunc(ibT("Write"), 1, ibT("Write(replace : boolean)"));
	helper.AppendFunc(ibT("Load"), 1, ibT("Load(value : any table)"));
	helper.AppendFunc(ibT("Unload"), ibT("Unload()"));
	helper.AppendFunc(ibT("Modified"), ibT("Modified()"));
	helper.AppendFunc(ibT("Read"), ibT("Read()"));
	helper.AppendFunc(ibT("Selected"), ibT("Selected()"));
	helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"));

	// `Filter` is NOT declared here: it is an EXPORT VARIABLE of the set, bound in InitializeObject
	// (commonObject.cpp), and module exports reach this same table on their own. Naming it twice put
	// it in the list twice — and the second saying could only ever be the one to remove, because the
	// bind is what every module-backed value uses.
}

void ibValueRecordManagerObjectInformationRegister::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Copy"), ibT("Copy()"));
	helper.AppendFunc(ibT("Write"), 1, ibT("Write(replace : boolean)"));
	helper.AppendFunc(ibT("Delete"), ibT("Delete()"));
	helper.AppendFunc(ibT("Modified"), ibT("Modified()"));
	helper.AppendFunc(ibT("Read"), ibT("Read()"));
	helper.AppendFunc(ibT("Selected"), ibT("Selected()"));
	helper.AppendFunc(ibT("GetFormRecord"), 3, ibT("GetFormRecord(name : string, owner : any, id : guid)"));
	helper.AppendFunc(ibT("GetTemplate"), 1, ibT("GetTemplate(name : string)"));
	helper.AppendFunc(ibT("GetMetadata"), ibT("getMetadata()"));

	//set object name
	ibString objectName;

	//fill custom object
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (!object->GetObjectNameAsString(objectName))
			continue;
		helper.AppendProp(
			objectName,
			object->GetAppMetaId()
		);
	}
}

bool ibValueRecordManagerObjectInformationRegister::SetPropVal(const long lPropNum, const ibValue& varPropVal)       //setting attribute
{
	return SetValueByMetaId(
		m_members.GetPropData(lPropNum), varPropVal
	);
}

bool ibValueRecordManagerObjectInformationRegister::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	return GetValueByMetaId(
		m_members.GetPropData(lPropNum), pvarPropVal
	);
}

//////////////////////////////////////////////////////////////////////////

bool ibValueRecordSetObjectInformationRegister::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return ibValueRecordSetObject::SetPropVal(lPropNum, varPropVal);   // the set's own (LockForUpdate) — the base's
}

bool ibValueRecordSetObjectInformationRegister::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	// The set's own properties (Filter) live on the base — asked here first because a register may add
	// its own later, and answered by the base when it has none of its own. Returning false outright is
	// what kept `Filter` unreachable from outside while it was declared in this very file's member
	// table (2026-09-05).
	return ibValueRecordSetObject::GetPropVal(lPropNum, pvarPropVal);
}

bool ibValueRecordSetObjectInformationRegister::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	const ibMetaData* metaData = m_metaObject->GetMetaData();
	ibASSERT(metaData);

	switch (m_members.GetMethodData(lMethodNum, this, &ibValueRecordSetObjectInformationRegister::FillMembers))
	{
	case recordSet::enAdd:
		pvarRetValue = new ibValueRecordSetObjectRegisterReturnLine(this, GetItem(AppendRow()));
		return true;
	case recordSet::enCount:
		pvarRetValue = (unsigned int)GetRowCount();
		return true;
	case recordSet::enClear:
		ibValueModelStorage::Clear();
		// ⭐ CLEARING IS A CHANGE. Emptying the set is how a handler says "no movements" - and the
		// document's final write skips a set that is not modified, so an unmarked Clear would leave
		// yesterday's movements standing.
		Modify(true);
		return true;
	case recordSet::enLoad:
		LoadDataFromTable(paParams[0]->ConvertToType<ibValueModel>());
		return true;
	case recordSet::enUnload:
		pvarRetValue = SaveDataToTable();
		return true;
	case recordSet::enWriteRecordSet:
	{
		const bool replace = lSizeArray > 0 ? paParams[0]->GetBoolean() : true;
		WriteRecordSet(replace, /*clearTable*/ !replace);
		return true;
	}
	case recordSet::enModifiedRecordSet:
		pvarRetValue = m_objModified;
		return true;
	case recordSet::enReadRecordSet:
		Read();
		return true;
	case recordSet::enSelectedRecordSet:
		pvarRetValue = Selected();
		return true;
	case recordSet::enGetMetadataRecordSet:
		pvarRetValue = GetMetaObject();
		return true;
	}

	return ibValueRecordSetObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

bool ibValueRecordManagerObjectInformationRegister::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case recordManager::enCopyRecordManager:
		pvarRetValue = CopyRegister();
		return true;
	case recordManager::enWriteRecordManager:
		// ⚠ `Write()` IS `Write(False)`: a record is added, and a key already taken is refused in words — the same
		// answer the form gives (informationRegisterAction.cpp). Replacing another record is said out loud, as
		// `Write(True)` (Max, 2026-09-24: "the manager must complain too, when you try to make the record new").
		pvarRetValue = WriteRegister(
			lSizeArray > 0 ?
			paParams[0]->GetBoolean() : false
		);
		return true;
	case recordManager::enDeleteRecordManager:
		pvarRetValue = DeleteRegister();
		return true;
	case recordManager::enModifiedRecordManager:
		pvarRetValue = m_recordSet->IsModified();
		return true;
	case recordManager::enReadRecordManager:
		// By the key its own fields name — the set read with no key is every record (ReadData says the rest).
		TruncateLinePeriod(m_metaObject, m_recordLine);
		pvarRetValue = ReadData(ibRecordKeyOf(m_metaObject, m_recordLine));
		return true;
	case recordManager::enSelectedRecordManager:
		pvarRetValue = m_recordSet->Selected();
		return true;
	case recordManager::enGetFormRecord:
		pvarRetValue = GetFormValue(
			lSizeArray > 0 ? ibFormRequest(paParams[0]->GetString()) : ibFormRequest(),
			lSizeArray > 1 ? paParams[1]->ConvertToType<ibBackendControlFrame>() : nullptr
		);
		return true;
	case enGetTemplate:
		pvarRetValue = m_metaObject->GetTemplate(paParams[0]->GetString());
		return true;
	case recordManager::enGetMetadataRecordManager:
		pvarRetValue = m_metaObject;
		return true;
	}

	return false;
}