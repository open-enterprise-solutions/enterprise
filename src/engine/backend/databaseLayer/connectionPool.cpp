#include "connectionPool.h"

#include "core/fiber/fiberLocals.h"
#include "backend/appData.h"
#include "backend/appHost.h"             // Holds — is a holder's pool still standing
#include "backend/databaseLayer/databaseLayerException.h"   // ibBackendDatabaseException on pool-exhaustion timeout
#include "connectionHolder.h"
#include "connectionScope.h"
#include "databaseLayer.h"
#include "databaseProfiler.h"   // what a checkout cost the database, told to a measurement

namespace {

// The pool pins a connection by the holder's ADDRESS. A fiber parked on
// this thread must not share that address with the session that runs
// next, or the parked question's transaction would be the next session's.
thread_local ibDatabaseConnectionHolder* t_activeHolder = nullptr;

struct ibRegisterHolderLocal {
	ibRegisterHolderLocal()
	{
		ibFiberLocals::RegisterPerFiber(
			[]() -> void* { return new ibSingleConnectionHolder; },
			[](void* p) { delete static_cast<ibSingleConnectionHolder*>(p); },
			[](void* p) { t_activeHolder = static_cast<ibDatabaseConnectionHolder*>(p); });
	}
} s_registerHolderLocal;

// WHAT A CHECKOUT COST THE DATABASE, told to a database measurement while one runs (databaseProfiler.h) as the steps of
// a transaction are — as statements of their own (Max, 2026-11-15): a connection opened (CONNECT) and the wait while
// every one was busy (WAIT FOR A FREE CONNECTION), under the query or the line that asked. Told as the checkout
// returns or refuses, once the pool's lock is let go: declared before the lock, it is gone after it.
struct ibCheckoutClock {
	const bool                             m_measured = ibDatabaseProfiler::IsRunning();
	std::shared_ptr<const ibDatabaseLayer> m_db;   // the pool's source, held — a shutdown meanwhile drops only the pool's
	ibDatabaseProfiler::ibClock::duration  m_connect{};
	ibDatabaseProfiler::ibClock::duration  m_wait{};

	~ibCheckoutClock()
	{
		try {
			if (m_connect > ibDatabaseProfiler::ibClock::duration::zero())
				ibDatabaseProfiler::Sql(m_db.get(), ibT("CONNECT"), m_connect, 0, {}, {});
			if (m_wait > ibDatabaseProfiler::ibClock::duration::zero())
				ibDatabaseProfiler::Sql(m_db.get(), ibT("WAIT FOR A FREE CONNECTION"), m_wait, 0, {}, {});
		}
		catch (...) {}
	}
};

} // namespace

ibDatabaseConnectionHolder* ibConnectionPool::ThreadHolder()
{
	// Per-thread holder identity for non-session db_query / default
	// ibConnectionScope() calls. Each thread gets its own reservation key,
	// so concurrent db_query work from different threads acquires
	// independent pool connections rather than serialising on one singleton.
	// Block-local thread_local static guarantees zero-init on first use per
	// thread, no global ctor ordering. A fiber installs its own holder in
	// t_activeHolder; the scheduler leaves that null and uses this one.
	static thread_local ibSingleConnectionHolder ts_holder;
	if (t_activeHolder != nullptr)
		return t_activeHolder;
	return &ts_holder;
}

ibDatabaseConnectionHolder* ibConnectionPool::CurrentHolder()
{
	// db_query channel only — per-thread holder. Sessions have their
	// own channel via session->Holder() (called explicitly by ses_query
	// or by ibConnectionScope(session->Holder())). No implicit session
	// routing here; mixing the two channels would couple db_query's
	// ad-hoc per-statement semantics with the session's long-lived
	// holder.
	return ThreadHolder();
}

void ibConnectionPool::SetActiveTxConnection(std::shared_ptr<ibDatabaseLayer> conn)
{
	if (!conn) return;
	// ⭐ PINNED IN THE BASE THE TRANSACTION RUNS IN — the layer's own pool: one layer, one pool, one base, one
	// DBMS. Not "the current base": that is the thread's, another base's or none — a registry thread ending a
	// session works for none, and asking it threw on every session close (2026-10-01, appserver on Ctrl+C).
	auto* pool = conn->GetPool();
	if (pool == nullptr) return;
	// ⭐⭐ A TRANSACTION TAKES THE CALLING THREAD'S db_query CHANNEL — UNLESS SOMEBODY IS ALREADY IN IT.
	//
	// Capturing the channel is the point of the pin, and it is what makes a session's transaction
	// mean what a person expects: `db_query` reads inside it — the AOT cache, an information
	// register's slice, anything through the L2/L3 door — see the rows that transaction has written
	// and not the rows it replaced. Pin it elsewhere and a run stops seeing its own writes.
	//
	// 🛑⭐⭐ BUT THE CHANNEL IS NOT FREE FOR THE TAKING, AND THAT IS THE WHOLE DEFECT THIS CARRIES.
	// `CurrentHolder()` is a thread_local singleton and therefore NEVER null, so this used to pin
	// EVERY transaction on EVERY connection to the calling thread — including a subsystem with a
	// private holder of its own. The lock manager wrote `sys_lock` on a dedicated connection,
	// deliberately, so its rows are visible to other sessions; its short transaction reserved the
	// thread's channel on the way in and RELEASED IT on the way out, taking with it the pin of the
	// long-running transaction that was already there.
	//
	// ⭐ MEASURED 2026-09-07, and it deadlocked a run against itself. A background job posting
	// documents holds ONE transaction for the whole run (jobRunByteCode.cpp). Posting the first
	// document takes a pessimistic lock; that lock's own commit cleared the run's pin, so every later
	// `db_query` left the run's transaction for a fresh pooled connection. The bytecode cache is such
	// a caller: on the second document it could no longer see the row it had written itself, called
	// that a miss, and re-inserted the same primary key — which Firebird made wait for the
	// uncommitted row held by the run's own transaction, which was waiting on that insert. Nothing
	// failed, nothing was logged; the job simply stopped, one document in.
	//
	// ⚠ THE FIRST FIX WENT TOO FAR — it put the connection's own holder FIRST, which stopped the
	// theft and also stopped a session's transaction from ever capturing the channel, since a session
	// connection is scope-bound to the session's holder. Measured within the hour, the same way: a
	// run wrote a rate into an information register and the slice read back the previous one, while a
	// plain query in the same run saw the new row. Two readers of one transaction disagreeing is
	// worse than the deadlock, because it answers.
	//
	// So the rule is OCCUPANCY, not ownership: take the thread's channel when it is free, and step
	// aside onto your own holder when another connection is already in it.
	ibDatabaseConnectionHolder* holder = CurrentHolder();
	if (holder != nullptr) {
		const std::shared_ptr<ibDatabaseLayer> taken = pool->GetReservedTx(holder);
		if (taken && taken != conn)
			holder = nullptr;   // somebody else's transaction owns this channel — do not evict it
	}
	if (holder == nullptr) {
		if (auto* own = conn->GetHolder()) holder = own;
		else                               holder = pool->FindBoundHolder(conn);
	}
	if (holder == nullptr) return;
	pool->ReserveTx(holder, std::move(conn));
}

void ibConnectionPool::ClearActiveTxConnection(const std::shared_ptr<ibDatabaseLayer>& conn)
{
	if (conn == nullptr) return;
	auto* pool = conn->GetPool();   // the one it was pinned in
	if (pool == nullptr) return;
	// The holder that pinned this layer is the source of truth — set
	// by ReserveTx, cleared by ReleaseTx. Read it before calling
	// release (ReleaseTx will null it out).
	if (auto* h = conn->GetHolder())
		pool->ReleaseTx(h);
}

ibDatabaseConnectionHolder* ibConnectionPool::FindBoundHolder(const std::shared_ptr<ibDatabaseLayer>& conn) const
{
	if (conn == nullptr) return nullptr;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& e : m_entries) {
		if (e.conn == conn) {
			if (e.txHolder)    return e.txHolder;
			if (e.scopeHolder) return e.scopeHolder;
			return e.remembered;
		}
	}
	return nullptr;
}

void ibConnectionPool::ReserveTx(ibDatabaseConnectionHolder* holder,
                                 std::shared_ptr<ibDatabaseLayer> conn)
{
	if (holder == nullptr || !conn) return;
	std::lock_guard<std::mutex> lock(m_mutex);
	const auto now = std::chrono::steady_clock::now();

	for (auto& e : m_entries) {
		if (e.conn == conn) {
			// Defensive: re-pin if the entry was already reserved by
			// another holder (paired Begin without Commit). Drop the
			// stale back-pointer first.
			if (e.txHolder && e.txHolder != holder && e.conn)
				e.conn->m_holder = nullptr;
			e.txHolder  = holder;
			e.startedAt = now;
			conn->m_holder = holder;
			return;
		}
	}
	// Nothing else comes here: a layer names this pool (m_pool) only while its entry is in it.
}

void ibConnectionPool::ReleaseTx(ibDatabaseConnectionHolder* holder)
{
	if (holder == nullptr) return;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& e : m_entries) {
		if (e.txHolder == holder) {
			if (e.conn) e.conn->m_holder = nullptr;
			e.txHolder  = nullptr;
			e.startedAt = {};
			e.lastUsed  = std::chrono::steady_clock::now();
			// Available again iff nothing else still holds the entry.
			if (e.IsFree())
				m_cv.notify_one();
			return;
		}
	}
}

std::shared_ptr<ibDatabaseLayer> ibConnectionPool::GetReservedTx(
	ibDatabaseConnectionHolder* holder) const
{
	if (holder == nullptr) return nullptr;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& e : m_entries) {
		if (e.txHolder == holder)
			return e.conn;
	}
	return nullptr;
}

void ibConnectionPool::ReleaseAll(ibDatabaseConnectionHolder* holder)
{
	if (holder == nullptr) return;

	// Take every conn keyed on this holder before clearing the
	// reservations — we'll close statements/result sets after dropping
	// the pool lock so driver calls don't run under m_mutex.
	//
	// ⭐ TAKEN AS A CALLER TAKES ONE, and given back when all of it is closed. Let go with the reservations, it was the next
	// person's at once, and the closing below closed the statement they had just begun: a server fell as two people left
	// and sixteen came (2026-12-31).
	std::vector<std::shared_ptr<ibDatabaseLayer>> conns;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& e : m_entries) {
			if ((e.txHolder == holder || e.scopeHolder == holder || e.remembered == holder) && e.conn) {
				++e.inUse;
				conns.push_back(WrapHandout(e.conn));
			}
			if (e.remembered == holder)
				e.remembered = nullptr;
		}
	}

	ReleaseTx(holder);
	UnbindScopeHolder(holder);

	// Close any result sets / prepared statements the holder left
	// behind on its conn. Layers are returned to the idle pool after
	// release; the next checkout must not inherit dangling cursors or
	// pending statements from the previous user.
	for (auto& c : conns) {
		if (!c) continue;
		try { c->CloseResultSets(); } catch (...) { /* swallowed: cleanup before reparking conn — driver error here would otherwise leak into the next checkout */ }
		try { c->CloseStatements(); } catch (...) { /* swallowed: same as above */ }

		// ⚠ AND THE TRANSACTION IS LEFT ALONE. Rolling it back here was tried on 2026-08-14 and
		// REVERTED the same hour: releasing a holder is not the same event as finishing the work.
		// A writer that hands its connection back before its own commit — an ordinary object write —
		// had its transaction rolled out from under it, so the value went in and came back empty on
		// the next read, with nothing reported anywhere.
		//
		// The inherited-transaction problem this was aimed at is answered where it actually belongs:
		// Checkout refuses to hand out a connection that still has one (see there). That keeps the
		// next owner safe without deciding, from here, that somebody else's work is unwanted.
	}
}

void ibConnectionPool::Discard(ibDatabaseConnectionHolder* holder)
{
	if (holder == nullptr) return;

	std::shared_ptr<ibDatabaseLayer> conn;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
			if (it->scopeHolder != holder)
				continue;
			if (it->conn != m_source)
				conn = it->conn;   // the source is not closed: every clone is made from it
			if (it->conn) {
				it->conn->m_holder = nullptr;
				it->conn->m_pool   = nullptr;
			}
			m_entries.erase(it);
			m_cv.notify_one();   // one place fewer: a Checkout waiting at the ceiling may clone
			break;
		}
	}
	// Closed after the lock, as ReleaseAll closes what a holder left: no driver call under m_mutex.
	if (conn) {
		try { if (conn->IsOpen()) conn->Close(); }
		catch (...) { /* swallowed: a scope's unwinding comes here (ibMemorySpace) — a refused close goes with the connection */ }
	}
}

ibSingleConnectionHolder::ibSingleConnectionHolder() = default;

ibSingleConnectionHolder::~ibSingleConnectionHolder()
{
	// Self-clean on dtor — covers static instance teardown at process
	// exit and stack-local scope unwind. ReleaseAll is idempotent:
	// no-op if this holder never reserved anything.
	//
	// ⚠ ITS OWN POOL ONLY WHILE ITS BASE STANDS — a session can outlive its base on the way out (a window
	// destroyed late), and then there is nothing to release into; the process is asked, the pool is not
	// touched.
	ibConnectionPool* const pool = m_pool != nullptr
		? (ibApplicationHost::HasPool(m_pool) ? m_pool : nullptr)
		: GetPool();
	if (pool != nullptr)
		pool->ReleaseAll(this);
}

ibConnectionPool* ibDatabaseConnectionHolder::GetPool() const
{
	// The unnamed holder asks the way that cannot throw (not `required`): it is asked from destructors and
	// from a scope's unwinding too. The db_query door itself still refuses a thread that named no base.
	return m_pool != nullptr ? m_pool : ibApplicationInstance::GetConnectionPool(ibApplicationInstance::Get(false));
}

ibConnectionScope ibDatabaseConnectionHolder::OpenConnectionScope()
{
	return ibConnectionScope(this);
}

std::shared_ptr<ibDatabaseLayer> ibDatabaseConnectionHolder::AcquireFreeConnection() const
{
	// Plain Checkout — no holder binding. The wrapped shared_ptr's
	// deleter parks the entry back in the pool when the caller drops
	// the last reference. Side-channel for work that must NOT join
	// the holder's current TX (parallel side query, async refresh).
	auto* pool = GetPool();
	return pool != nullptr ? pool->Checkout() : nullptr;
}

std::shared_ptr<ibDatabaseLayer> ibDatabaseConnectionHolder::EnsureConnection(
	std::chrono::milliseconds wait)
{
	auto* pool = GetPool();
	if (pool == nullptr) return nullptr;
	// 1. TX-pinned > 2. scope-bound or remembered > 3. fresh Checkout + remember.
	// Single entry point — replaced the old read-only GetConnection.
	// Remembering ensures multi-statement runtime paths share one conn:
	// without it, every call would Checkout a new conn and live result
	// sets on a previously-Acquired conn would leak (entry returned to
	// pool while busy → next Checkout skips → grows pool → deadlocks).
	//
	// `wait` reaches only the third step — the first two answer from what this
	// holder already holds, where there is nothing to wait for.
	if (auto tx = pool->GetReservedTx(this)) return tx;
	if (auto scope = pool->GetScopeConn(this)) return scope;
	auto conn = pool->Checkout(wait > std::chrono::milliseconds::zero()
		? wait : std::chrono::milliseconds(ibConnectionPool::kCheckoutTimeout));
	if (conn) pool->RememberHolder(this, conn);
	return conn;
}

void ibDatabaseConnectionHolder::Cancel()
{
	auto* pool = GetPool();
	if (pool == nullptr) return;
	// Read under the pool's lock, cancelled outside it — a driver call never runs under m_mutex.
	const std::shared_ptr<ibDatabaseLayer> tx    = pool->GetReservedTx(this);
	const std::shared_ptr<ibDatabaseLayer> scope = pool->GetScopeConn(this);
	ibJournalInfo(ibT("cancel"), ibT("cancelling the holder's connections: transaction %s, scope %s"),
		tx ? ibT("bound") : ibT("none"), scope ? (scope == tx ? ibT("(the same)") : ibT("bound")) : ibT("none"));
	if (tx)
		tx->Cancel();
	if (scope && scope != tx)
		scope->Cancel();
}

bool ibDatabaseConnectionHolder::IsActiveTransaction()
{
	auto* pool = GetPool();
	if (pool == nullptr) return false;
	const std::shared_ptr<ibDatabaseLayer> tx    = pool->GetReservedTx(this);
	const std::shared_ptr<ibDatabaseLayer> scope = pool->GetScopeConn(this);
	return (tx && tx->IsActiveTransaction()) || (scope && scope->IsActiveTransaction());
}

void ibConnectionPool::BindScopeHolder(ibDatabaseConnectionHolder* holder,
                                       std::shared_ptr<ibDatabaseLayer> conn)
{
	if (holder == nullptr || !conn) return;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& e : m_entries) {
		if (e.conn == conn) {
			// First-bind wins — nested ibConnectionScope ctors observe
			// scopeHolder!=nullptr and inherit instead of attempting to
			// rebind. The outermost scope's dtor calls Unbind.
			if (e.scopeHolder == nullptr)
				e.scopeHolder = holder;
			return;
		}
	}
}

void ibConnectionPool::UnbindScopeHolder(ibDatabaseConnectionHolder* holder)
{
	if (holder == nullptr) return;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& e : m_entries) {
		if (e.scopeHolder == holder) {
			e.scopeHolder = nullptr;
			if (e.IsFree())
				m_cv.notify_one();
			return;
		}
	}
}

std::shared_ptr<ibDatabaseLayer> ibConnectionPool::GetScopeConn(
	ibDatabaseConnectionHolder* holder)
{
	if (holder == nullptr) return nullptr;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& e : m_entries) {
		if (e.scopeHolder == holder)
			return e.conn;
	}
	for (auto& e : m_entries) {
		if (e.remembered == holder && e.conn) {
			++e.inUse;
			return WrapHandout(e.conn);
		}
	}
	return nullptr;
}

void ibConnectionPool::RememberHolder(ibDatabaseConnectionHolder* holder,
                                      const std::shared_ptr<ibDatabaseLayer>& conn)
{
	if (holder == nullptr || !conn) return;
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& e : m_entries) {
		if (e.conn == conn) {
			e.remembered = holder;
			return;
		}
	}
}

std::shared_ptr<ibDatabaseLayer> ibConnectionPool::GetDatabaseLayer()
{
	// `db_query` macro target — always ThreadHolder. Resolution is fixed to
	// the calling thread's own reservation key:
	//   1. TX-pinned conn  (ThreadHolder's BeginTransaction)
	//   2. Scope-bound conn (ThreadHolder's outer ibConnectionScope)
	//   3. Primary fallback (m_source)
	// Session-aware work uses session->Holder() directly (ses_query) and
	// never goes through CurrentHolder — pool stays holder-agnostic.
	auto* pool = ibApplicationInstance::GetConnectionPool();
	if (pool == nullptr) return nullptr;
	auto* holder = ThreadHolder();
	if (auto txConn = pool->GetReservedTx(holder))
		return txConn;
	if (auto scopeConn = pool->GetScopeConn(holder))
		return scopeConn;
	return pool->m_source;
}

ibConnectionScope ibConnectionPool::GetFreeConnection()
{
	// The full priority chain (TX > scope > Checkout) is implemented
	// inside ibConnectionScope's default ctor. Returning the scope
	// directly lets callers write the natural RAII form
	// `ibConnectionScope scope = GetFreeConnection()` without an
	// intermediate shared_ptr round-trip. Mandatory copy elision
	// means no move actually happens for prvalue returns.
	return ibConnectionScope();
}


ibConnectionPool::ibConnectionPool(ib::AppDataCtorToken owner)
	: m_applicationInstance(owner.GetApplicationInstance()) {}

ibConnectionPool::~ibConnectionPool()
{
	// Call Shutdown defensively in case the owner forgot to. No-op
	// after an explicit Shutdown.
	Shutdown();
}

void ibConnectionPool::Init(std::shared_ptr<ibDatabaseLayer> primary, std::size_t maxSize, std::size_t minIdle)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& e : m_entries) {
		if (e.conn) { e.conn->m_holder = nullptr; e.conn->m_pool = nullptr; }
	}
	m_entries.clear();
	m_source   = primary;
	m_maxSize  = maxSize;
	m_minIdle  = minIdle;
	const auto now = std::chrono::steady_clock::now();
	if (primary) {
		// Master is the first entry and the seed for Clone(). Marked
		// idle (no holder, not in-use) so the earliest Checkout hands
		// it out directly rather than paying a Clone() cost.
		primary->m_pool = this;
		ibConnectionEntry e;
		e.conn     = primary;
		e.lastUsed = now;
		m_entries.push_back(std::move(e));
	}
	// Pre-warm — Clone() up to minIdle additional conns so light bursts
	// don't pay the Open cost. An application server passes minIdle high
	// enough to absorb typical concurrency (PickConnectionMinIdle); a file
	// base passes 2 (registry write conn + script thread), so the loop
	// below clones exactly one extra connection at Init.
	while (m_entries.size() < m_minIdle && m_entries.size() < m_maxSize) {
		std::shared_ptr<ibDatabaseLayer> conn = primary ? primary->Clone() : nullptr;
		if (conn == nullptr) break;
		conn->m_pool = this;
		ibConnectionEntry e;
		e.conn     = std::move(conn);
		e.lastUsed = now;
		m_entries.push_back(std::move(e));
	}
	m_shutdown = false;
	m_cv.notify_all();
}

void ibConnectionPool::Shutdown()
{
	std::unique_lock<std::mutex> lock(m_mutex);
	m_shutdown = true;

	// Explicitly Close() every conn before dropping our shared_ptrs —
	// drivers don't always Close in their dtor (some only release
	// native handles on explicit Close). Outstanding hand-outs are a
	// separate concern: their lambda-captured ref keeps the layer
	// alive until the caller drops it; the deleter then sees
	// m_shutdown and just lets the captured sp die with the lambda.
	for (auto& e : m_entries) {
		if (e.conn) {
			e.conn->m_holder = nullptr;
			e.conn->m_pool   = nullptr;   // a hand-out still alive must not reach a pool that is going away
			try { if (e.conn->IsOpen()) e.conn->Close(); }
			catch (...) { /* swallowed: shutdown-time Close failures (e.g. Firebird isc_io_error on already-disconnected DB) must not propagate from this destructor-style path — see ~ibApplicationInstance → Shutdown chain; an unhandled throw here lands in std::terminate during process exit. */ }
		}
	}
	m_entries.clear();

	if (m_source && m_source->IsOpen()) {
		try { m_source->Close(); }
		catch (...) { /* swallowed: same rationale as the pool loop above — source close failure on shutdown is unrecoverable and never worth aborting the process for. */ }
	}
	m_source.reset();

	m_cv.notify_all();
}

std::shared_ptr<ibDatabaseLayer> ibConnectionPool::Checkout(std::chrono::milliseconds wait)
{
	ibCheckoutClock measured;
	// Closed on every way out, after the mutex is let go: declared before it (ReapStaleLocked).
	struct ibStaleConnections {
		std::vector<std::shared_ptr<ibDatabaseLayer>> m_taken;
		~ibStaleConnections() {
			for (const std::shared_ptr<ibDatabaseLayer>& conn : m_taken) {
				try { if (conn->IsOpen()) conn->Close(); }
				catch (...) { /* it is nobody's by now, and a refusal to close it is no failure of the caller's */ }
			}
		}
	} stale;
	std::unique_lock<std::mutex> lock(m_mutex);
	const auto deadline = std::chrono::steady_clock::now() + wait;
	while (true) {
		if (m_shutdown || !m_source)
			return nullptr;

		// Reap stale idle entries before serving — keeps the pool from
		// holding onto idle conns that haven't been touched in a while
		// once load drops back below minIdle.
		ReapStaleLocked(stale.m_taken);

		// Linear scan for an available entry — small N (m_maxSize is
		// typically low double-digits). Walk from back to front so the
		// hottest (most recently parked) entry is served first.
		// ⭐⭐ AND NOT ONE THAT STILL HAS A TRANSACTION OPEN. `txHolder` says the pool KNOWS about a
		// transaction; it says nothing about one opened straight on the layer (bare db_query, a path
		// that returned without closing, a refused commit before it was made to roll back). Handing
		// such a conn out gives the next caller somebody else's transaction: its own BeginTransaction
		// merely nests (depth 2), its Commit only decrements, and its DDL is never made durable —
		// which is exactly the shape the restructuring trace showed on 2026-08-14, where a deferred
		// phase could not see tables its own apply had just created ("Table unknown").
		//
		// A conn in that state is not idle, whatever the bookkeeping says. Leave it where it is: the
		// owner will finish it, or the reaper will drop it — but nobody else gets to inherit it.
		for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
			if (it->IsFree() && !it->conn->IsActiveTransaction()) {
				it->inUse      = 1;
				it->remembered = nullptr;   // the taker's now, whoever it was remembered for
				it->lastUsed = std::chrono::steady_clock::now();
				return WrapHandout(it->conn);
			}
		}

		if (m_entries.size() < m_maxSize) {
			const auto connecting = measured.m_measured ? ibDatabaseProfiler::ibClock::now() : ibDatabaseProfiler::ibClock::time_point();
			std::shared_ptr<ibDatabaseLayer> sp = m_source->Clone();
			if (measured.m_measured) {
				measured.m_db       = m_source;
				measured.m_connect += ibDatabaseProfiler::ibClock::now() - connecting;
			}
			if (sp == nullptr)
				return nullptr;
			sp->m_pool = this;
			ibConnectionEntry e;
			e.conn     = sp;
			e.inUse    = 1;
			e.lastUsed = std::chrono::steady_clock::now();
			m_entries.push_back(std::move(e));
			return WrapHandout(std::move(sp));
		}
		// Saturated — every connection is busy and the pool is at m_maxSize.
		// Wait BOUNDED for a Return / ReleaseTx / Unbind / Shutdown. If the
		// deadline passes with the pool still full, fail loudly instead of
		// blocking the worker thread forever (the old wait() had no timeout —
		// a leaked or stuck borrower would hang the caller indefinitely).
		if (std::chrono::steady_clock::now() >= deadline) {
			// The wait is the CALLER'S (see Checkout's declaration), so the message
			// names the bound that actually expired rather than the default one.
			ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Timeout, ibBackendDatabaseException::Format(
				_("Database connection pool exhausted: all %d connections are busy and none became free within %d ms. Try again later or raise the pool size."),
				(int)m_maxSize, (int)wait.count()));
		}
		const auto waiting = measured.m_measured ? ibDatabaseProfiler::ibClock::now() : ibDatabaseProfiler::ibClock::time_point();
		m_cv.wait_until(lock, deadline);
		if (measured.m_measured) {
			measured.m_db    = m_source;
			measured.m_wait += ibDatabaseProfiler::ibClock::now() - waiting;
		}
	}
}

void ibConnectionPool::ReapStaleLocked(std::vector<std::shared_ptr<ibDatabaseLayer>>& stale)
{
	const auto now = std::chrono::steady_clock::now();
	std::size_t idleCount = 0;
	for (const auto& e : m_entries) {
		if (e.IsFree())
			++idleCount;
	}
	if (idleCount <= m_minIdle) return;

	for (auto it = m_entries.begin(); it != m_entries.end() && idleCount > m_minIdle; ) {
		const bool reapable = it->IsFree() && it->conn != m_source
			&& (now - it->lastUsed >= kIdleTimeout);
		if (!reapable) { ++it; continue; }
		it->conn->m_pool = nullptr;
		stale.push_back(std::move(it->conn));
		it = m_entries.erase(it);
		--idleCount;
	}
}

void ibConnectionPool::Return(std::shared_ptr<ibDatabaseLayer> conn)
{
	// Explicit Return is a convenience — dropping the last shared_ptr
	// reference has the same effect via the hand-out's deleter. Reset
	// here so the caller doesn't have to assign nullptr separately.
	conn.reset();
}

std::shared_ptr<ibDatabaseLayer> ibConnectionPool::WrapHandout(
	std::shared_ptr<ibDatabaseLayer> sp)
{
	// Hand-out shared_ptr has its OWN control block (constructed here
	// via the (raw, deleter) ctor). On drop the deleter clears the
	// entry's inUse count down so it's available for the next Checkout. The
	// closure captures `sp` by value — that strong ref keeps the layer
	// alive even if Shutdown ran while the hand-out was outstanding.
	// The raw pointer is NEVER deleted by the hand-out itself; the
	// layer's destruction is driven by the entry's shared_ptr in
	// m_entries (or, post-Shutdown, the closure-captured sp).
	ibDatabaseLayer* raw = sp.get();
	return std::shared_ptr<ibDatabaseLayer>(
		raw,
		[this, sp](ibDatabaseLayer*) {
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_shutdown) return;   // sp drops with the lambda
			for (auto& e : m_entries) {
				if (e.conn == sp) {
					--e.inUse;
					e.lastUsed = std::chrono::steady_clock::now();
					// Wake one Checkout waiter only if the entry is now
					// fully available.
					if (e.IsFree())
						m_cv.notify_one();
					return;
				}
			}
		}
	);
}

bool ibConnectionPool::IsInitialised() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return !m_shutdown && m_source != nullptr;
}

std::size_t ibConnectionPool::LiveSize() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_entries.size();
}

std::size_t ibConnectionPool::IdleSize() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	std::size_t idle = 0;
	for (const auto& e : m_entries) {
		if (e.IsFree())
			++idle;
	}
	return idle;
}

std::size_t ibConnectionPool::MaxSize() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_maxSize;
}

std::size_t ibConnectionPool::MinIdle() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_minIdle;
}
