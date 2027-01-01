////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : metaobject
////////////////////////////////////////////////////////////////////////////

#include "metaObject.h"
#include "backend/appData.h"
#include "backend/metadataApplication.h"   // ibMetaDataApplicationBase::GetRestructureInfo (the static ledger accessor)

#include "backend/metaData.h"
#include "backend/session/session.h"       // IsAccessTrusted — the trusted window lets every right through
#include "core/serialize/dataBuilder.h"    // ibDataValue — a property compared as it is written
#include "core/diagnostics/debugTrace.h"   // ibDebugTraceEnabled — per-object id tracing is opt-in
#include "backend/databaseLayer/databaseErrorCodes.h"

// Restructure-ledger facade — one call onto the active application's ledger (the static accessor).
void ibValueMetaObject::RestructureInfo   (const ibString& message) { ibMetaDataApplicationBase::GetRestructureInfo().AppendInfo(message);    }
void ibValueMetaObject::RestructureWarning(const ibString& message) { ibMetaDataApplicationBase::GetRestructureInfo().AppendWarning(message); }
void ibValueMetaObject::RestructureError  (const ibString& message) { ibMetaDataApplicationBase::GetRestructureInfo().AppendError(message);   }

//*****************************************************************************************
//*                                  MetaObject                                           *
//*****************************************************************************************

void ibValueMetaObject::ResetGuid()
{
	m_metaGuid = ibNewUniqueGuid;
}

void ibValueMetaObject::ResetId()
{
	if (m_metaData != nullptr) {
		m_metaId = m_metaData->GenerateNewId();
	}
}

ibAppMetaId ibValueMetaObject::GetAppMetaId() const
{
	return ibAppMetaId(m_metaData != nullptr ? m_metaData->GetPackageId() : 0, m_metaId);
}

/////////////////////////////////////////////////////////////////////////////////////////

bool ibValueMetaObject::BuildNewName()
{
	// Both halves are the metadata's: GetNewName hands the name back while nobody else carries it (the
	// bare name is its first candidate) and the next free one otherwise; RenameMetaObject takes it.
	ibNameRequest request;
	request.m_clsid = GetClassType();
	request.m_prefix = GetName();
	request.m_forConstructor = true;
	request.m_metaId = GetMetaId();   // already under GetParent() by now, and its own entry is no collision
	const ibString newName = m_metaData->GetNewName(GetParent(), request);
	if (newName == GetName())
		return true;
	m_metaData->RenameMetaObject(this, newName);
	return false;
}

/////////////////////////////////////////////////////////////////////////////////////////

ibValueMetaObject::ibValueMetaObject(const ibString& strName, const ibString& synonym, const ibString& comment) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true),
m_metaFlags(metaDefaultFlag), m_metaId(0), m_metaData(nullptr)
{
	m_members.Bind(this, &ibValueMetaObject::FillMembers);
	m_propertyName->SetValue(strName);
	m_propertySynonym->SetValue(synonym);
	m_propertyComment->SetValue(comment);
}

ibValueMetaObject::~ibValueMetaObject()
{
	// Children are released by the ibPropertyObjectHelper base destructor (owning
	// handles cascade down the subtree). The delete event (OnDeleteMetaObject) is
	// a separate, preceding step.
}

// (CreateMetaTable / UpdateMetaTable / DeleteMetaTable + CreateAndUpdateTableDB removed: structure DDL
//  is now the application-save differ's job — a metaobject DECLARES its tables AND their seed rows via
//  ContributeTables; ibStructureBuilder snapshots + diffs both structure and data. query/provider/database/structure/schemaSnapshot.h.)

bool ibValueMetaObject::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	GenerateGuid();
	ibASSERT(metaData);
	m_metaId = metaData->GenerateNewId();
	m_metaData = metaData;

	// WHO got which number, and under whom. The owner is the half that identifies a slot: six
	// analytics slots and a dimension are indistinguishable by class alone, and it is precisely a
	// slot and a dimension that were seen holding the same id.
	// ⚠ OFF UNLESS ASKED FOR (`OES_TRACE_METAIDS=1`). This fires for EVERY object of every
	// application load — two hundred lines before the first window appears — and a journal whose
	// first half is a list of things that always happen is a journal whose second half nobody
	// reaches. The counter it exists for is still one variable away when it is needed.
	static const bool s_traceIds = ibDebugTraceEnabled("OES_TRACE_METAIDS");
	if (s_traceIds)
		ibJournalInfo(ibT("metadata"), ibT("id %i -> %s"), GetMetaId(), GetClassName());
	return true;
}

bool ibValueMetaObject::OnLoadMetaObject(ibMetaData* metaData)
{
	m_metaData = metaData;
	return true;
}

bool ibValueMetaObject::OnDeleteMetaObject()
{
	return true;
}

bool ibValueMetaObject::OnAfterCloseMetaObject()
{
	// 🛑 THE EDITORS ARE NOT CLOSED HERE ANY MORE, and they never needed to be. This hook runs on
	// two roads, and BOTH of them already say so: a deleted object broadcasts `Removed` one call
	// earlier (ibMetaData::RemoveMetaObject) and a watcher shuts what it was showing of it; a whole
	// container being let go broadcasts `Closed` before the teardown starts. Closing per NODE was a
	// third road to the same state — it ran once for every object in an application on the way out,
	// to do what one signal does once.
	return true;
}

#pragma region interface_h
void ibValueMetaObject::DoSetInterface(const ibAppMetaId& id, const bool& val)
{
	m_metaData->Modify(true);
}
#pragma endregion
#pragma region feature_option_h
void ibValueMetaObject::DoSetFeatureOption(const ibAppMetaId& id, const bool& val)
{
	m_metaData->Modify(true);
}
#pragma endregion
#pragma region role_h 
void ibValueMetaObject::DoSetRight(const ibRole* role, const bool& val)
{
	m_metaData->Modify(true);
}
#pragma endregion

bool ibValueMetaObject::IsFullAccess() const
{
	if (appData == nullptr || appData->StudioMode())
		return true;   // (…and where no application runs there is nobody to keep out)

	// The trusted window — a privileged module's call, a role handler, the session parameters' handler —
	// checks no right, as it applies no RLS (ibAccessTrustScope). The script's AccessRight and IsInRole do
	// not ask here, so inside the window they still answer what the user may.
	if (ibSession::IsCurrentAccessTrusted())
		return true;

	return m_metaData->IsFullAccess();
}

ibRoleUserInfo ibValueMetaObject::GetUserRoleInfo() const
{
	// Each role arrives carrying WHAT IT IS — the id and how to combine it, stamped once when the
	// session compiled its root. Nothing to look up here.
	ibRoleUserInfo roleInfo;
	for (const auto& role : appData->GetUserRoleArray())
		roleInfo.m_arrayRole.emplace_back(role.m_miRoleId, role.m_mode);
	return roleInfo;
}

bool ibValueMetaObject::Init()
{
	// always false
	return false;
}

bool ibValueMetaObject::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return false;

	ibValueMetaObject* parent = nullptr;
	if (paParams[0]->ConvertToValue(parent)) {
		if (parent == nullptr)
			return true;
		// Check acceptance BEFORE attaching: with owning children a rejected node
		// would already sit in the parent's vector when Init reports the failure —
		// kept alive there, a child nobody asked for. Reject first, attach only if accepted.
		if (!parent->FilterChild(GetClassType()))
			return false;
		SetParent(parent);
		parent->AddChild(this);
		return true;
	}

	return false;
}

bool ibValueMetaObject::IsEditable() const
{
	if (!IsEnabled() || IsDeleted())
		return false;

	// Asked of the metadata, which asks everyone watching — any one that can edit is enough, and
	// nobody watching means nothing restricts it. The walk up to the parent is gone with the same
	// change: it was the fallback for "no tree installed", and an empty list already answers that.
	return m_metaData != nullptr ? m_metaData->IsEditable() : true;
}

bool ibValueMetaObject::CompareObject(const ibValueMetaObject* compareObject) const
{
#pragma region _compare_fill_h_
	class ibControlComparator {
	public:

		static bool CompareObject(
			const ibValueMetaObject* compareObject1,
			const ibValueMetaObject* compareObject2
		)
		{
			if (compareObject2 == nullptr)
				return false;

			if (compareObject1->GetClassType() != compareObject2->GetClassType())
				return false;

			if (compareObject1->GetMetaId() != compareObject2->GetMetaId())
				return false;

			for (unsigned int idx = 0; idx < compareObject1->GetPropertyCount(); idx++) {

				const ibProperty* propDst = compareObject1->GetProperty(idx);
				ibASSERT(propDst);

				const ibProperty* propSrc = compareObject2->GetProperty(propDst->GetName());

				if (propSrc == nullptr)
					return false;

				// Compared as written: the node value is what the application keeps of a property (a module's, its
				// text; the property's value holds the module, so two texts compared as one and an apply of a module
				// alone said it carried nothing).
				if (!(propDst->GetNodeValue() == propSrc->GetNodeValue()))
					return false;
			}

			// Its rights are no property: a role's checkbox changed alone, and an apply said it carried nothing.
			if (!compareObject1->CompareRights(*compareObject2))
				return false;

			// The children the walker pairs (IsAcceptedByParent): a deleted one stays in the tree until the application
			// is written, and counted, it made its parent differ over nothing the write keeps.
			const auto accepted = [](const ibValueMetaObject* object) {
				unsigned int count = 0;
				for (unsigned int idx = 0; idx < object->GetChildCount(); idx++) {
					const ibValueMetaObject* child = object->GetChild(idx);
					if (child != nullptr && child->IsAcceptedByParent())
						count++;
				}
				return count;
			};

			return (compareObject1->GetPropertyCount() == compareObject2->GetPropertyCount() && compareObject1->GetEventCount() == compareObject2->GetEventCount()) &&
				accepted(compareObject1) == accepted(compareObject2);
		}
	};

#pragma endregion 

	return ibControlComparator::CompareObject(this, compareObject);
}

void ibValueMetaObject::SetName(const ibString& strName)
{
	m_propertyName->SetValue(strName);

	// EVERY ctor of this metaobject now computes a different name than the one it is filed under.
	// Say so and nothing more — the registry recomputes the whole view on the next lookup by name.
	// The object inspector's rename does not come through here (it writes the property and then
	// calls OnPropertyChanged, which says the same thing); this covers the PROGRAMMATIC renames —
	// BuildNewName on paste, GetNewName on create, the tree's Save — which previously left the
	// cache pointing a stale name at a live ctor.
	if (m_metaData != nullptr)
		m_metaData->InvalidateNames();
}

// ⭐⭐ THE DOOR FOR THE ORDER OF A METAOBJECT'S CHILDREN — the studio's up/down and sort, the MCP
// verb metadata_move, anything that reorders. The order is data: the sections in the navigation panel,
// the forms under an object, what a person reads down the tree. `pos` is where the child ENDS UP.
//
// 🛑 IT MARKED THE APPLICATION MODIFIED BEFORE ASKING, and said nothing: a refused move and a move to
// where the child already stood both left "modified" behind, while a move nobody announced left every
// watcher's picture of the order stale — the studio's tree shuffled its own rows by hand, and a move
// from anywhere else was not drawn at all. Now a move that happened is marked and announced (`Moved`),
// once, here, and the rows follow the announcement.
bool ibValueMetaObject::ChangeChildPosition(ibValueMetaObject* object, unsigned int pos)
{
	if (m_metaData == nullptr || !m_metaData->IsEditable())   // the rule lives in the door, as for Create
		return false;

	const unsigned int from = GetChildPosition(object);
	if (!ibPropertyObjectHelper::ChangeChildPosition(object, pos))
		return false;

	if (pos == from)
		return true;   // it already stands there — nothing moved, so nothing is said

	m_metaData->Modify(true);
	m_metaData->MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Moved, object);
	return true;
}

ibString ibValueMetaObject::GetModuleName() const
{
	ibValueMetaObject* parent = GetParent();
	//ibASSERT(parent);
	if (parent != nullptr) {
		return parent->GetName() + ibT(": ") + GetName();
	}
	return GetName();
}

ibString ibValueMetaObject::GetFullName() const
{
	// A module is called by its name alone: an object has one of each. So is the application.
	const bool byName = g_metaModuleCLSID == GetClassType() || g_metaManagerCLSID == GetClassType() || g_metaApplicationMetadataCLSID == GetClassType();
	const ibString strOwnName = byName ? GetName() : GetClassName() + ibT(".") + GetName();

	const ibValueMetaObject* const parent = GetParent();
	return parent == nullptr || g_metaApplicationMetadataCLSID == parent->GetClassType() ? strOwnName : parent->GetFullName() + ibT(".") + strOwnName;
}

ibString ibValueMetaObject::GetFileName() const
{
	return m_metaData->GetFileName();
}

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

#include "backend/propertyManager/propertyMembers.h"

void ibValueMetaObject::FillMembers(ibMemberTable& helper) const
{
	ibAppendPropertyMembers(helper, *this, false);
	helper.AppendProp(ibT("FullName"), true, false, GetPropertyCount());   // the member past the properties
}

bool ibValueMetaObject::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	// THROUGH THE ONE DOOR (ibPropertyGate), as the inspector and MCP write it: the script's value read as the property
	// holds one (SetDataValue), the one before it put back, and the value read handed to the door — the metaobject asked
	// first, set, told (2026-11-23: a script's write was set alone, unasked and untold).
	ibProperty* property = GetProperty(lPropNum);
	if (property == nullptr)
		return false;
	const ibVariant oldValue = property->GetValue();
	if (!property->SetDataValue(varPropVal))
		return false;
	const ibVariant newValue = property->GetValue();
	property->SetValue(oldValue);
	return ibPropertyGate::SetValue(this, property, newValue);
}

bool ibValueMetaObject::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibProperty* property = GetProperty(lPropNum);
	if (property != nullptr) return property->GetDataValue(pvarPropVal);
	if (lPropNum == (long)GetPropertyCount()) {
		pvarPropVal = GetFullName();
		return true;
	}
	return false;
}

#include "backend/session/sessionException.h"   // ibBackendSessionException — the base is not to itself
#include "backend/session/sessionRegistry.h"

namespace {
	// True while the single-user mode held on this thread was taken by
	// RequireSingleUserForDDL. ReleaseAutoSingleUser uses it to know
	// whether to drop the flag (don't drop if the caller had it before).
	thread_local bool ts_acquiredByGate = false;
}

void ibRestructureInfo::RequireSingleUserForDDL()
{
	// Already single-user? Caller (or previous gate) holds it. Don't touch — the flag included. Every batch of an
	// apply asks (ibStructureBatch::Flush), and the second asking used to clear what the first had set, so the
	// apply's end released nothing: the base stayed single-user until the studio closed, and every later login
	// parked behind it (2026-10-30, "registry did not answer to Add").
	if (appData->SingleUserMode()) return;
	ts_acquiredByGate = false;

	// Bootstrap path — no current session / no registry yet (e.g. first-open
	// auto-save triggered by m_applicationNew during LoadDatabase before the
	// session is attached). Nobody else can be connected at this stage, so
	// skip the gate entirely.
	auto* session  = ibSession::Current();
	auto* registry = ibApplicationInstance::GetSessionRegistry();
	if (session == nullptr || registry == nullptr) return;

	// Normal apply — try to acquire single-user mode. Succeeds only if we are the
	// sole live session in the cluster; holds the flag for the rest of the
	// apply, blocking newcomers.
	const auto verdict = registry->SetSingleUser(session, true);
	if (verdict == ibSession::ibSingleUserResult::Granted) {
		ts_acquiredByGate = true;
		return;
	}

	// Each verdict says what it is: "not answered" read as "others connected" sent the person looking for
	// a session that did not exist (2026-09-15).
	const ibString why =
		verdict == ibSession::ibSingleUserResult::HeldByOther  ? _("Another session holds single-user mode.")
		: verdict == ibSession::ibSingleUserResult::Pending    ? _("The session registry did not answer in time.")
		: verdict == ibSession::ibSingleUserResult::JobRunning ? _("A job is running - try again when it finishes.")
		:                                                       _("Other sessions are connected - disconnect them and try again.");
	// …and the kind says it too, as ibSession::SetSingleUser does: held by another, not answered, or others in the base.
	const ibBackendSessionException::Kind kind =
		verdict == ibSession::ibSingleUserResult::HeldByOther ? ibBackendSessionException::Kind::SingleUserHeld
		: verdict == ibSession::ibSingleUserResult::Pending   ? ibBackendSessionException::Kind::RegistryRefused
		:                                                       ibBackendSessionException::Kind::OthersActive;
	ibBackendSessionException::Throw(kind, ibString::Format(
		_("Structure (DDL) changes require single-user mode. %s "
		  "Code-only changes (modules, forms) can be saved without it."), why));
}

void ibRestructureInfo::ReleaseAutoSingleUser()
{
	if (!ts_acquiredByGate) return;
	ts_acquiredByGate = false;
	auto* session  = ibSession::Current();
	auto* registry = ibApplicationInstance::GetSessionRegistry();
	if (session != nullptr && registry != nullptr) {
		registry->SetSingleUser(session, false);
	}
}
