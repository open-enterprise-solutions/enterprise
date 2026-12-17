////////////////////////////////////////////////////////////////////////////
//	Description : predefined scheduled job — the application's unattended work
////////////////////////////////////////////////////////////////////////////

#include "metaScheduledJobObject.h"

#include "backend/metaData.h"
#include "backend/metadataApplication.h"           // ibMetaDataApplicationBase — the application a run works in
#include "backend/appData.h"                       // appData->StudioMode(), GetJobManager
#include "backend/userInfo.h"                      // ibUserInfo — the identity a job inherits
#include "backend/job/jobManager.h"                // ibJobManager / ibJobDescription
#include "backend/moduleManager/moduleManager.h"   // ibValueModuleManagerRuntimeApplication
#include "backend/session/session.h"               // ibSession::GetManagerModule

//***********************************************************************
//*                          Scheduled job object                       *
//***********************************************************************

ibValueMetaObjectScheduledJob::ibValueMetaObjectScheduledJob(const ibString& name, const ibString& synonym, const ibString& comment)
	: ibValueMetaObject(name, synonym, comment)
{
}

// One handler shape, shared with the parameterized kind — which passes the job's own reference
// as the single argument. Keeping the NAME identical is what lets the two kinds be described,
// documented and debugged as one thing.
void ibValueMetaObjectScheduledJob::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("JobProcessing"), ibContentHelper::eProcedureHelper);
	}
}

//***********************************************************************
//*                    THE BODY — what the manager runs                 *
//***********************************************************************

namespace {

// Run the job's handler on the session the manager handed us.
//
// The module is a MANAGER module, so by the time a job runs it is already registered and compiled
// with the session's own modules — this only has to find its unit and call into it. Nothing is
// compiled per run, and nothing is passed in: a predefined job carries no parameters, because
// there is only ever one of it.
//
// Returns the DOSAGE answer, not success (jobManager.h): false = nothing left for now. A predefined
// job runs to completion in one pass; when a handler ever needs pacing, this is the line that turns
// into "work remains" and the manager re-queues on the next tick.
bool RunScheduledJobBody(ibSession* session, const ibGuid& key)
{
	if (session == nullptr)
		return false;

	// ⭐ THE JOB IS THE RUN'S APPLICATION'S — found there by its key, never held from the one that declared it. An
	// update replaces the base's application while the entry stays (the published one finds it registered), and the
	// run is let in to the published one: a job held from the one before called a module this session never loaded.
	const ibMetaDataApplicationBase* const metaData = session->GetMetaData();
	const ibValueMetaObjectScheduledJob* const metaJob = metaData != nullptr
		? metaData->FindAnyObjectByFilter<ibValueMetaObjectScheduledJob>(key, true) : nullptr;

	// EVERY refusal below THROWS rather than returning quietly. A returned false means "nothing
	// left to do" — the dosage answer — so using it for "I could not run at all" makes a broken
	// job indistinguishable from a job that finished its work: Succeeded in the list, a line in
	// the journal, and nothing actually executed. That is the worst failure mode a scheduled job
	// can have, because it looks exactly like the feature working.
	// The messages carry NO job name: the manager's journal line already opens with
	// "Job '<name>' failed:", and repeating it there produced an entry long enough to be elided in
	// the middle — losing exactly the part that says what went wrong.
	//
	// ⭐ A JOB THE APPLICATION NO LONGER HAS TAKES ITS ENTRY WITH IT. Closing the application before withdraws nothing
	// (the published one holds the same names by then), so nobody else knows the job is gone: the run that finds it so
	// withdraws its own entry, and still throws — this last run is journalled as failed, with why, once.
	if (metaJob == nullptr || !metaJob->IsAllowed()) {
		if (ibJobManager* const manager = metaData != nullptr ? ibApplicationInstance::GetJobManager() : nullptr)
			manager->Unregister(manager->FindNameByKey(key));
		ibBackendException::Error(_("the application the run works in has no such job; its schedule is withdrawn"));
	}
	const ibValueMetaObjectManagerModule* jobModule = metaJob->GetJobModule();
	if (jobModule == nullptr)
		ibBackendException::Error(_("the job module is missing"));

	// The session's runtime root. A scheduled session is authenticated and therefore builds one, so
	// a null here means the run has no runtime at all and there is nothing to call into.
	ibValueModuleManagerRuntimeApplication* const mm = session->GetManagerModule();
	if (mm == nullptr)
		ibBackendException::Error(_("the session has no runtime"));

	ibValueModuleManager::ibValueModuleUnit* const unit = mm->FindSharedModule(jobModule);
	if (unit == nullptr)
		ibBackendException::Error(_("the job module is not registered in this session"));

	// Throwing is allowed and expected to travel: the worker's promise captures it, the manager
	// logs it and the run is journalled as failed. Swallowing it here would make a broken job look
	// like a job that did nothing.
	unit->ExecAsProc(ibT("JobProcessing"));
	return false;
}

} // namespace

//***********************************************************************
//*                 Registration with the job manager                   *
//***********************************************************************

bool ibValueMetaObjectScheduledJob::RegisterJob()
{
	// The Studio never runs an application's jobs. It edits them.
	if (appData == nullptr || appData->StudioMode())
		return true;

	ibJobManager* const manager = ibApplicationInstance::GetJobManager();
	if (manager == nullptr)
		return true;   // launcher / pre-bootstrap — nothing to declare against

	// SWITCHED OFF IS NOT ABSENT — the same rule a parameterized row follows, and it is stated
	// here because the two halves must answer "Execute" identically.
	//
	// This used to return before registering, and the consequence was silent: the manager's handle
	// on a job is its name, script's Execute resolves that name by key, and an unregistered job has
	// none — so "run this once and watch what happens", the very next thing one does after
	// switching a job off, answered false and did nothing. Registered-but-inactive is a different
	// state from not-there: IsDue refuses it, Execute still finds it.
	ibJobDescription desc;
	desc.m_active   = IsUsed();
	desc.m_origin   = ibJobOrigin::Application;
	desc.m_name     = GetJobName();
	// The base keys this job's settings and its clock by the metaobject's GUID — the identity that
	// is unique across applications and survives everything a name or a numeric id does not:
	// a rename, an unload / reload, a copy of the application onto another base. The name is
	// what a person reads; the guid is what the row IS.
	desc.m_key      = GetGuid();
	desc.m_schedule = GetSchedule();
	desc.m_retryCount = GetRetryCount();
	desc.m_retryIntervalSeconds = GetRetryInterval();

	// WHO IT RUNS AS. Whoever opened the application, when there is such a user — the same rule a
	// background run follows when it adopts its caller, and it keeps rights and RLS honest: the job
	// sees exactly what that user sees.
	//
	// NO user is a legitimate state, not a refusal: an open-access base has nobody to inherit, and
	// the job then runs with the full view because no identity means no row filter is built. The
	// runtime it needs is arranged by the manager either way (OpenRunSession).
	//
	// Until the metaobject carries its own "run as" property, this is the whole policy.
	const ibUserInfo& user = appData->GetUserInfo();
	if (user.IsOk())
		desc.m_runAsUser = ibGuid(user.m_strUserGuid);

	// The KEY, not `this`: the run finds the job in its own application (RunScheduledJobBody).
	const ibGuid key = GetGuid();
	desc.m_body = [key](ibSession* session) { return RunScheduledJobBody(session, key); };

	if (!manager->Register(std::move(desc))) {
		// Register logs the reason itself. A job that could not be declared must not stop a
		// application from opening — the failure belongs in the log, not in the user's face.
		ibJournalInfo(ibT("metadata.job"),ibT("scheduled job '%s' was not registered"), GetJobName());
		return true;
	}

	// THE BASE OWNS THE SWITCH HERE — Register adopts sys_job, and that is the point: switching a
	// misbehaving job off must be possible in the enterprise, without editing an application on a
	// production base. The one thing the base may NOT do is switch on what the application has
	// withdrawn: `Use = false` means this code is not to run at all, not "run it unless somebody
	// says otherwise". So the withdrawal is restated after registering, and only the withdrawal.
	if (!IsUsed())
		manager->ApplySettings(GetGuid(), false, GetSchedule());

	return true;
}

//***********************************************************************
//*        lifecycle — the module first, our registration after         *
//***********************************************************************

bool ibValueMetaObjectScheduledJob::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObject::OnCreateMetaObject(metaData, flags))
		return false;
	return (*m_propertyJobModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectScheduledJob::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyJobModule)->OnLoadMetaObject(metaData))
		return false;
	return ibValueMetaObject::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectScheduledJob::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyJobModule)->OnSaveMetaObject(flags))
		return false;
	return ibValueMetaObject::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectScheduledJob::OnDeleteMetaObject()
{
	// NOTHING IS FORGOTTEN HERE. This event is the Studio's "delete" — a mark on a metaobject
	// that the user may still walk away from by not saving. Dropping the job's record on it would
	// throw away the settings and the clock of a job that is, so far, still there.
	//
	// The moment a job REALLY ceases to exist is the restructuring, in its own transaction; the
	// records of jobs that did not survive it are swept then (see the sweep at start-up).
	if (!(*m_propertyJobModule)->OnDeleteMetaObject())
		return false;
	return ibValueMetaObject::OnDeleteMetaObject();
}

bool ibValueMetaObjectScheduledJob::OnBeforeRunMetaObject(int flags)
{
	// BEFORE = register. The module puts itself into the module storage here; the job cannot be
	// declared yet, because its body resolves that very module.
	if (!(*m_propertyJobModule)->OnBeforeRunMetaObject(flags))
		return false;
	return ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectScheduledJob::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyJobModule)->OnAfterRunMetaObject(flags))
		return false;
	if (!ibValueMetaObject::OnAfterRunMetaObject(flags))
		return false;

	// AFTER = resolve: everything the body will need is in place.
	return RegisterJob();
}

bool ibValueMetaObjectScheduledJob::OnBeforeCloseMetaObject()
{
	// NOTHING IS WITHDRAWN ON THE WAY OUT: the entry is the base's, and goes with its manager (stopped before the base's
	// application closes). An application closes when the last session that holds it ends — after an update, long
	// after the published one took the entry over (its run finds the job by its key, RunScheduledJobBody).
	if (!(*m_propertyJobModule)->OnBeforeCloseMetaObject())
		return false;
	return ibValueMetaObject::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectScheduledJob::OnAfterCloseMetaObject()
{
	if (!(*m_propertyJobModule)->OnAfterCloseMetaObject())
		return false;
	return ibValueMetaObject::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                          load & save from DB                        *
//***********************************************************************

bool ibValueMetaObjectScheduledJob::ReadData(const ibDataNode& node)
{
	if (!ibValueMetaObject::ReadData(node))
		return false;

	m_propertyJobModule->SetNodeValue(node.GetProperty(m_propertyJobModule->GetName()));
	m_propertyUse->SetNodeValue(node.GetProperty(m_propertyUse->GetName()));
	m_propertySchedule->SetNodeValue(node.GetProperty(m_propertySchedule->GetName()));
	m_propertyRetryCount->SetNodeValue(node.GetProperty(m_propertyRetryCount->GetName()));
	m_propertyRetryInterval->SetNodeValue(node.GetProperty(m_propertyRetryInterval->GetName()));
	return true;
}

bool ibValueMetaObjectScheduledJob::WriteData(ibDataNode& node) const
{
	if (!ibValueMetaObject::WriteData(node))
		return false;

	node.SetProperty(m_propertyJobModule->GetName(), m_propertyJobModule->GetNodeValue());
	node.SetProperty(m_propertyUse->GetName(),           m_propertyUse->GetNodeValue());
	node.SetProperty(m_propertySchedule->GetName(),      m_propertySchedule->GetNodeValue());
	node.SetProperty(m_propertyRetryCount->GetName(),    m_propertyRetryCount->GetNodeValue());
	node.SetProperty(m_propertyRetryInterval->GetName(), m_propertyRetryInterval->GetNodeValue());
	return true;
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

// The registered NAME is the predefined kind's, not the family's: "ScheduledJob" now belongs to
// the PARAMETERIZED metatype, which is the one an application mostly declares and the one a
// script names (ScheduledJobs.<Name>). Only the name moved — the clsid is unchanged, so every
// stored application keeps loading exactly as before.
METADATA_TYPE_REGISTER(ibValueMetaObjectScheduledJob, "PredefinedJob", g_metaScheduledJobCLSID);
