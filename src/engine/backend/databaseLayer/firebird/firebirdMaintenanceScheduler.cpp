#include "firebirdMaintenanceScheduler.h"
#include "firebirdDatabaseLayer.h"

#include "backend/appData.h"
#include "backend/job/jobManager.h"
#include "backend/session/session.h"

#include <chrono>

// THE SCHEDULE SAYS WHEN THE WORK IS DUE — that is the whole point of having one. It used to say
// "ask every 60 seconds", with the real cadences (sweep every 6 h, backup/restore weekly) hidden in
// process-local statics inside the driver. Two clocks, and the one that survived a restart was the
// one that decided nothing: every new process read its statics as "never ran here", so a sweep
// fired on each re-login — which is why the job reappeared right after a restructure — while the
// shared clock in sys_job, keyed to the 60-second interval, happily allowed it.
//
// One cadence per job, declared here, is what makes sys_job the answer: it holds the last run per
// JOB NAME across every process on the base, so a restart changes nothing and a peer that already
// did the work is seen. Sweep and backup are separate jobs because they are separate cadences —
// folding them into one meant neither could be expressed.
// ⭐ THE SWEEP IS ASKED FOR BY THE GARBAGE, NOT BY THE CLOCK. The job looks every quarter of an hour and
// sweeps only when the gap between the oldest interesting transaction and the oldest snapshot has grown
// past the threshold — the very test Firebird's own automatic sweep applied, which is switched off now
// (sweep_interval 0, firebirdDatabaseLayer.cpp) so that this job is the one owner and every pass is in
// the journal. A quiet base is never swept for nothing; a base a test run filled with rolled-back rows
// is swept within fifteen minutes, visibly.
static constexpr int       kSweepEverySeconds = 15 * 60;
static constexpr long long kSweepBacklog      = 5000;
static constexpr int       kUncountedEverySeconds = 5 * 60;
static constexpr int kBackupWindowStart  = 2;               // 02:00 local
static constexpr int kBackupWindowEnd    = 5;               // 05:00 local
static constexpr int kBackupEveryDays    = 7;

void ibFirebirdMaintenanceJob::Register(ibApplicationInstance* const applicationInstance)
{
	ibJobManager* const jobs = ibApplicationInstance::GetJobManager(applicationInstance);
	if (jobs == nullptr)
		return;

	// Platform origin on both: no user, therefore no RLS. Maintenance is about the database file,
	// not about anybody's data.
	{
		ibJobDescription sweep;
		sweep.m_name     = ibT("firebird.sweep");
		// A fixed guid, minted once — a platform job has no metaobject to take one from, and the
		// key must survive the name being improved. See platformJobs.cpp for the same rule.
		sweep.m_key      = ibGuid(ibT("6d1a8f30-0000-4a00-9e00-000000000002"));
		sweep.m_origin   = ibJobOrigin::Platform;
		sweep.m_body     = &ibFirebirdMaintenanceJob::RunSweep;
		sweep.m_schedule = ibJobScheduleDescription::EverySeconds(kSweepEverySeconds);
		(void)jobs->Register(std::move(sweep));
	}

	{
		// Heavy (~1 s/GB), so it is pinned to the quiet hours by the CALENDAR rather than by an if
		// inside the body: the schedule is what the manager consults before it starts anything, so
		// an out-of-window tick costs nothing at all — no session, no claim, no clock write.
		ibJobDescription backup;
		backup.m_name     = ibT("firebird.backup");
		backup.m_key      = ibGuid(ibT("6d1a8f30-0000-4a00-9e00-000000000003"));
		backup.m_origin   = ibJobOrigin::Platform;
		backup.m_body     = &ibFirebirdMaintenanceJob::RunBackupRestore;
		backup.m_schedule = ibJobScheduleDescription::Nightly(kBackupWindowStart, kBackupWindowEnd);
		backup.m_schedule.m_intervalSeconds = kBackupEveryDays * 24 * 3600;
		(void)jobs->Register(std::move(backup));
	}

	{
		// Every night, in the same quiet hours: it reads every index through, some seconds a few gigabytes. A base that
		// has never been counted does not wait for a night it is open in — the next program to open it counts
		// (ibJobManager::Register).
		ibJobDescription statistics;
		statistics.m_name     = ibT("firebird.statistics");
		statistics.m_key      = ibGuid(ibT("6d1a8f30-0000-4a00-9e00-000000000004"));
		statistics.m_origin   = ibJobOrigin::Platform;
		statistics.m_body     = &ibFirebirdMaintenanceJob::RunStatistics;
		statistics.m_schedule = ibJobScheduleDescription::Nightly(kBackupWindowStart, kBackupWindowEnd);
		(void)jobs->Register(std::move(statistics));
	}

	{
		// …and by day the indexes of the tables that have got their first rows since: a list of names where there are none, a
		// few milliseconds where there are.
		ibJobDescription uncounted;
		uncounted.m_name     = ibT("firebird.statistics.uncounted");
		uncounted.m_key      = ibGuid(ibT("6d1a8f30-0000-4a00-9e00-000000000005"));
		uncounted.m_origin   = ibJobOrigin::Platform;
		uncounted.m_body     = &ibFirebirdMaintenanceJob::RunUncountedStatistics;
		uncounted.m_schedule = ibJobScheduleDescription::EverySeconds(kUncountedEverySeconds);
		(void)jobs->Register(std::move(uncounted));
	}
}

namespace {
// The Firebird driver behind this run's session, or null when the base is not Firebird (nothing to
// maintain then — every host registers these jobs, only a Firebird one has work).
//
// The CONNECTION comes from the job's own session, borrowed from the pool for the length of the
// call. That is why nothing is cached: the pool guarantees this connection is alive and ours while
// we hold it — the exact guarantee a remembered interface pointer could not give.
ibDatabaseLayerFirebird* DriverOf(ibSession* session, std::shared_ptr<ibDatabaseLayer>& keepAlive)
{
	if (session == nullptr)
		return nullptr;
	keepAlive = session->EnsureConnection();
	return dynamic_cast<ibDatabaseLayerFirebird*>(keepAlive.get());
}
} // namespace

// The bodies are the same shape: the schedule already decided that this is due, so the body just
// does the pass. No "is it time yet" here — that question now has exactly one home, and it is the
// job's schedule plus the shared clock in sys_job.
//
// The CANCEL TOKEN travels for the same reason the connection does: it is alive for exactly as long
// as this call, and the pool raises it before it starts waiting for us. A Services API pass answers
// to nothing else — it is minutes of polling with no interpreter loop boundary in it, so without
// this the pool's Stop would wait it out. It is also what an administrator's cancel reaches.
bool ibFirebirdMaintenanceJob::RunSweep(ibSession* session)
{
	std::shared_ptr<ibDatabaseLayer> keepAlive;
	ibDatabaseLayerFirebird* const fb = DriverOf(session, keepAlive);
	if (fb == nullptr)
		return false;

	long long backlog = 0;
	if (!fb->GetSweepBacklog(backlog)) {
		ibJournalWarning(ibT("firebird.sweep"), ibT("the sweep backlog could not be read (MON$DATABASE) - no sweep this time"));
		return false;
	}
	if (backlog <= kSweepBacklog)
		return false;   // nothing worth a pass — and nothing said, every quarter of an hour

	ibJournalInfo(ibT("firebird.sweep"), ibT("sweeping: %lld transactions of garbage (threshold %lld)"), backlog, kSweepBacklog);
	const auto started = std::chrono::steady_clock::now();
	const bool ok = fb->RunSweepNow([run = session->RunState()] { return ibRunCancelled(run); });
	const long long seconds = static_cast<long long>(
		std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count());

	long long left = -1;
	fb->GetSweepBacklog(left);
	ibJournalInfo(ibT("firebird.sweep"), ibT("sweep %s in %lld s, %lld transactions of garbage left"),
		ok ? ibString(ibT("done")) : ibString(ibT("did not finish")), seconds, left);
	return false;   // one pass does the whole thing — nothing to continue next tick
}

bool ibFirebirdMaintenanceJob::RunBackupRestore(ibSession* session)
{
	std::shared_ptr<ibDatabaseLayer> keepAlive;
	if (ibDatabaseLayerFirebird* const fb = DriverOf(session, keepAlive))
		fb->RunBackupRestoreNow([run = session->RunState()] { return ibRunCancelled(run); });
	return false;
}

bool ibFirebirdMaintenanceJob::RunStatistics(ibSession* session)
{
	std::shared_ptr<ibDatabaseLayer> keepAlive;
	if (ibDatabaseLayerFirebird* const fb = DriverOf(session, keepAlive))
		fb->RunStatisticsNow([run = session->RunState()] { return ibRunCancelled(run); });
	return false;
}

bool ibFirebirdMaintenanceJob::RunUncountedStatistics(ibSession* session)
{
	std::shared_ptr<ibDatabaseLayer> keepAlive;
	if (ibDatabaseLayerFirebird* const fb = DriverOf(session, keepAlive))
		fb->RunStatisticsNow([run = session->RunState()] { return ibRunCancelled(run); }, ibDatabaseLayerFirebird::ibIndexes::Uncounted);
	return false;
}
