#ifndef __LOCK_EXCEPTION_H__
#define __LOCK_EXCEPTION_H__

// THE LOCKS' OWN REFUSALS — what somebody else holds, and the file the holds are kept in.
//
// Same division as the session's and the query engine's (session/sessionException.h, query/queryException.h):
// the TYPE says WHO refused, the Kind says what about it. Concurrent-write protection failures surfaced by
// the Write-time DataVersion check or the DB-side row-lock acquisition, and the lock manager's own.
// See docs/private/record-locks.md.

#include "backend/backend_exception.h"

class BACKEND_API ibBackendLockException : public ibBackendException {
public:
	enum class Kind {
		// DataVersion stored on the row does not match the version
		// the caller loaded — somebody else wrote between this
		// caller's Read and Write. UI: "Object was changed by
		// another user, please reload".
		VersionChanged,

		// SELECT ... FOR UPDATE / WITH LOCK acquisition timed out
		// or returned a NOWAIT lock-conflict. UI: "Object is being
		// edited by another user, try again later".
		RowLockTimeout,

		// A lock-file acquire failed — another owner holds a
		// conflicting lock on the same (namespace, key). Long-held
		// pessimistic lock (an object's own, a LOCK's, a write's).
		// UI: "Object is locked by user X".
		LockConflict,

		// …and that session waits for a lock this one holds: neither
		// can go on, so the one asking is refused at once rather than
		// after the wait (ibLockManager::WaitsForItself). Run again.
		Deadlock,

		// The lock file refused, not a holder: it cannot be opened, read or written, another process kept it past
		// the wait, it has no free slot for another owner, or a batch was asked of a namespace it did not name.
		LockFile,

		// A key that cannot be held: a value of a type a key does not take, or longer than the file keeps.
		UnsupportedKey,

		// The base has no lock manager to ask.
		NoManager,
	};

	Kind GetKind() const { return m_kind; }

	// Identity of the session/user blocking us. Populated only on
	// Kind::LockConflict and Kind::Deadlock — empty for VersionChanged / RowLockTimeout.
	// Soft-lock UI uses this to render the form-caption badge without
	// parsing the message string.
	const ibString& GetBlockingUser() const { return m_blockingUser; }
	const ibString& GetObjectName()   const { return m_objectName; }

	// Throw a VersionChanged kind. Message is formatted as
	// "<objectSynonym>: data version changed (expected <expected>,
	// found <actual>)" — caller may show the synonym to user, the
	// version strings are diagnostic-only.
	[[noreturn]] static void VersionChangedThrow(const ibString& objectSynonym,
	                                              const ibString& expected,
	                                              const ibString& actual);

	// Throw a RowLockTimeout kind. Message includes the synonym; the
	// DB driver-level reason (timeout / NOWAIT conflict) is logged
	// via the ibBackendException::ProcessError chain.
	[[noreturn]] static void RowLockTimeoutThrow(const ibString& objectSynonym);

	// Throw a LockConflict kind. Used by ibLockManager::Acquire when
	// another owner holds a conflicting lock on the same
	// (namespace, key). The message names what is locked, who holds it
	// (a user, else the program on its computer) and since when, and
	// what frees it — the UI surfaces it directly.
	[[noreturn]] static void LockConflictThrow(const ibString& objectName,
	                                            const ibString& blockingUser,
	                                            const ibDateTime& since);
	// Throw a Deadlock kind — the holder waits for this session (ibLockManager::Acquire).
	[[noreturn]] static void DeadlockThrow(const ibString& objectName,
	                                        const ibString& blockingUser);
	// Throw any other kind, with the message as the caller said it.
	[[noreturn]] static void Throw(Kind kind, const ibString& message);

private:
	ibBackendLockException(Kind kind, const ibString& msg)
		: ibBackendException(msg), m_kind(kind) {}
	ibBackendLockException(Kind kind, const ibString& msg,
	                       const ibString& objectName,
	                       const ibString& blockingUser)
		: ibBackendException(msg), m_kind(kind),
		  m_objectName(objectName), m_blockingUser(blockingUser) {}
	Kind m_kind;
	ibString m_objectName;
	ibString m_blockingUser;
};

#endif
