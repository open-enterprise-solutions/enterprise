#ifndef __IB_DATABASE_CONNECTION_HOLDER_H__
#define __IB_DATABASE_CONNECTION_HOLDER_H__

// ibDatabaseConnectionHolder — identity tag for "something that can
// reserve a database connection across thread boundaries".
//
// The runtime holder today is ibSession; the pool keys its
// active-transaction reservation map on this base pointer so the
// pool / databaseLayer don't pull in session.h, and so future non-
// session holders (compute-server batch runner, daemon job scope)
// can plug in without growing ibSession.
//
// Reservation storage lives in ibConnectionPool — see
// Reserve/Release/GetReserved on the pool. The layer caches a
// weak_ptr to the holder that owns its current TX so a layer
// returned via shared_from_this() can be cross-checked against
// the pool's map.

#include "backend/backend.h"

#include <chrono>
#include <memory>
#include <set>
#include <vector>
#include <functional>

class ibDatabaseLayer;

class BACKEND_API ibDatabaseConnectionHolder {
public:
	virtual ~ibDatabaseConnectionHolder() = default;

	// ⭐ THE POOL THIS HOLDER TAKES ITS CONNECTIONS FROM — its base's, reached once down the chain and kept
	// (docs/private/multi-base-process.md): a session's is bound by the registry that makes it (session →
	// registry → base → pool), the registry's own by the registry. A holder nobody names — the db_query
	// channel's per-thread one — takes the current base's pool, through the session.
	void SetPool(class ibConnectionPool* pool) { m_pool = pool; }
	class ibConnectionPool* GetPool() const;   // defined in connectionPool.cpp

	// Single entry point: returns a usable conn for this holder.
	// Resolution chain:
	//   1. TX-pinned conn (BeginTransaction not yet committed/rollbacked)
	//   2. Scope-bound conn (live ibConnectionScope on this holder)
	//   3. The one a previous call was given, while it is still nobody
	//      else's; else a fresh Checkout from the pool, remembered for
	//      this holder. It is the caller's while the returned pointer
	//      lives, and this holder's while a transaction, a statement or
	//      a cursor lives on it — then it goes back to the pool.
	//
	// ⭐ REMEMBERED, NOT HELD (2026-12-31). It used to be bound to the
	// holder for the holder's life, and a session that once asked anything
	// this way — "is the base open", before a register's reading — kept a
	// connection until its user left: the thirty-third user of a server
	// waited half a minute and was refused, with every connection idle.
	//
	//   if (auto conn = ibSession::Current()->EnsureConnection()) {
	//       conn->RunQuery(...);
	//   }
	//
	// Defined out-of-line in connectionPool.cpp where the pool's
	// header is in scope. Returns nullptr only if the pool is not
	// initialised.
	//
	// `wait` bounds step 3 only — the first two answer from what this holder
	// already reserved, where there is nothing to wait for. Zero means the pool's
	// own default (ibConnectionPool::kCheckoutTimeout), which is the right answer
	// for work somebody started and is waiting on. Work that merely SERVES
	// somebody names a shorter one: a rented run reads one portion for a form that
	// already has rows on screen, and a half-minute stall there is worse than an
	// answer of "not now" (the pool throws its "exhausted" error instead).
	std::shared_ptr<ibDatabaseLayer> EnsureConnection(
		std::chrono::milliseconds wait = std::chrono::milliseconds::zero());

	// Fresh conn from the pool — wrapped Checkout, NOT bound to this
	// holder. The returned shared_ptr's deleter releases the entry
	// back to the pool when the caller drops the last reference. Use
	// for work that must run on a separate conn from this holder's
	// current TX/scope (e.g. session running parallel side queries
	// while its main TX stays open):
	//
	//   auto fresh = ibSession::Current()->AcquireFreeConnection();
	//   fresh->RunQuery(...);                  // independent of session's TX
	//   // fresh drops at scope end → pool repark
	//
	// Returns nullptr if the pool is saturated / not initialised.
	std::shared_ptr<ibDatabaseLayer> AcquireFreeConnection() const;

	// Convenience: return an ibConnectionScope bound to this holder.
	// Equivalent to `ibConnectionScope(this)`. Lets call sites stay
	// short — `auto scope = ibSession::Current()->OpenConnectionScope();`
	// (via session façade).
	class ibConnectionScope OpenConnectionScope();

	// The session's cancel (ibSession::Cancel), passed to its connections — its transaction pin and its scope
	// binding — from any thread (ibDatabaseLayer::Cancel): a cancelled session stops the statement it is
	// waiting on instead of waiting for it to end. Nothing bound, nothing to do; nothing is checked out.
	// Defined in connectionPool.cpp beside EnsureConnection.
	void Cancel();

	// Whether a transaction is open on what this holder holds — the same two connections, read as Cancel reads them:
	// one a transaction is pinned to, and the one bound to it, on which a transaction its queries began runs while
	// pinned to the thread's channel (ibConnectionPool::SetActiveTxConnection). Nothing is checked out.
	bool IsActiveTransaction();

	// --- DDL/DML barrier state (the current restructuring save) -----------------------------------
	// The state lives here, not in process-wide statics, because the barrier is tied to THIS holder's
	// connection / transaction — so the SEVERAL ibSchemaBuilder instances of one save (Reset /
	// per-table Execute / Flush) share one home through the holder they run on. ibSchemaBuilder owns
	// the logic; the holder only stores. (query/provider/database/structure/schemaBuilder.h)
	//
	// ⭐⭐ TWO SETS, BECAUSE TWO DIFFERENT QUESTIONS ARE ASKED — and answering both from one set is
	// how the compensation came to DROP live tables. The barrier's DEFERRAL asks "did this save
	// change what the table LOOKS like" (created, or given / dropped / retyped a column — a rebuild
	// reading a column added three statements earlier is refused exactly like a write into a
	// just-created table, so the wide set is the right answer there). The COMPENSATION asks the
	// narrower "did this save CREATE it" — those are the only tables it may drop wholesale. When the
	// shape question widened the single set, the compensation kept reading it as the created list,
	// and a failed second phase dropped a table that had merely gained a column — with its data.
	std::set<ibString>&                 DdlCreatedTables()  { return m_ddlCreated; }   // created by THIS save
	std::set<ibString>&                 DdlShapedTables()   { return m_ddlShaped; }    // shape changed (deferral)
	std::vector<std::function<bool()>>& DdlDeferredWrites() { return m_ddlDeferred; }

	// The compensation ledger: for every DDL the first commit ran on a PRE-EXISTING object, the
	// INVERSE action (drop the added column, re-add the dropped one from its recorded shape, restore
	// the altered type), appended in execution order and replayed in REVERSE when the second phase
	// fails. Built from the statements this save itself issued — never from reading the database.
	std::vector<std::function<void(const std::shared_ptr<ibDatabaseLayer>&)>>& DdlUndoActions() { return m_ddlUndo; }

protected:
	class ibConnectionPool* m_pool = nullptr;

private:
	std::set<ibString>                 m_ddlCreated;
	std::set<ibString>                 m_ddlShaped;
	std::vector<std::function<bool()>> m_ddlDeferred;
	std::vector<std::function<void(const std::shared_ptr<ibDatabaseLayer>&)>> m_ddlUndo;
};

// ibSingleConnectionHolder — generic empty holder. The OES runtime
// uses one per-thread instance as the db_query channel
// (ibConnectionPool::ThreadHolder); subsystems that need an
// alternate non-session channel (parallel isolation, dedicated
// quota) instantiate their own static instance and pass its address
// to ibConnectionScope(&customHolder).
//
// Self-cleaning: the dtor releases any pool registrations (TX pin
// and scope binding) keyed on this holder. Process-shutdown teardown
// of the singleton runs after the pool is gone, so the dtor's
// release is a no-op then.
class BACKEND_API ibSingleConnectionHolder : public ibDatabaseConnectionHolder {
public:
	ibSingleConnectionHolder();
	~ibSingleConnectionHolder() override;
};

#endif
