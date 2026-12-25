////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : constants - db
////////////////////////////////////////////////////////////////////////////

#include "metaStoredValueObject.h"
#include "backend/metaData.h"
#include "backend/databaseLayer/connectionScope.h"   // ibConnectionScope — the write door's transaction
#include "backend/system/systemManager.h"

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/session/session.h"
#include "backend/session/sessionException.h"   // ibBackendSessionException — no base open to read or write
#include "backend/lock/lockManager.h"
#include "backend/lock/lockException.h"         // ibBackendLockException — no lock manager to hold the constant

// --- vended queryable — the constant's single-row (sys_const) table navigation ---
// The constant HAS one column, and LISTS it under the name that column reports — `Value`: a query reads a
// source's columns from here — `SELECT *`, the query constructor's tree, a name (ResolveColumnByName searches
// this list) — and no longer from its explorer, which is the form's (a source's column and a query's are two
// worlds since #616). Unlisted, a constant offered no field to select.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibConstantQueryable::GetQueryColumns() const
{
	const ibValueMetaObjectStoredValue::ibValueMetaObjectConstantColumn* column = m_meta->GetValueColumn();
	if (column == nullptr)
		return {};
	return { column->GetQueryColumn() };
}
// The metaobject behind this source — and its key and number, read off the same m_meta.
const ibValueMetaObjectGenericData* ibConstantQueryable::GetSourceMetaObject() const { return m_meta; }
const ibUniqueKey& ibConstantQueryable::GetQueryTableGuid() const { return m_meta->GetGuid(); }
ibQueryId ibConstantQueryable::GetQueryTableId() const { return m_meta->GetAppMetaId(); }

ibString ibConstantQueryable::GetQueryTableName() const { return m_meta->GetPhysicalTableName(); }
const ibMetaData* ibConstantQueryable::GetMetaData() const { return m_meta->GetMetaData(); }
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibConstantQueryable::GetPrimaryKeyColumns() const {
	// The single-row sys_const key (UPSERT match) — a RAW column, no metadata translation.
	static const std::shared_ptr<const ibBackendQueryColumn> s_recordKey = ibBackendColumnRawDB::String(ibT("RECORD_KEY"));
	return { s_recordKey };
}
// (value materialisation moved to ibDbTableProvider — the queryable names no attribute / L1.)

//***********************************************************************
//*                           constant value                            *
//***********************************************************************

ibValuePtr<ibValueRecordDataObjectConstant> ibValueMetaObjectStoredValue::CreateRecordDataObjectValue() const
{
	ibValueRecordDataObjectConstant* pDataRef = nullptr;
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (cc->FindCompileModule(m_propertyModule->GetMetaObject(), pDataRef))
			return ibValuePtr<ibValueRecordDataObjectConstant>(pDataRef);   // the cache's, initialised already
	}

	// Held BEFORE its module runs, as every data object is (issue #154): the module's top level may take
	// `ThisObject` and let it go again. It used to run inside the constructor, where nothing could hold it.
	const ibValuePtr<ibValueRecordDataObjectConstant> created(new ibValueRecordDataObjectConstant(this));
	created->InitializeObject();
	return created;
}

//*********************************************************************************************
//*                                  ibValueRecordDataObjectConstant                                     *
//*********************************************************************************************

bool ibValueRecordDataObjectConstant::InitializeObject(const ibValueRecordDataObjectConstant* source)
{
	ibValueModuleManager* moduleManager = ibSession::EditModuleManagerFor(m_metaObject->GetMetaData());
	ibASSERT(moduleManager);

	// Descriptor parent first — subsequent BindVariable /
	// InitializeRuntime picks up the parent on lazy creation, no
	// after-fact cascade needed.
	ibRuntimeModuleDataObject::SetParent(moduleManager);
	BindContextVariable(ibT("ThisObject"), this);
	// Constant's Value is bound to the backing member: `Value` / `Value = …` inside the
	// constant module read/write it directly. Exported, as an object's AdditionalProperties
	// are: an event handler is given the record and reads `Source.Value`. The address is
	// stable (member); the value is filled by GetConstValue() just below.
	BindExportVariable(ibT("Value"), &m_constValue);

	try {
		m_constValue = GetConstValue();
	}
	catch (const ibCoreException&) {
		if (!appData->StudioMode())
			throw;
		return false;
	}

	InitializeRuntime();
	try {
		Compile();
	}
	catch (const ibCoreException&) {
		if (!appData->StudioMode())
			throw;
		return false;
	};
	Run(true);

	//is Ok
	return true;
}

ibValueRecordDataObjectConstant::ibValueRecordDataObjectConstant(const ibValueMetaObjectStoredValue* metaObject)
	: ibValueModuleDataObject(metaObject != nullptr ? metaObject->GetObjectModule() : nullptr, ibValueTypes::TYPE_EMPTY),
	m_objModified(false), m_metaObject(metaObject)
{
	// (No InitializeObject here — the creator runs it once the object is held; see CreateRecordDataObjectValue.)
}

ibValueRecordDataObjectConstant::~ibValueRecordDataObjectConstant()
{
}

ibBackendValueForm* ibValueRecordDataObjectConstant::GetForm() const
{
	return ibBackendValueForm::FindFormByUniqueKey(m_metaObject->GetGuid());
}

bool ibValueRecordDataObjectConstant::ReadSource()
{
	m_constValue = GetConstValue();
	Modify(false);
	return true;
}

void ibValueRecordDataObjectConstant::Modify(bool mod)
{
	// Same as the catalog / document objects (commonObject.cpp): marking a constant modified is an
	// operation on the constant, and looking for a window to tell is an afterthought that only
	// applies where windows exist. Getting a form still raises — it is asking from HERE that was
	// wrong, so the refusal is caught here.
	ibBackendValueForm* const foundedForm = ibFormToNotify([this] { return GetForm(); });

	if (foundedForm != nullptr)
		foundedForm->Modify(mod);

	m_objModified = mod;
}

#include "backend/objCtor.h"

ibClassId ibValueRecordDataObjectConstant::GetClassType() const
{
	return m_metaObject->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
}

ibString ibValueRecordDataObjectConstant::GetClassName() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
}

ibString ibValueRecordDataObjectConstant::GetString() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
}

const ibSourceExplorer* ibValueRecordDataObjectConstant::GetSourceExplorer() const
{
	if (!m_sourceExplorer->Reset(m_metaObject->GetMetaData()->GetFactoryCountChanges(),
		m_metaObject->GetName(), m_metaObject->GetSynonym(), m_metaObject->GetAppMetaId(), GetClassType(),
		false, true))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is

	m_sourceExplorer->AppendColumn(m_metaObject->GetValueColumn(), m_metaObject->GetValueColumn()->GetColumnId());
	return m_sourceExplorer;
}

#pragma region _form_builder_h_
void ibValueRecordDataObjectConstant::ShowFormValue()
{
	ibBackendValueForm* const foundedForm = GetForm();

	if (foundedForm && foundedForm->IsShown()) {
		foundedForm->ActivateForm();
		return;
	}

	//if form is not initialized then generate  
	const ibFormPtr<ibBackendValueForm> valueForm =
		GetFormValue();

	if (valueForm) {
		valueForm->Modify(false);
		valueForm->ShowForm();
	}
}

ibFormPtr<ibBackendValueForm> ibValueRecordDataObjectConstant::GetFormValue()
{
	return ibValueMetaObjectFormBase::CreateAndBuildForm(ibFormRequest(ibString(), m_metaObject->GetGuid()), nullptr, nullptr, this);
}
#pragma endregion

bool ibValueRecordDataObjectConstant::SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal)
{
	if (id == m_metaObject->GetAppMetaId()) {
		// THE VALUE IS SET WHATEVER HAPPENS BELOW. This is modifiedness again wearing another name:
		// the assignment is the operation, telling an open window is the afterthought. Through
		// GetForm rather than the registry directly, so there is one road to catch on.
		m_constValue = m_metaObject->AdjustValue(varMetaVal);
		ibBackendValueForm* const foundedForm = ibFormToNotify([this] { return GetForm(); });
		if (foundedForm != nullptr)
			foundedForm->Modify(true);
		return true;
	}
	return false;
}

bool ibValueRecordDataObjectConstant::GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	if (id == m_metaObject->GetAppMetaId()) {
		pvarMetaVal = m_constValue;
		return true;
	}

	return false;
}


/////////////////////////////////////////////////////////////////////////////////////////////////////

#include "backend/databaseLayer/databaseQueryBuilder.h"     // L2 door — the table-exists gate + the RECORD_KEY row-lock (ir.m_lockForUpdate); value read is L3 (ibDataQueryBuilder)
#include "backend/databaseLayer/databaseErrorCodes.h"
#include "backend/query/dataQueryBuilder.h"                 // SetConstValue: L3 write core (UPSERT the singleton row)

ibValue ibValueRecordDataObjectConstant::GetConstValue() const
{
	ibValue ret;

	if (!appData->StudioMode()) {

		// ⚠ THE SESSION'S CONNECTION, as the write's (SetConstValue) and the read's below. A bare
		// ibDatabaseQueryBuilder took the THREAD's (the db_query channel) and held it through the read, which asks
		// the session's: two connections for one read, and with a pool of one the read waited the pool out (30 s)
		// and answered empty (test_constantWrite, 2026-12-16).
		ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
		if (!scope || !scope->IsOpen())
			ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));

		if (!m_metaObject->AccessRight_Read()) {
			ibBackendAccessException::Error(ibString::Format(_("reading constant '%s'"),
				m_metaObject->GetSynonym()));
			return false;
		}

		ret = m_metaObject->ReadStoredValue();
	}
	else {
		ret = m_metaObject->AdjustValue();
	}

	return ret;
}

ibValue ibValueMetaObjectStoredValue::ReadStoredValue() const
{
	// Read the single sys_const row through the L3 door — the constant IS the queryable (its table) AND the column (its
	// value). The FB FIRST / others LIMIT fork and the raw field concat are gone; the value comes from the L3 selection.
	ibDataQueryBuilder q;
	q.From(GetQueryable());
	// No right is asked here (metaStoredValueObject.h): whoever may be refused asked it before. Left to the session's policy, an
	// option its reader had no right to answered with its initial value, and what it turns on was gone for that person.
	q.WithAccessPolicy(nullptr);

	// ⭐ ITS OWN COLUMN AND NO OTHER - a read by the row's key projects what it names - and the catalogue is not asked for the
	// table: the one row holds every constant and option of the application, and each read of one took all of it, 50 times a sale
	// posted, a third of the posting (2026-12-27). The studio alone reads ahead of its base, where the table may not be yet, nor
	// the column: the whole row is what it can ask for.
	const std::shared_ptr<const ibBackendQueryColumn> value = GetValueColumn()->GetQueryColumn();
	const bool ahead = appData->StudioMode();
	if (!ahead)
		q.WhereKeyIn(std::vector<ibValue>{ ibValue(ibString(ibT("6"))) }).Select(value, ibEmptyString);

	// ⚠ ONE CONNECTION: the table is asked on the read's own (the session's) - a bare ibDatabaseQueryBuilder asked the
	// thread's and held it while the read waited for another (GetConstValue).
	ibDatabaseQueryBuilder dbq(q.GetHolder());
	if (!ahead || dbq.TableExists(GetPhysicalTableName())) {
		// Said, not swallowed: a read that failed answered as a constant nobody wrote, and the pool's refusal
		// (GetConstValue) read as an empty value for a day.
		const auto reportFailure = [this](const ibCoreException& err) {
			ibJournalError(ibT("constant"), ibT("reading %s failed: %s"), GetName(), err.GetErrorDescription());
		};
		try {
			ibReadPageRequest page;
			page.m_count = 1;
			ibDataQueryResult selection = q.Execute(page);

			// The value as it lies. A column nobody wrote holds what it was created holding — a fresh value of this kind,
			// its DEFAULT (structureBatch.cpp), a feature option's initial value among them — so an option that was
			// never switched reads as its author said, the row there or added later.
			if (selection.Next())
				return AdjustValue(selection.GetValue(value));
		}
		catch (const ibDatabaseLayerException& err) {
			// THE STUDIO IS AHEAD OF ITS BASE: one added there and not applied yet has no column in the table the others
			// lie in. Nobody's fault, and it holds what it will be created holding.
			if (!ahead || err.GetDriverErrorCode() != DATABASE_LAYER_FIELD_NOT_IN_RESULTSET)
				reportFailure(err);
		}
		catch (const ibCoreException& err) {
			reportFailure(err);
		}
	}

	// No table, no column, no row: a fresh value of this kind (a constant's type's empty, an option's initial value).
	return CreateValue();
}

bool ibValueRecordDataObjectConstant::TryLock(ibLockMode mode)
{
	if (m_lockHandle != nullptr && m_lockHandle->IsValid()) return true;   // already held

	// Constant is one row globally — namespace IS the key, no per-row
	// sub-identifier. ForNamespace encapsulates the empty-keyFields
	// shape so call sites stay clean.
	auto* lm = ibApplicationInstance::GetLockManager();
	if (lm == nullptr)
		ibBackendLockException::Throw(ibBackendLockException::Kind::NoManager, _("Lock manager not initialised"));
	m_lockHandle = std::make_unique<ibLockHandle>(lm->Acquire({
		ibLockItem::ForNamespace(m_metaObject->GetDocPath(), mode, m_metaObject->GetSynonym())
	}));
	return true;
}

bool ibValueRecordDataObjectConstant::SetConstValue(const ibValue& cValue)
{
	if (appData->StudioMode())
		return true;

	if (!m_metaObject->AccessRight_Write()) {
		ibBackendAccessException::Error(ibString::Format(_("writing constant '%s'"),
			m_metaObject->GetSynonym()));
		return false;
	}

	// The value the object held before the write: a refused write puts it back. A copy — a reference to the member was
	// the member itself, and the "put back" put the written value where it already was.
	const ibValue constValue = m_constValue;

	// Session-bound RAII scope — Acquires the session's conn, scope dtor
	// rolls back any uncommitted TX on early return / exception.
	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!scope || !scope->IsOpen())
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));

	const ibString& tableName = m_metaObject->GetPhysicalTableName();
	// Told afterwards if there is anybody to tell, and hears the write as an object's form does (#770) — see
	// ibFormToNotify (backend_form.h).
	ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });

	// BeforeWrite meets the value being written in `Value`, and what it leaves there is what is written — as an object's
	// handler meets the object as it is about to be written.
	m_constValue = m_metaObject->AdjustValue(cValue);

	// ⭐ THE FORM IS ASKED BEFORE THE TRANSACTION OPENS (#1005), so its BeforeWrite may ask the person — as an object's
	// form is (ibValueRecordDataObjectHierarchyRef::WriteObject). The constant's own follows inside the transaction.
	if (valueForm != nullptr) {
		ibValue cancel = false;
		valueForm->ExecAsEvent(ibT("BeforeWrite"), cancel);
		if (cancel.GetBoolean()) {
			m_constValue = constValue;
			ibBackendException::Error(_("Constant '%s': writing cancelled by the BeforeWrite handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	scope.SafeBeginTransaction();

	// DB row-lock on this constant's singleton row. Concurrent writes to different constants don't
	// conflict (each constant has its own table); concurrent writes to THIS constant serialize on the
	// RECORD_KEY='6' row via the dialect's row-lock clause (FOR UPDATE / WITH LOCK). The L2 door runs
	// it on the session's bound conn — the SAME TX as the scope above — via q(session holder).
	// See docs/private/record-locks.md.
	{
		ibDatabaseQueryBuilder q(ibSession::Current()->Holder());
		ibQueryIR ir(ibProject(
			ibFilter(ibScan(tableName),
				ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("RECORD_KEY")), ibConst(ibValue(ibString(ibT("6")))))),
			{ { ibCol(ibT("RECORD_KEY")), ibEmptyString } }));   // project the TYPED key column, not a bare const (SELECT ? = FB -804); only the row lock matters
		ir.m_lockForUpdate = true;
		ibQueryResult lockRs = q.ExecuteIR(ir);
		while (lockRs.Next()) {}   // drain — only the lock side effect matters
	}

	auto rollback = [&]() {
		m_constValue = constValue;
		scope.SafeRollBackTransaction();
	};

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("BeforeWrite"), cancel);
		if (cancel.GetBoolean()) {
			rollback();
			ibBackendException::Error(_("Constant '%s': writing cancelled by the BeforeWrite handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	if (m_metaObject->FillCheck() && m_constValue.IsEmpty()) {
		const ibString fillError =
			ibString::Format(_("""%s"" is a required field"), m_metaObject->GetSynonym());
		ibValueSystemFunction::Message(fillError, ibStatusMessage::ibStatusMessage_Information);
		rollback();
		return false;
	}

	// UPSERT the singleton row through the L3 write door. RECORD_KEY is the row-key — a RAW
	// primary string column (constant value '6', matched on); the constant metaobject is
	// itself the data attribute (a column). The FB MATCHING / PG ON CONFLICT fork and the
	// manual '?,'-counting are gone — the dialect closes the UPSERT spelling. The door runs on
	// the session holder, so it joins the TX that already holds this row's lock.
	if (!ibDataQueryBuilder()
		.From(m_metaObject->GetQueryable())
		.SetValue(ibBackendColumnRawDB::String(ibT("RECORD_KEY")), ibValue(ibT("6")))   // raw primary -> MATCHING
		.SetValue(m_metaObject->GetValueColumn()->GetQueryColumn(), m_constValue)                        // the value column
		.Upsert()) {
		rollback();
		ibBackendException::Error(_("Constant '%s': failed to store the value"),
			m_metaObject->GetSynonym());
		return false;
	}

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnWrite"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("OnWrite"), cancel);
		if (cancel.GetBoolean()) {
			rollback();
			ibBackendException::Error(_("Constant '%s': writing cancelled by the OnWrite handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	scope.SafeCommitTransaction();

	m_metaObject->OnAfterValueWrite();

	if (valueForm != nullptr) {
		valueForm->NotifyChange(GetValue());
		valueForm->ExecAsEvent(ibT("AfterWrite"));   // the form's alone, once the value is durable (#770)
	}

	return true;
}