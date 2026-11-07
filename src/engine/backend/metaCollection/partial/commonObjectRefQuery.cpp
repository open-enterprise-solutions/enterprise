////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : ibValueRecordDataObjectRef — instance Read / Save /
//	              Delete on the runtime-data side. Routes through
//	              ses_query (session's holder) so writes join the outer
//	              document-save TX. Includes the GenerateNextIdentifier
//	              static utility used by catalogs / documents to allocate
//	              codes through sys_sequence — on a transaction of its own
//	              while the pool has a connection free, else in the writer's.
////////////////////////////////////////////////////////////////////////////

#include "commonObject.h"

#include "backend/appData.h"
#include "backend/metaData.h"   // GetAnyArrayObject — the registers whose records go with an object
#include "backend/system/value/valueType.h"   // AllowValue — may a dimension hold it
#include "backend/session/session.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/connectionHolder.h"   // the numbering counter's own connection
#include "backend/databaseLayer/connectionScope.h"
#include "backend/databaseLayer/databaseErrorCodes.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"   // L2 door — the sequence bump is built here
#include "backend/backend_form.h"
#include "backend/logger/logger.h"

#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/query/dataQueryBuilder.h"      // L3 door — record read / write / delete via the universal entry
#include "backend/query/columnLayout.h"          // the layout tier — a column's physical fields AND their roles

#include "backend/system/systemManager.h"
#include "backend/backend_exception.h"
#include "backend/utils/dataVersion.hpp"
#include "backend/lock/lockManager.h"
#include "backend/lock/lockException.h"   // ibBackendLockException — the version changed under the write
#include "backend/session/sessionException.h"   // ibBackendSessionException — no base open to read or write

bool ibValueRecordDataObjectRef::ReadData()
{
	return ReadData(m_objGuid);
}

bool ibValueRecordDataObjectRef::ReadData(const ibGuid& srcGuid)
{
	if (m_newObject && !srcGuid.isValid())
		return false;
	ibASSERT(m_metaObject);

	// (half-)L3 read: load the row by its OWN key through the universal door.
	// The dialect FIRST/LIMIT fork is closed by L2; the default door pulls the
	// session holder, so this still joins any open document-save TX (the old
	// ses_query path). No TableExists probe — the table is a hard precondition.
	ibDataQueryBuilder readQuery;
	readQuery.From(m_metaObject->GetQueryable()).WhereKey(srcGuid);
	ibReadPageRequest page;
	page.m_count = 1;

	bool succes = false;
	ibDataQueryResult selection = readQuery.Execute(page);
	if (selection.Next()) {
		succes = true;
		//load other attributes
		for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
			if (!m_metaObject->IsDataReference(object->GetAppMetaId()))
				SetObjectValue(object->GetAppMetaId(), selection.GetValue(object->GetQueryColumn()));
		}
		// A section read again is the same section with the rows of the base: whoever shows it goes on showing it. Held
		// before it is read.
		for (const auto object : m_metaObject->GetGenericTableArrayObject()) {
			ibValueTabularSectionDataObjectRef* table = nullptr;
			if (!GetObjectValue(object->GetAppMetaId()).ConvertToValue(table)) {
				table = new ibValueTabularSectionDataObjectRef(this, object);
				SetObjectValue(object->GetAppMetaId(), table);
			}
			if (!table->LoadData(srcGuid)) succes = false;
		}
	}
	// selection's destructor closes the cursor + statement (RAII).

	// Capture DataVersion at Read time — the Write/Delete path's
	// LockAndCheckDataVersion compares this against the row's current
	// version to detect concurrent updates. New objects (no row yet)
	// leave m_loadedDataVersion empty so the check is skipped on first
	// Save. See docs/private/record-locks.md.
	if (succes && !m_newObject)
		CaptureLoadedDataVersion();
	return succes;
}

// Its attributes, its tabular sections and the data version the next write compares with (#946).
bool ibValueRecordDataObjectRef::ReadSource()
{
	if (m_newObject)
		return false;
	if (!ReadData())
		ibBackendRuntimeException::Error(_("%s is no longer in the database"), GetSourceCaption());
	Modify(false);   // the form showing it too
	return true;
}

bool ibValueRecordDataObjectRef::TryLock(ibLockMode mode)
{
	m_lockAsked = true;                       // its write keeps to this lock from now (BeginWriteScope)
	if (m_newObject)            return true;  // no DB row to identify yet
	if (m_lockHandle != nullptr && m_lockHandle->IsValid()) return true;  // already held

	// Default options — wait at driver's normal lock-timeout. Throws
	// ibBackendLockException::LockConflict if another session holds an
	// incompatible lock; the caller decides what a refusal means.
	auto* lm = ibApplicationInstance::GetLockManager();
	if (lm == nullptr)
		ibBackendLockException::Throw(ibBackendLockException::Kind::NoManager, _("Lock manager not initialised"));
	m_lockHandle = std::make_unique<ibLockHandle>(lm->Acquire({
		ibLockItem::ForRef(m_metaObject->GetDocPath(), ibValue(GetSourceReference()), mode, m_metaObject->GetSynonym())
	}));
	return true;
}

bool ibValueRecordDataObjectRef::LockAndCheckDataVersion(bool bump)
{
	const auto dvAttr = m_metaObject != nullptr ? m_metaObject->GetDataVersion() : nullptr;

	// No DataVersion attribute declared on this metaobject (shouldn't
	// happen for mutable-refs — DataVersion is hard-wired in
	// ibValueMetaObjectRecordDataMutableRef — but stay defensive so
	// future metaobject kinds that opt out don't trip an assert).
	if (dvAttr == nullptr)
		return true;

	const ibAppMetaId dvId = dvAttr->GetAppMetaId();

	// Existing rows only — new ones have no DB row to lock and no
	// prior version to compare. The bump still fires below so the
	// freshly-inserted row carries a valid initial stamp.
	if (!m_newObject && !m_loadedDataVersion.IsEmpty()) {
		// Row lock + current-version read in ONE L3 selection: From(record).Where(uuid) with the
		// page FOR-UPDATE flag (the dialect appends its row-lock clause via m_rowLockSuffix). Runs on
		// the session holder — the SAME connection as the open write-scope TX — so the lock is held
		// until commit. The version reads through GetValue(dvAttr), which assembles the attribute
		// from its physical fields. DataVersion is NOT a single column: its SQL field name is the
		// COMPOSITE "<fld>_TYPE,<fld>_S" (type tag + string data), so the former raw
		// GetResultString(that) failed "field not found" — the provider's attribute assembly is the
		// only correct read. (docs/private/record-locks.md)
		ibDataQueryBuilder q;
		q.WithAccessPolicy(nullptr)   // row LOCK + version read is a physical concurrency op, not a user read:
		 .From(m_metaObject->GetQueryable())   // lock the RAW row regardless of RLS visibility (RLS is enforced by
		 .WhereKey(m_objGuid);   // the guarded UPDATE below) - by the row's own identity, the reference
		ibReadPageRequest page;
		page.m_count         = 1;
		page.m_lockForUpdate = true;
		ibDataQueryResult sel = q.Execute(page);

		const bool rowFound = sel.Next();
		const ibString dbVer = rowFound ? sel.GetValue(dvAttr->GetQueryColumn()).GetString() : ibString();

		// Row disappeared between our load and write — somebody else
		// committed a DELETE. Treat as a version conflict for UX
		// consistency: same "reload and retry" recovery path.
		if (!rowFound) {
			ibBackendLockException::VersionChangedThrow(
				m_metaObject->GetSynonym(),
				m_loadedDataVersion,
				ibT("<deleted>"));
		}

		if (dbVer != m_loadedDataVersion) {
			ibBackendLockException::VersionChangedThrow(
				m_metaObject->GetSynonym(),
				m_loadedDataVersion,
				dbVer);
		}
	}

	// Bump for Write paths so SaveData's UPSERT stamps the row with a
	// fresh version. Skipped on Delete (the row is going away). The new
	// stamp goes into the ATTRIBUTE slot only — m_loadedDataVersion is
	// advanced later by CommitWriteScope, once the row is durable. If we
	// advanced the marker here and the Write then rolled back (RLS deny,
	// SaveData failure, BeforeWrite/OnWrite cancel), the DB row would keep
	// its old version while the marker held the new one, so the very next
	// Save would read a mismatch and wrongly demand "reopen the form".
	// The back-to-back script-Write case (obj.Write(); obj.Write();) stays
	// consistent because the first Write's commit syncs the marker before
	// the second Write's check runs.
	//
	// Into the slot, past Modify — the write's own stamp, as Posted is (SetPosted): the
	// object's flag says whether anybody CHANGED it, and SaveData asks exactly that before writing its lines.
	if (bump) {
		const ibString newStamp = ibDataVersion::NewStamp();
		SetObjectValue(dvId, ibValue(newStamp));
	}

	return true;
}

void ibValueRecordDataObjectRef::CaptureLoadedDataVersion()
{
	const auto dvAttr = m_metaObject != nullptr ? m_metaObject->GetDataVersion() : nullptr;
	if (dvAttr == nullptr)
		return;
	m_loadedDataVersion = GetObjectValue(dvAttr->GetAppMetaId()).GetString();
}

//----------------------------------------------------------------------
// Phase A scaffold helpers — pre/post bookkeeping extracted from the
// per-subclass WriteObject / DeleteObject bodies. Lives here next to
// the lock methods (TryLock / LockAndCheckDataVersion)
// they call into — the helpers themselves are lock-orchestration over
// the DB-query primitives, so this is their natural home.
// See commonObject.h ibValueRecordDataObjectRef Begin*/Commit* docs.
//----------------------------------------------------------------------

bool ibValueRecordDataObjectRef::BeginWriteScope(ibConnectionScope& scope)
{
	if (appData->StudioMode())          return false;   // studio skip
	if (!scope || !scope->IsOpen())
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));

	// ⭐ A WATCH MAY NOT WRITE; THE SANDBOX MUST. Eval mode covered both, so a document written from
	// the debugger's sandbox came back with an empty Ref, unposted, and with nothing said — the
	// write scope had simply refused (measured 2026-09-02). The narrower question is the right one:
	// the sandbox writes inside a transaction that is always rolled back.
	if (ibBackendException::IsEvalMode()
		&& !ibBackendException::IsEvalSandbox()) return false;

	if (!m_metaObject->AccessRight_Write()) {
		// Name the object and the right — the user has to know WHAT was refused, not only that
		// something was. Throws; the return is for warning silence.
		ibBackendAccessException::Error(ibString::Format(_("writing '%s'"), m_metaObject->GetSynonym()));
		return false;
	}

	scope.SafeBeginTransaction();
	if (m_lockAsked)
		TryLock();                                         // its own lock: taken, or refused at once
	LockAndCheckDataVersion(/*bump=*/true);                // row lock + version + bump
	return true;
}

bool ibValueRecordDataObjectRef::BeginDeleteScope(ibConnectionScope& scope)
{
	if (appData->StudioMode())          return false;
	if (!scope || !scope->IsOpen())
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Database is not open!"));

	// …and the same for a delete — see the write scope above.
	if (ibBackendException::IsEvalMode()
		&& !ibBackendException::IsEvalSandbox()) return false;

	if (!m_metaObject->AccessRight_Delete()) {
		ibBackendAccessException::Error(ibString::Format(_("deleting '%s'"), m_metaObject->GetSynonym()));
		return false;
	}

	scope.SafeBeginTransaction();
	if (m_lockAsked)
		TryLock();                                         // as the write scope above
	LockAndCheckDataVersion(/*bump=*/false);               // no bump — row going away
	return true;
}

// A write that never became durable leaves the object as it found it - see ibWriteScope (commonObject.h).
ibValueRecordDataObjectRef::ibWriteScope::~ibWriteScope()
{
	if (m_committed)
		return;
	m_object.m_newObject = m_wasNew;          // not in the database after all: the next write INSERTs
	if (!m_hadNumber)
		m_object.ResetUniqueIdentifier();     // a number this write gave it: its sequence step was rolled back
}

void ibValueRecordDataObjectRef::CommitWriteScope(ibConnectionScope& scope, ibWriteScope& objectScope,
                                                   ibBackendValueForm* valueForm,
                                                   bool newObject)
{
	scope.SafeCommitTransaction();
	objectScope.Commit();   // the row is durable: whatever follows, the object stays as written

	// The row is durable — NOW advance the in-memory version marker to the
	// stamp we just committed (LockAndCheckDataVersion wrote it into the
	// DataVersion attribute before SaveData). This is the ONLY place the
	// marker moves forward, so a failed/rolled-back write leaves it matching
	// the unchanged DB row and the next Save retries cleanly instead of
	// demanding a form reopen. See docs/private/record-locks.md.
	CaptureLoadedDataVersion();

	// ⭐ THE REFERENCE THAT READ THE OBJECT READS IT AGAIN (#846). The session keeps one reference per object, so the
	// one that had read the row answered every holder, and every reference made later, with what the row was. Here and
	// not in SaveData: until the commit the write may still be refused (OnWrite, Posting), and a reference asked in
	// between would read the row that never was. The current session's only — another's read under its own rights.
	if (ibValueReferenceDataObject* const live = ibReferenceRegistry::Find(m_metaObject, m_objGuid.GetGuid()))
		live->InvalidateData();
	// …and once more if an outer transaction is rolled back: this commit only counted its level down, and what the
	// reference reads until then the outer one may still take back (ibReferenceTicket).
	if (scope->IsActiveTransaction())
		scope->AddTicket(std::make_shared<ibReferenceTicket>(m_metaObject->GetAppMetaId(), m_objGuid.GetGuid()));

	// Audit AFTER SafeCommitTransaction — the row is durable. If the
	// commit threw, RAII rollback fires and we never get here. Source
	// "record" is universal (Catalog / Document / ChartOf* all route
	// through this scaffold); ref_guid + ref_meta_id let the viewer
	// drill back to the actual object that was written.
	if (ibLog && ibLog->IsEnabled(ibLogLevel::Audit)) {
		const ibString refGuid = m_reference_impl
			? ibGuid(m_reference_impl->m_guid).str()
			: ibString();
		const ibAppMetaId refMetaId = m_metaObject != nullptr
			? m_metaObject->GetAppMetaId()   // type from the metaObject, not the key bytes
			: ibAppMetaId();
		ibLog->Audit(ibT("record"),
		             newObject ? ibT("created") : ibT("saved"),
		             GetSourceCaption(),
		             refGuid,
		             refMetaId);
	}

	if (valueForm != nullptr) {
		if (newObject) valueForm->NotifyCreate(GetSourceReference());
		else           valueForm->NotifyChange(GetSourceReference());
	}
	m_objModified = false;

	// ⭐ AND THE FORM THAT SHOWS IT HEARS IT WAS WRITTEN (#770): AfterWrite, once the row is durable and the form told.
	// The form's alone — the object has no event after its write, and does not know of this one.
	if (valueForm != nullptr)
		valueForm->ExecAsEvent(ibT("AfterWrite"));
}

void ibValueRecordDataObjectRef::CommitDeleteScope(ibConnectionScope& scope,
                                                    ibBackendValueForm* valueForm)
{
	scope.SafeCommitTransaction();

	// …and one that read it does not go on presenting a row that is gone, nor one an outer transaction gives back
	// (CommitWriteScope).
	if (ibValueReferenceDataObject* const live = ibReferenceRegistry::Find(m_metaObject, m_objGuid.GetGuid()))
		live->InvalidateData();
	if (scope->IsActiveTransaction())
		scope->AddTicket(std::make_shared<ibReferenceTicket>(m_metaObject->GetAppMetaId(), m_objGuid.GetGuid()));

	if (ibLog && ibLog->IsEnabled(ibLogLevel::Audit)) {
		const ibString refGuid = m_reference_impl
			? ibGuid(m_reference_impl->m_guid).str()
			: ibString();
		const ibAppMetaId refMetaId = m_metaObject != nullptr
			? m_metaObject->GetAppMetaId()   // type from the metaObject, not the key bytes
			: ibAppMetaId();
		ibLog->Audit(ibT("record"), ibT("deleted"),
		             GetSourceCaption(), refGuid, refMetaId);
	}

	if (valueForm != nullptr)
		valueForm->NotifyDelete(GetSourceReference());
}

bool ibValueRecordDataObjectRef::SaveData()
{
	// ⭐ A LOAD IS WRITTEN AS IT IS GIVEN (DataExchange.Load, #352): no field of it is checked, nor a line of its
	// sections — the data is another base's, and whether it is complete is the loader's to say.
	const bool load = IsDataExchange();
	//check fill attributes
	bool fillCheck = true;
	ibString unfilled;   // the fields that refused, by name — carried up, not only whispered
	ibASSERT(m_metaObject);
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (load || !object->FillCheck()) continue;
		// A REQUIREMENT ONLY BINDS WHERE THE FIELD APPLIES. An attribute declared for items alone
		// (a characteristic's Type) is not part of a FOLDER, so demanding it there would make
		// folders unsavable over a field their form never shows.
		if (!ibItemModeFits(object->GetItemMode(), GetObjectMode())) continue;
		if (GetObjectValue(object->GetAppMetaId()).IsEmpty()) {
			ibString fillError =
				ibString::Format(_("""%s"" is a required field"), object->GetSynonym());
			ibValueSystemFunction::Message(fillError, ibStatusMessage::ibStatusMessage_Information);
			if (!unfilled.IsEmpty()) unfilled << ibT(", ");
			unfilled << object->GetSynonym();
			fillCheck = false;
		}
	}

	// THE REFUSAL NAMES ITS FIELDS. The per-field line above goes to the message pane, which is
	// collapsed by default — so the user was left with "failed to save the object data", a sentence
	// that says something went wrong and nothing about what to do. Raising here puts the names in
	// the dialog the user is already looking at.
	if (!fillCheck) {
		ibBackendException::Error(_("%s: required fields are not filled: %s"),
			GetSourceCaption(), unfilled);
		return false;
	}

	m_objGuid = ibGuid(m_reference_impl->m_guid);

	// WRITE the main row through the L3 door — BY COLUMN, no statement, no positions visible
	// here: From(meta) + SetValue(col, value)* + Insert()/Update(). uuid is the row-key — a RAW primary
	// string column (the guid bound straight, no translation); the attributes are metadata
	// columns. The provider decomposes each attribute into its physical columns and binds into
	// a hidden L2 statement; the per-DBMS UPSERT spelling is closed by the dialect template;
	// the match key is the queryable's row-key (uuid). The write goes through the session
	// holder, so it joins the outer document-save TX.
	// ⭐ NO SEPARATE ROW-KEY VALUE. The row used to be given its guid twice - once into a row-key
	// column and once into its own reference cell below - and the two were the same sixteen bytes.
	// The reference is the identity now, so it is written once, and the UPSERT matches on it (the
	// primary key the queryable vends).
	ibDataQueryBuilder writer;
	writer.From(m_metaObject->GetQueryable());
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		ibValue value;
		if (m_metaObject->IsDataReference(object->GetAppMetaId())) {
			// The row's OWN reference, written in the SAME binary form (_RTRef = clsid +
			// _RRRef = the pure guid) as any reference TO this row. That byte-identity is
			// what makes a dot-walk JOIN equate source.fldX_RRRef = target.<selfref>_RRRef.
			// OnDemand: only the identity bytes are wanted here, not materialised members.
			value = ibValue(ibValueReferenceDataObject::Create(m_metaObject, m_objGuid, ibReferenceLoad::OnDemand));
		}
		else if (!ibItemModeFits(object->GetItemMode(), GetObjectMode())) {
			// ⭐ A FIELD THAT IS NOT THIS KIND'S STILL HAS A COLUMN IN ITS ROW, and the column takes no NULL: the
			// fields no write leaves NULL are NOT NULL (queryColumn.cpp). An item's attribute on a folder is held as
			// TYPE_NULL - "not asked of this kind" (PrepareEmptyObject) - and written so it was refused (Firebird:
			// a validation error on the column, 2026-11-19, every catalog folder of the demo base). The row holds what
			// the column holds for a fresh one, as DeleteData below clears a parent.
			value = object->CreateValue();
		}
		else {
			value = GetObjectValue(object->GetAppMetaId());
		}
		writer.SetValue(object->GetQueryColumn(), value);
	}
	// The object already knows the event: a NEW object is a CREATE — plain INSERT; an EXISTING object is a
	// REWRITE — a guarded UPDATE (WHERE key AND the folded RLS predicate), so a write Restrict actually bites
	// (a plain UPSERT has no WHERE and would ignore the folded predicate). new=true -> Insert, new=false ->
	// Update; creation and write stay separate events, and the rewrite enforces the row filter.
	// ⭐ A REWRITE HOLDS ITS ROW until the transaction ends (docs/private/record-locks.md, stage 14) — a `LOCK … WHERE
	// Ref = &R` of it held elsewhere is waited out, as a LOCK waits. Its own lock, when asked, was taken in the scope
	// (TryLock): the same holder, so this one adds nothing. How it is held is the provider's.
	if (!m_newObject)
		writer.WithLock(ibLockMode::Exclusive);
	bool hasError = m_newObject ? !writer.Insert() : !writer.Update();

	// ⭐ TABLE PARTS — WRITTEN WHEN THE OBJECT CHANGED. A part is the object: every verb that changes a line marks
	// the object modified (the section's Ref verbs), so an object neither new nor changed holds the lines it was
	// read with, and writing them would delete and insert the same rows — a payroll document's 72 234 lines on
	// every posting (MEASURED 2026-09-14). Under an evaluation the verbs mark nothing (a watch changes nothing),
	// so a sandbox's write keeps writing them all.
	if (!hasError && (m_newObject || m_objModified || ibBackendException::IsEvalMode())) {
		for (const auto object : m_metaObject->GetGenericTableArrayObject()) {
			ibValueTabularSectionDataObjectBase* tabularSection = nullptr;
			if (GetObjectValue(object->GetAppMetaId()).ConvertToValue(tabularSection)) {
				if (!tabularSection->SaveData()) {
					hasError = true;
					break;
				}
			}
			else if (GetObjectValue(object->GetAppMetaId()).GetType() != TYPE_NULL) {
				hasError = true;
				break;
			}
		}
	}

	if (!hasError) {
		m_newObject = false;
	}

	return !hasError;
}

bool ibValueRecordDataObjectRef::DeleteData()
{
	if (m_newObject)
		return true;
	//table parts
	for (const auto object : m_metaObject->GetTableArrayObject()) {
		ibValueTabularSectionDataObjectBase* tabularSection = nullptr;
		if (GetObjectValue(object->GetAppMetaId()).ConvertToValue(tabularSection)) {
			if (!tabularSection->DeleteData())
				return false;
		}
		else if (GetObjectValue(object->GetAppMetaId()).GetType() != TYPE_NULL)
			return false;

	}
	// A CHILD DOES NOT OUTLIVE ITS PARENT STILL POINTING AT IT.
	//
	// Deleting a folder used to delete exactly one row, so every child kept a reference to a guid that
	// no longer exists. The value itself is honest about that — an unresolved reference reads back as
	// "Not found <type:guid>" (ibValueReferenceDataObject::GetString) — but the LIST cannot place such a
	// row anywhere: the root asks for a parent that is the empty reference (the zero key), and a folder asks for
	// its own key, and this one is neither. The row exists, is counted, and is visible nowhere.
	//
	// The moment a reference BECOMES broken is the only moment it is known for certain, and we are
	// already inside the delete's transaction. So the children are re-parented to nothing right here —
	// one UPDATE against the table's own parent column. Nothing has to test for existence on the read
	// side afterwards, which is the cost the alternative (a correlated NOT EXISTS in every list query)
	// would put on every row of every page forever.
	//
	// Only the OWN hierarchy is cleared — the parent column of this very table. References to this
	// object from ELSEWHERE are a different question (referential integrity), and answering it here
	// would be answering it in the dark.
	// A flat list has no parent column to clear (FillArrayObjectByPredefinedAttribute).
	ibValueMetaObjectRecordDataHierarchyMutableRef* hierarchy = nullptr;
	if (m_metaObject->ConvertToValue(hierarchy) && hierarchy != nullptr && hierarchy->HasParentLink()) {
		if (const ibValueMetaObjectAttributePredefined* parent = hierarchy->GetDataParent()) {
			ibDataQueryBuilder()
				.From(m_metaObject->GetQueryable())
				.Where(parent->GetQueryColumn(), ibValue(ibValueReferenceDataObject::Create(m_metaObject, m_objGuid, ibReferenceLoad::OnDemand)))
				.SetValue(parent->GetQueryColumn(), parent->CreateValue())
				.Update();
		}
	}

	// ⭐ THE RECORDS IT LEADS GO WITH IT (Max, 2026-12-28): they are about this object, and without it they would point at nothing. In this
	// transaction, by one DELETE as a record set clears its rows; the register's own tables follow by its trigger.
	const ibValue reference = ibValueReferenceDataObject::Create(m_metaObject, m_objGuid, ibReferenceLoad::OnDemand);
	for (const ibValueMetaObjectRegisterData* const object : m_metaObject->GetMetaData()->GetAnyArrayObject<ibValueMetaObjectRegisterData>()) {
		for (const ibValueMetaObjectAttributeBase* const attribute : object->GetLeadingAttributeArrayObject()) {
			if (!ibValueTypeDescription::AllowValue(attribute->GetTypeDesc(), reference.GetClassType(), object->GetMetaData()))
				continue;
			if (!ibDataQueryBuilder().From(object->GetQueryable()).WithLock(ibLockMode::Exclusive).Where(attribute->GetQueryColumn(), reference).Delete())
				ibBackendException::Error(_("Register '%s': failed to clear the stored records"), object->GetSynonym());
		}
	}

	// Delete the main row through the L3 door — WHERE uuid = <guid>, no statement / L2 visible.
	// Best-effort like the prior path (it ignored the result).
	ibDataQueryBuilder()
		.From(m_metaObject->GetQueryable())
		.WhereKey(m_objGuid)
		.WithLock(ibLockMode::Exclusive)   // the row it deletes held, as a rewrite holds it
		.Delete();
	return true;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////

bool ibValueRecordDataObjectRef::IsSetUniqueIdentifier() const
{
	const auto object = m_metaObject->GetAttributeForCode();
	if (object != nullptr)
		return !GetObjectValue(object->GetAppMetaId()).IsEmpty();
	return false;
}

bool ibValueRecordDataObjectRef::GenerateUniqueIdentifier(const ibString& strPrefix)
{
	const auto object = m_metaObject->GetAttributeForCode();
	if (object != nullptr && !IsSetUniqueIdentifier()) {
		SetObjectValue(object->GetAppMetaId(), GenerateNextIdentifier(object, strPrefix));
		return true;
	}
	return false;
}

bool ibValueRecordDataObjectRef::ResetUniqueIdentifier()
{
	const auto object = m_metaObject->GetAttributeForCode();
	if (object != nullptr && IsSetUniqueIdentifier()) {
		SetObjectValue(object->GetAppMetaId(), object->CreateValue());
		return true;
	}
	return false;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////

bool ibValueRecordDataObjectHierarchyRef::ReadData()
{
	if (ibValueRecordDataObjectRef::ReadData()) {
		const ibValueMetaObjectRecordDataHierarchyMutableRef* metaFolder = GetMetaObject();
		ibASSERT(metaFolder);
		// Without folders there is no IsFolder to read (FillArrayObjectByPredefinedAttribute), and every record is an item.
		ibValue isFolder;
		if (metaFolder->HasFolders())
			ibValueRecordDataObjectHierarchyRef::GetValueByMetaId(metaFolder->GetDataIsFolder()->GetAppMetaId(), isFolder);
		if (isFolder.GetBoolean())
			m_objMode = ibObjectMode::OBJECT_FOLDER;
		else
			m_objMode = ibObjectMode::OBJECT_ITEM;
		m_sourceExplorer->Clear();   // a folder is described otherwise than an item — built anew on the next read
		return true;
	}
	return false;
}

bool ibValueRecordDataObjectHierarchyRef::ReadData(const ibGuid& srcGuid)
{
	if (ibValueRecordDataObjectRef::ReadData(srcGuid)) {
		const ibValueMetaObjectRecordDataHierarchyMutableRef* metaFolder = GetMetaObject();
		ibASSERT(metaFolder);
		ibValue isFolder;   // …the same question as above
		if (metaFolder->HasFolders())
			ibValueRecordDataObjectHierarchyRef::GetValueByMetaId(metaFolder->GetDataIsFolder()->GetAppMetaId(), isFolder);
		if (isFolder.GetBoolean())
			m_objMode = ibObjectMode::OBJECT_FOLDER;
		else
			m_objMode = ibObjectMode::OBJECT_ITEM;
		m_sourceExplorer->Clear();   // …and so described anew
		return true;
	}
	return false;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////

void ibValueRecordDataObjectRef::SetDeletionMark(bool deletionMark)
{
	if (m_newObject)
		return;

	if (m_metaObject != nullptr) {
		ibValueMetaObjectAttributePredefined* attributeDeletionMark = m_metaObject->GetDataDeletionMark();
		ibASSERT(attributeDeletionMark);
		ibValueRecordDataObjectRef::SetValueByMetaId(attributeDeletionMark->GetAppMetaId(), deletionMark);
	}

	SaveModify();
}


//**********************************************************************************************************
//*                                          Code generator												   *
//**********************************************************************************************************

namespace {

// THE SERIES, AS QUESTIONS — the rows a key spans and what is asked of them: the counter row's identity, the
// highest number the tables hold, whether one of them already holds a number. One place, so allocating a number
// and holding the series for a typed one ask the same rows of the same tables.
class ibNumberSeriesQuery {
public:
	using Key = ibValueRecordDataObjectRef::ibNumberSeriesKey;
	using Member = ibValueRecordDataObjectRef::ibNumberSeriesMember;

	ibNumberSeriesQuery(ibDatabaseQueryBuilder& q, const Key& key, const ibValueMetaObjectRecordDataRef* metaObject,
		const ibValueMetaObjectAttributeBase* attribute, const ibString& prefix)
		: m_q(q), m_key(key), m_prefix(prefix),
		  m_path(key.m_seriesPath.IsEmpty() ? metaObject->GetDocPath() : key.m_seriesPath),
		  m_isNumber(attribute->ContainType(ibValueTypes::TYPE_NUMBER))
	{
		// The counter's column is asked of each table's layout by its ROLE (CounterField): GetSQLFieldName() returns
		// the composite "<fld>_TYPE,<fld>_<X>" shape SaveData uses, and spelling the suffix here made this a second
		// writer of the lettering. A table whose number has neither slot has nothing to look at, and is left out.
		m_isString = !m_isNumber && attribute->ContainType(ibValueTypes::TYPE_STRING);
		if (key.m_members.empty())
			m_members.push_back({ metaObject->GetPhysicalTableName(), ibValueRecordDataObjectRef::CounterField(attribute), key.m_dateField });
		else
			m_members = key.m_members;
		std::erase_if(m_members, [](const Member& member) { return member.m_numberField.IsEmpty(); });
	}

	// The sequence row's identity, shared by every arm.
	ibQueryExprPtr KeyPredicate() const {
		return ibBinOp(ibQueryBinOp::And,
			ibBinOp(ibQueryBinOp::And,
				ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("interval")),  ibConst(ibValue(m_key.m_interval))),
				ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("meta_guid")), ibConst(ibValue(m_path)))),
			ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("prefix")),    ibConst(ibValue(m_prefix))));
	}

	// The highest counter the tables hold in this series — the start of a counter row that is not there yet, so
	// the first INSERT does not collide with imported or migrated records. 0 when they hold none.
	ibNumber ScanMax() const {
		ibNumber maxFound = 0;
		for (const Member& member : m_members) {
			// SELECT MAX(<field>) FROM <series rows>. Aggregate with no group keys = one row.
			ibQueryIR ir;
			ir.m_root = ibAggregate(Rows(member),
				{ { ibFunc(ibT("MAX"), { ibCol(member.m_numberField) }), ibT("maxValue") } }, {});
			ibQueryResult rs = m_q.ExecuteIR(ir);
			if (!rs.Next())
				continue;
			const ibValue maxValue = rs.GetValue(1);
			if (maxValue.IsNull())
				continue;    // an empty table
			ibNumber found = 0;
			if (m_isNumber)
				found = maxValue.GetNumber();
			else {
				const ibString maxCode = maxValue.GetString();
				if (maxCode.length() > m_prefix.length()) {
					long parsed = 0;
					maxCode.Mid(m_prefix.length()).ToLong(&parsed);
					if (parsed > 0) found = parsed;
				}
			}
			if (found > maxFound)
				maxFound = found;
		}
		return maxFound;
	}

	// Does a row of the series — in any of its tables — already hold `code`?
	bool Taken(const ibValue& code) const {
		for (const Member& member : m_members) {
			ibQueryIR ir;
			ir.m_root = ibAggregate(
				ibFilter(Rows(member), ibBinOp(ibQueryBinOp::Eq, ibCol(member.m_numberField), ibConst(code))),
				{ { ibFunc(ibT("COUNT"), { ibCol(member.m_numberField) }), ibT("taken") } }, {});
			ibQueryResult rs = m_q.ExecuteIR(ir);
			if (rs.Next() && rs.GetValue(1).GetInteger() > 0)
				return true;
		}
		return false;
	}

	// The counter row, made at `number` — through the counter's builder, which is not the one the rows are read
	// with. False when a racing session made it first: the constraint violation arrives as an exception (L1
	// signals failure by throwing), and the caller's next UPDATE finds that row.
	bool Insert(ibDatabaseQueryBuilder& counter, const ibNumber& number) const {
		try {
			// Asking for the count rather than comparing against DATABASE_LAYER_QUERY_RESULT_ERROR: that
			// constant is 0, which is a row count, not a failure — see databaseErrorCodes.h.
			return counter.Execute(ibInsert(sequence_table, {
					{ ibT("interval"),  ibConst(ibValue(m_key.m_interval)) },
					{ ibT("meta_guid"), ibConst(ibValue(m_path)) },
					{ ibT("prefix"),    ibConst(ibValue(m_prefix)) },
					{ ibT("number"),    ibConst(ibValue(number)) },
				})) >= 1;
		}
		catch (const ibCoreException&) {
			return false;
		}
	}

private:

	// The rows of THIS series in one table: the string arm narrows to the prefix, a periodic series to the
	// period of the document's date.
	ibQueryRelPtr Rows(const Member& member) const {
		ibQueryRelPtr source = ibScan(member.m_table);
		if (m_isString)
			source = ibFilter(std::move(source),
				ibBinOp(ibQueryBinOp::Like, ibCol(member.m_numberField), ibConst(ibValue(m_prefix + ibT("%")))));
		if (!member.m_dateField.IsEmpty()) {
			source = ibFilter(std::move(source),
				ibBinOp(ibQueryBinOp::And,
					ibBinOp(ibQueryBinOp::Ge, ibCol(member.m_dateField), ibConst(ibValue(ibDateTime(m_key.m_from)))),
					ibBinOp(ibQueryBinOp::Lt, ibCol(member.m_dateField), ibConst(ibValue(ibDateTime(m_key.m_to))))));
		}
		return source;
	}

	ibDatabaseQueryBuilder& m_q;
	const Key m_key;   // a copy: the key is made for the call (NumberSeriesKey()), and outlives nothing
	const ibString m_prefix;
	const ibString m_path;
	const bool m_isNumber;
	bool m_isString = false;
	std::vector<Member> m_members;
};

}

ibValue ibValueRecordDataObjectRef::GenerateNextIdentifier(ibValueMetaObjectAttributeBase* attribute, const ibString& strPrefix)
{
	ibASSERT(attribute);

	// ⭐⭐ THE COUNTER ON A CONNECTION OF ITS OWN, IN A TRANSACTION OF ITS OWN — committed the moment the number is
	// taken. It was bumped in the writing transaction and held to its end, so every writer of one document type stood
	// behind the one before it: ~28 documents a second for the whole base, whatever the number of users (2026-11-16,
	// load-million-rows.md § 5). The price is the one a counter of its own has everywhere: a write rolled back leaves
	// its number unused. The ROWS of the series are still read where the write is (q, the session's connection and
	// transaction) — a number this very transaction has written is seen.
	//
	// Which engines this works on is no longer a driver list here: the atomicity rests on
	// RETURNING, so the dialect that owns the clause owns the answer (m_returningClause).
	// That admits SQLite as well now, and gives ODBC one honest error from the
	// renderer instead of a hardcoded name check that drifts from the dialects.
	//
	// ⚠ …WHEN THE POOL HAS ONE FREE AT ONCE. The writer holds its connection while it asks for the counter's, so
	// writers that have taken every connection of the pool would each wait for a second one only another of them can
	// give back — half a minute, then a refused write (a pool of one met it at once, the tests', 2026-11-17). A counter
	// that cannot have its own connection now counts in the writer's transaction, as it did before: one writer of
	// the type at a time again, but only while the pool is full.
	constexpr std::chrono::milliseconds kCounterWait{ 1 };   // what is free now; zero would be the pool's half-minute
	ibDatabaseQueryBuilder q;
	ibSingleConnectionHolder own;
	bool apart = false;
	try {
		apart = own.EnsureConnection(kCounterWait) != nullptr;
	}
	catch (const ibCoreException&) { /* the pool is full — counted in the writer's transaction */ }
	ibDatabaseQueryBuilder counter = apart ? ibDatabaseQueryBuilder(&own) : ibDatabaseQueryBuilder();

	// The series. A catalog, and a document that is not periodic, stay on 20000101 — the bucket
	// every number allocated before periodicity was a setting already lives in. A periodic document
	// names the period of its date, and the bootstrap scan below stays inside that period: the
	// first number of a new year must not continue the previous year's max. A document that numbers
	// from a numerator names the numerator's row and every table of its documents.
	const ibNumberSeriesQuery series(q, NumberSeriesKey(), m_metaObject, attribute, strPrefix);

	// The value the attribute stores for counter `n` — spelled by the metaobject, as a predefined item's code is.
	const auto codeOf = [&](const ibNumber& n) -> ibValue {
		return m_metaObject->GenerateIdentifier(n, strPrefix);
	};

	// Two attempts:
	//   1) UPDATE … RETURNING — the row exists → done.
	//   2) Bootstrap-scan + INSERT. The INSERT may PK-conflict if another session
	//      inserted first; the next iteration's UPDATE arm then succeeds with that
	//      session's value + 1.
	ibNumber resultCode = 1;
	bool gotCode = false;
	bool counted = false;   // the row was there, and the number is the counter's
	if (apart)
		counter.BeginTransaction();
	for (int attempt = 0; attempt < 2 && !gotCode; ++attempt) {
		// UPDATE … SET number = number + 1 … RETURNING number. One statement, so the row is
		// locked, incremented and read in a single shot — concurrent sessions (including
		// cross-machine) sequentialise through the DB row lock, with no window between a
		// SELECT and a write for anyone to slip into.
		{
			ibQueryResult rs = counter.ExecuteReturning(
				ibReturning(
					ibUpdate(sequence_table,
						{ { ibT("number"), ibBinOp(ibQueryBinOp::Add, ibCol(ibT("number")), ibConst(ibValue(1))) } },
						series.KeyPredicate()),
					{ ibT("number") }));

			if (rs.Next()) {
				const ibValue number = rs.GetValue(1);
				if (!number.IsNull()) {
					resultCode = number.GetNumber();
					gotCode = true;
					counted = true;
				}
			}
		}
		if (gotCode) break;

		// No row yet — bootstrap from the data tables and INSERT. A racing session may have
		// inserted first, in which case this conflicts on the PK and the next iteration's
		// UPDATE arm succeeds with that session's value + 1.
		const ibNumber candidate = series.ScanMax() + 1;
		if (series.Insert(counter, candidate)) {
			resultCode = candidate;
			gotCode = true;
		}
		else if (apart) {
			// A racing session made the row first. Retried in a transaction begun again: on PostgreSQL a statement
			// refused ends the one it was in. (The writer's transaction is the writer's.)
			counter.RollBack();
			counter.BeginTransaction();
		}
	}

	if (!gotCode) {
		if (apart)
			counter.RollBack();
		return attribute->CreateValue();
	}

	// ⭐ A COUNTER BEHIND ITS OWN SERIES. The row is where the series stood when it was last counted, and
	// the rows moved on without it: the document went periodic and back — the year's buckets numbered the
	// same rows — or rows came in by import, or a document joined a numerator with numbers of its own. The
	// number it hands out is then one a row already has. The counter is set to where the rows are, once,
	// and the series goes on from there; the UPDATE above holds the row, so a concurrent writer waits for
	// this one.
	if (counted && series.Taken(codeOf(resultCode))) {
		resultCode = series.ScanMax() + 1;
		counter.Execute(ibUpdate(sequence_table,
			{ { ibT("number"), ibConst(ibValue(resultCode)) } },
			series.KeyPredicate()));
	}

	if (apart)
		counter.Commit();
	return codeOf(resultCode);
}

void ibValueRecordDataObjectRef::LockNumberSeries(const ibNumberSeriesKey& key)
{
	const ibValueMetaObjectAttributeBase* attribute = m_metaObject->GetAttributeForCode();
	if (attribute == nullptr)
		return;

	ibDatabaseQueryBuilder q;
	const ibNumberSeriesQuery series(q, key, m_metaObject, attribute, ibEmptyString);

	// UPDATE … SET number = number: the row is held until the write commits, and its number does not move.
	const auto hold = [&]() {
		return q.Execute(ibUpdate(sequence_table,
			{ { ibT("number"), ibCol(ibT("number")) } },
			series.KeyPredicate())) >= 1;
	};
	if (hold())
		return;
	// No row yet: made where the tables stand — the next allocation goes on from there — and then held.
	series.Insert(q, series.ScanMax());   // in the writer's transaction: it is the one that holds the row
	hold();
}

ibString ibValueRecordDataObjectRef::CounterField(const ibValueMetaObjectAttributeBase* attribute)
{
	if (attribute == nullptr || attribute->GetQueryColumn() == nullptr)
		return ibEmptyString;
	const bool isNumber = attribute->ContainType(ibValueTypes::TYPE_NUMBER);
	const bool isString = !isNumber && attribute->ContainType(ibValueTypes::TYPE_STRING);
	if (!isNumber && !isString)
		return ibEmptyString;
	const ibColumnRole role = isNumber ? ibColumnRole::Number : ibColumnRole::String;
	for (const ibColumnSlot& slot : DescribeColumnLayout(*attribute->GetQueryColumn()))
		if (slot.m_role == role)
			return slot.m_name;
	return ibEmptyString;
}

ibString ibValueRecordDataObjectRef::DateField(const ibValueMetaObjectAttributeBase* attribute)
{
	if (attribute == nullptr || attribute->GetQueryColumn() == nullptr)
		return ibEmptyString;
	for (const ibColumnSlot& slot : DescribeColumnLayout(*attribute->GetQueryColumn()))
		if (slot.m_role == ibColumnRole::Date)
			return slot.m_name;
	return ibEmptyString;
}
