#include "backend/lock/lockException.h"

// Thrown by value, caught by const reference (project convention).

void ibBackendLockException::VersionChangedThrow(const ibString& objectSynonym,
                                                  const ibString& expected,
                                                  const ibString& actual)
{
	const ibString msg = ibString::Format(
		_("%s: data was changed by another user. Please reload (expected version %s, found %s)."),
		objectSynonym, expected, actual);
	throw ibBackendLockException(Kind::VersionChanged, msg);
}

void ibBackendLockException::RowLockTimeoutThrow(const ibString& objectSynonym)
{
	const ibString msg = ibString::Format(
		_("%s is currently being edited by another user. Please try again."),
		objectSynonym);
	throw ibBackendLockException(Kind::RowLockTimeout, msg);
}

// ⭐ WHAT, WHO, SINCE WHEN, AND WHAT FREES IT. It said "<guid> is locked by another session." - an identity nobody
// knows, and no holder a person could find (a session without a user has no name): a lock met while loading a demo base
// over MCP could not be traced to the window holding it (2026-11-19). The holder is a user, or the program on its
// computer; what frees a lock is its holder letting it go, or its session ended. (It said "open for editing … closed
// there" — a form's words, in an engine that knows no form, read over a LOCK's wait and a write's too, 2026-11-26.)
void ibBackendLockException::LockConflictThrow(const ibString& objectName,
                                                const ibString& blockingUser,
                                                const ibDateTime& since)
{
	const ibString holder = blockingUser.IsEmpty() ? ibString(_("another session")) : blockingUser;
	const ibString msg = since.IsEmpty()
		? ibString::Format(
			_("%s is locked by %s. It is free when that session lets it go or ends."),
			objectName, holder)
		: ibString::Format(
			_("%s is locked by %s since %s. It is free when that session lets it go or ends."),
			objectName, holder, since.ToString());
	throw ibBackendLockException(Kind::LockConflict, msg, objectName, blockingUser);
}

// …AND WHY NOT WAITED: the holder waits for this session, so the wait would end only at its timeout, in both.
void ibBackendLockException::DeadlockThrow(const ibString& objectName, const ibString& blockingUser)
{
	const ibString holder = blockingUser.IsEmpty() ? ibString(_("another session")) : blockingUser;
	const ibString msg = ibString::Format(
		_("%s is locked by %s, which waits for a lock this session holds: neither could go on, so this one is "
		  "refused. Run it again."),
		objectName, holder);
	throw ibBackendLockException(Kind::Deadlock, msg, objectName, blockingUser);
}

void ibBackendLockException::Throw(Kind kind, const ibString& message)
{
	throw ibBackendLockException(kind, message);
}
