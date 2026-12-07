////////////////////////////////////////////////////////////////////////////
//	Description : the scheduled-job subsystem's script values — schedule, jobs, one job
////////////////////////////////////////////////////////////////////////////

#include "valueJob.h"

#include "backend/appData.h"          // ibApplicationInstance::GetJobManager
#include "backend/job/jobManager.h"
#include "backend/metaData.h"
#include "backend/metaCollection/metaObject.h"   // g_metaScheduledJobCLSID
#include "backend/metaCollection/metaScheduledJobObject.h"   // the declared Use and Schedule a row starts from
#include "valueBackgroundJob.h"                                // LastJob

//////////////////////////////////////////////////////////////////////

ibValueSchedule::ibValueSchedule()
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_schedule()
{
}

ibValueSchedule::ibValueSchedule(const ibJobScheduleDescription& schedule)
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_schedule(schedule)
{
}

bool ibValueSchedule::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return true;

	// One argument = the interval, in seconds. Anything else is a caller who meant a field, and
	// fields are properties — refusing here keeps "New JobSchedule(...)" from growing a positional
	// argument list that has to be kept in step with fourteen members by hand.
	if (paParams[0]->GetType() != ibValueTypes::TYPE_NUMBER)
		return false;

	m_schedule = ibJobScheduleDescription::EverySeconds(paParams[0]->GetInteger());
	return true;
}

void ibValueSchedule_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(1, ibT("JobSchedule(intervalSeconds : number)"));

	helper.AppendProp(ibT("Interval"));
	helper.AppendProp(ibT("StartTime"));
	helper.AppendProp(ibT("EndTime"));
	helper.AppendProp(ibT("StopAfter"));
	helper.AppendProp(ibT("DaysOfWeek"));
	helper.AppendProp(ibT("DaysOfMonth"));
	helper.AppendProp(ibT("DaysOfMonthFromEnd"));
	helper.AppendProp(ibT("Months"));
	helper.AppendProp(ibT("WeekdayOrdinal"));
	helper.AppendProp(ibT("EveryNWeeks"));
	helper.AppendProp(ibT("EveryNMonths"));
	helper.AppendProp(ibT("PeriodAnchor"));
	helper.AppendProp(ibT("ActiveFrom"));
	helper.AppendProp(ibT("ActiveTo"));

	helper.AppendFunc(ibT("Allowed"), 1, ibT("Allowed(moment : date)"));
	helper.AppendFunc(ibT("NextRun"), 1, ibT("NextRun(notBefore : date)"));
	helper.AppendFunc(ibT("Presentation"), ibT("Presentation()"));
	helper.AppendFunc(ibT("IsValid"), ibT("IsValid()"));
}

bool ibValueSchedule::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enAllowed:
		// The CALENDAR half only — "has enough time passed" belongs to whoever holds the last run,
		// which is the manager for a predefined job and the row for a parameterized one.
		pvarRetValue = ibJobScheduleRules::IsAllowed(m_schedule,
			lSizeArray > 0 ? paParams[0]->GetDate() : ibDateTime::Now());
		return true;
	case enNextRun:
	{
		const ibDateTime next = ibJobScheduleRules::NextAllowedAfter(m_schedule,
			lSizeArray > 0 ? paParams[0]->GetDate() : ibDateTime::Now());
		// The empty answer means the calendar names no moment within a year (February 31st). It
		// travels as an empty date rather than as an exception: the card shows it, and a job whose
		// next run cannot be computed is a thing to SEE, not a thing to crash on.
		pvarRetValue = ibValue(next);
		return true;
	}
	case enPresentation:
		pvarRetValue = ibJobScheduleRules::Describe(m_schedule);
		return true;
	case enIsValid:
		pvarRetValue = ibJobScheduleRules::IsValid(m_schedule);
		return true;
	}

	return false;
}

bool ibValueSchedule::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (lPropNum)
	{
	case enInterval:           m_schedule.m_intervalSeconds = varPropVal.GetInteger(); return true;
	case enStartTime:          m_schedule.m_startMinute = varPropVal.GetInteger(); return true;
	case enEndTime:            m_schedule.m_endMinute = varPropVal.GetInteger(); return true;
	case enStopAfter:          m_schedule.m_stopAfterMinute = varPropVal.GetInteger(); return true;
	case enDaysOfWeek:         m_schedule.m_daysOfWeek = static_cast<std::uint8_t>(varPropVal.GetInteger()); return true;
	case enDaysOfMonth:        m_schedule.m_daysOfMonth = static_cast<std::uint32_t>(varPropVal.GetInteger()); return true;
	case enDaysOfMonthFromEnd: m_schedule.m_daysOfMonthFromEnd = static_cast<std::uint32_t>(varPropVal.GetInteger()); return true;
	case enMonths:             m_schedule.m_months = static_cast<std::uint16_t>(varPropVal.GetInteger()); return true;
	case enWeekdayOrdinal:     m_schedule.m_weekdayOrdinal = static_cast<std::uint8_t>(varPropVal.GetInteger()); return true;
	case enEveryNWeeks:        m_schedule.m_everyNWeeks = static_cast<std::uint16_t>(varPropVal.GetInteger()); return true;
	case enEveryNMonths:       m_schedule.m_everyNMonths = static_cast<std::uint16_t>(varPropVal.GetInteger()); return true;
	// The empty date IS the schedule's own "unbounded" (fdatetime.h), the way GetPropVal hands one
	// back — so clearing ActiveTo unbounds the job rather than making it active until the year 1.
	case enPeriodAnchor:       m_schedule.m_periodAnchor = varPropVal.GetDate(); return true;
	case enActiveFrom:         m_schedule.m_activeFrom = varPropVal.GetDate(); return true;
	case enActiveTo:           m_schedule.m_activeTo = varPropVal.GetDate(); return true;
	}

	return false;
}

bool ibValueSchedule::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enInterval:           pvarPropVal = m_schedule.m_intervalSeconds; return true;
	case enStartTime:          pvarPropVal = m_schedule.m_startMinute; return true;
	case enEndTime:            pvarPropVal = m_schedule.m_endMinute; return true;
	case enStopAfter:          pvarPropVal = m_schedule.m_stopAfterMinute; return true;
	case enDaysOfWeek:         pvarPropVal = static_cast<int>(m_schedule.m_daysOfWeek); return true;
	case enDaysOfMonth:        pvarPropVal = static_cast<int>(m_schedule.m_daysOfMonth); return true;
	case enDaysOfMonthFromEnd: pvarPropVal = static_cast<int>(m_schedule.m_daysOfMonthFromEnd); return true;
	case enMonths:             pvarPropVal = static_cast<int>(m_schedule.m_months); return true;
	case enWeekdayOrdinal:     pvarPropVal = static_cast<int>(m_schedule.m_weekdayOrdinal); return true;
	case enEveryNWeeks:        pvarPropVal = static_cast<int>(m_schedule.m_everyNWeeks); return true;
	case enEveryNMonths:       pvarPropVal = static_cast<int>(m_schedule.m_everyNMonths); return true;
	// An unset date travels as the empty date, the same value an unfilled date requisite holds —
	// so "no anchor" and "no date typed" are one thing in script, not two.
	case enPeriodAnchor:       pvarPropVal = ibValue(m_schedule.m_periodAnchor); return true;
	case enActiveFrom:         pvarPropVal = ibValue(m_schedule.m_activeFrom); return true;
	case enActiveTo:           pvarPropVal = ibValue(m_schedule.m_activeTo); return true;
	}

	return false;
}

// CREATABLE, unlike the two below: a schedule is a value one composes ("every ten minutes, not
// before 02:00") before there is anything to attach it to.
VALUE_TYPE_REGISTER(ibValueSchedule, "JobSchedule", g_valueScheduleCLSID);

//**********************************************************************
//*                        Open me — ShowValue                         *
//**********************************************************************

#include "backend/backend_mainFrame.h"   // ibBackendDocFrame::ShowScheduleEditor — the frontend door
#include "backend/session/session.h"     // ibSession::CurrentFrame

void ibValueSchedule::ShowValue()
{
	// The value asks the CURRENT FRAME to open it — the same route a reference takes to its card
	// and a spreadsheet takes to its window. Which window that is, and that it is a wx dialog at
	// all, stays on the other side of this call.
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		ibBackendRuntimeException::Error(_("a schedule cannot be opened without an interactive context"));

	// Edited IN PLACE. Nothing is notified afterwards and nothing needs to be: whoever displays a
	// schedule displays its sentence, and the sentence is generated from these very fields — a
	// re-read is the whole update.
	frame->ShowScheduleEditor(m_schedule);
}

//////////////////////////////////////////////////////////////////////
//                        the collection                            //
//////////////////////////////////////////////////////////////////////

// Count and Get are the collection's, and nothing more: the jobs are the application's, not a caller's to add.
void ibValuePredefinedJobs_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	ibValuePredefinedJobs::FillCollection(helper);
}

ibValuePredefinedJobs::ibValuePredefinedJobs(ibMetaData* metaData)
	: ibValueCollection(ibValueTypes::TYPE_VALUE)
{
	if (metaData == nullptr)
		return;

	for (const auto job : metaData->GetAnyArrayObject<ibValueMetaObjectScheduledJob>(g_metaScheduledJobCLSID)) {
		if (job->IsDeleted())
			continue;
		m_listValue.emplace_back(new ibValueJobRow(job->GetGuid(), job->GetName(), job->IsUsed(), job->GetSchedule()));
	}
}

ibValue ibValuePredefinedJobs::ElementValue(const ibValuePtr<ibValueJobRow>& row) const
{
	if (row == nullptr)
		return ibValue(new ibValueJobRow());
	return row;
}

//////////////////////////////////////////////////////////////////////
//                            the row                               //
//////////////////////////////////////////////////////////////////////

ibValueJobRow::ibValueJobRow()
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE)
{
}

ibValueJobRow::ibValueJobRow(const ibGuid& jobKey, const ibString& jobName,
	bool declaredActive, const ibJobScheduleDescription& declaredSchedule)
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_jobKey(jobKey), m_jobName(jobName),
	m_active(declaredActive), m_schedule(declaredSchedule)
{
	ReadSettings();
}

bool ibValueJobRow::ReadSettings()
{
	if (!m_jobKey.isValid())
		return false;

	// The base row is the truth. A base that has never seen this job answers "not found" and the
	// defaults stand — the same values the manager seeds it with on the next registration.
	const ibJobManager::ibJobSettings stored = ibJobManager::ReadSharedSettings(m_jobKey);

	// Only a row that IS there speaks — "not found" carries the defaults of a settings struct, not this
	// job's declaration, and adopting them would show a job declared off as switched on.
	if (stored.m_found) {
		m_active = stored.m_active;
		if (ibJobScheduleRules::IsValid(stored.m_schedule))
			m_schedule = stored.m_schedule;
	}
	m_lastRun = stored.m_lastRun;
	m_computer = stored.m_computer;

	return stored.m_found;
}

void ibValueJobRow_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendProp(ibT("Name"));
	helper.AppendProp(ibT("Active"));
	helper.AppendProp(ibT("Schedule"));
	helper.AppendProp(ibT("LastRun"));
	helper.AppendProp(ibT("LastJob"));
	helper.AppendProp(ibT("Computer"));
	helper.AppendProp(ibT("NextRun"));

	helper.AppendFunc(ibT("Read"), ibT("Read()"));
	helper.AppendFunc(ibT("Write"), ibT("Write()"));
	helper.AppendFunc(ibT("Execute"), ibT("Execute()"));
}

bool ibValueJobRow::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enRead:
		pvarRetValue = ReadSettings();
		return true;
	case enWrite:
	{
		if (!m_jobKey.isValid())
			return false;

		ibJobManager::ibJobSettings settings;
		settings.m_key = m_jobKey;
		settings.m_name = m_jobName;
		settings.m_active = m_active;
		settings.m_schedule = m_schedule;

		// BOTH halves, in this order: the row is what survives a restart, the live entry is what
		// the next tick reads. Writing only the row would leave a job running on a schedule nobody
		// can see any more; applying only in memory would lose the change on close.
		//
		// ⚠ AND THE ROW MUST TAKE, or the in-memory half is a lie with a lifetime. Discarding the
		// result meant `job.Write()` answered TRUE over a setting that had not been stored: the
		// schedule looked changed until the next restart put the old one back. Applying the live
		// half after a failed write would make that lie last exactly one session.
		// Both non-Written outcomes raise here, and that is not the seed's rule.
		// A seed is the platform offering a starting value; this is a PERSON having
		// asked for a change and being answered `true`. "There was no base to write
		// to" is just as much a lie to them as "the base refused" — the setting is
		// not stored either way, and the live half below would outlive it by one session.
		if (ibJobManager::WriteSharedSettings(settings) != ibJobManager::ibWriteOutcome::Written)
			ibBackendRuntimeException::Error(
				_("the schedule of '%s' could not be written to the base"), m_jobName);

		if (ibJobManager* const manager = ibApplicationInstance::GetJobManager())
			manager->ApplySettings(m_jobKey, m_active, m_schedule);

		pvarRetValue = true;
		return true;
	}
	case enExecute:
	{
		// RUN IT NOW — ignoring the calendar AND the switch. Switching a job off takes it off the
		// schedule; it does not take away the ability to fire it once and watch what happens,
		// which is usually the very next thing one does.
		//
		// The manager's own handle on an entry is its NAME, so the key is resolved through it
		// rather than assumed: a job not registered in this session simply says false.
		ibJobManager* const manager = ibApplicationInstance::GetJobManager();
		if (manager == nullptr) {
			pvarRetValue = false;
			return true;
		}
		const ibString registeredName = manager->FindNameByKey(m_jobKey);
		pvarRetValue = !registeredName.IsEmpty() && manager->Execute(registeredName);
		return true;
	}
	}

	return false;
}

bool ibValueJobRow::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (lPropNum)
	{
	case enActive:
		m_active = varPropVal.GetBoolean();
		return true;
	case enSchedule:
	{
		// Assigning a JobSchedule replaces the whole description — the value IS the schedule, so
		// there is no field-by-field copy to keep in step.
		ibValueSchedule* schedule = nullptr;
		if (!varPropVal.ConvertToValue(schedule) || schedule == nullptr)
			return false;
		m_schedule = schedule->GetSchedule();
		return true;
	}
	}

	// Name / LastRun / Computer / NextRun are FACTS, not settings: two belong to the past, one is
	// the caption, the fourth is derived. Refusing beats accepting a write the next Read undoes.
	return false;
}

bool ibValueJobRow::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enName:
		pvarPropVal = m_jobName;
		return true;
	case enActive:
		pvarPropVal = m_active;
		return true;
	case enSchedule:
		// A COPY, deliberately: `job.Schedule.Interval = 600` alone would edit a temporary, so the
		// protocol is read it, change it, assign it back, then Write().
		pvarPropVal = new ibValueSchedule(m_schedule);
		return true;
	case enLastRun:
		pvarPropVal = ibValue(m_lastRun);   // never run: the empty date
		return true;
	case enLastJob:
	{
		// THE RUN ITSELF, handed over as the BackgroundJob it is — State / Begin / End / Error() are asked of
		// a pass the same way as of any run. The manager holds it (ibJobManager::LastJob); a pass a peer took instead
		// left nothing here, and when the job last ran anywhere is LastRun.
		ibJobManager* const manager = ibApplicationInstance::GetJobManager();
		std::shared_ptr<ibBackgroundRun> run = manager != nullptr ? manager->LastJob(m_jobKey) : nullptr;
		pvarPropVal = run != nullptr ? ibValue(new ibValueBackgroundJob(std::move(run))) : ibValue();
		return true;
	}
	case enComputer:
		pvarPropVal = m_computer;
		return true;
	case enNextRun:
	{
		// DERIVED, exactly as on a parameterized job's row: a pure function of the schedule and
		// the last run, computed when asked. Nothing stores it, so nothing can hold a stale copy
		// after a restart or a clock change.
		const ibDateTime countFrom = !m_lastRun.IsEmpty()
			? m_lastRun.AddMilliseconds((m_schedule.m_intervalSeconds > 0 ? m_schedule.m_intervalSeconds : 0) * 1000ll)
			: ibDateTime::Now();

		const ibDateTime next = ibJobScheduleRules::NextAllowedAfter(m_schedule, countFrom);
		pvarPropVal = ibValue(next);
		return true;
	}
	}

	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

// Both VENDED, never creatable: the collection exists because an application declares jobs, and a
// row exists because the collection produced it. `New JobSettings()` would refer to nothing — the
// way in is ScheduledJobs.Predefined.
SYSTEM_TYPE_REGISTER(ibValuePredefinedJobs, "PredefinedJobs", g_valuePredefinedJobsCLSID);
SYSTEM_TYPE_REGISTER(ibValueJobRow, "JobSettings", value_to_clsid("VL_JOBST"));
