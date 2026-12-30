#ifndef __FIREBIRD_MAINTENANCE_SCHEDULER_H__
#define __FIREBIRD_MAINTENANCE_SCHEDULER_H__

// Firebird's housekeeping as system jobs: their declaration, and the body of each.
//
//   Register() — put it on the schedule. Called from the STARTUP SEQUENCE (ibApplicationInstance,
//                appData.cpp) rather than from firebirdDatabaseLayer::Open, which this line
//                named until the registration moved,
//                and only in Standalone role: under leader mode our own spawned
//                firebird.exe holds the .fdb over TCP, and the backup/restore
//                cycle's atomic rename would hit a sharing violation on Windows
//                or silently re-point the inode on POSIX.
//
//   Run…()     — a job's body, one each; the manager calls it
//                on a worker, on a session of its own, wrapped so a failure
//                becomes the job's status.
//
// Everything else lives inside: when each operation is due, the night window for
// the heavy one, and the last-run clocks. None of it is anyone else's business,
// and none of it belongs in a header.
//
// No thread, no start/stop, no cached connection. The work borrows a live
// connection from the session it is handed — an earlier shape cached the driver
// interface in a process-wide singleton and then had to prove the cache never
// outlived the driver. It did not: EIP=0xdddddddd in WaitForServiceCompletion,
// 2026-05-26 and -05-29. Borrowing makes the question disappear.

#include "backend/backend.h"

class ibSession;

class BACKEND_API ibFirebirdMaintenanceJob {
public:
	// Put maintenance on the schedule of THIS base — the one that was opened, handed in, never "the current
	// one": the application server opens its bases one after another on one thread. Idempotent — the
	// manager refuses a duplicate name, so re-opening a database does not stack up jobs.
	static void Register(class ibApplicationInstance* applicationInstance);

	// The bodies, one per cadence. Each does its pass unconditionally: WHEN it is due is the
	// schedule's question, answered before either is called — the job's interval and window, plus
	// the shared clock in sys_job. Neither keeps a clock of its own; the pair of process-local
	// statics that used to live in the driver is what made a sweep fire on every restart, because
	// "never ran in THIS process" is not the same as "never ran".
	//
	// Blocking — the Services API calls return only when the operation finishes. That is exactly why
	// these are jobs: they run on a worker, never on a thread anybody is waiting on.
	static bool RunSweep(ibSession* session);
	static bool RunBackupRestore(ibSession* session);
	static bool RunStatistics(ibSession* session);
	static bool RunUncountedStatistics(ibSession* session);
};

#endif // __FIREBIRD_MAINTENANCE_SCHEDULER_H__
