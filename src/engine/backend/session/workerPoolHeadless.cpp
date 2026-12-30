#include "workerPoolHeadless.h"

#include "core/fiber/fiber.h"
#include "core/memory/memoryPool.h"   // ibMemoryPool::Drain — an idle worker's small blocks
#include "core/scopeGuard.h"   // ibON_BLOCK_EXIT_SET — the wait's run base, put back however it ends

#include "backend/session/session.h"   // ibSessionScope
#include "backend/backend_exception.h" // ibBackendException
#include "core/diagnostics/journal.h"

#include <algorithm>
#include <chrono>
#include <new>
#include <stdexcept>

#ifdef __IBMSW__
#include <objbase.h>   // CoInitializeEx — a worker's COM apartment
#include <deque>
#endif

namespace {

// Which session this fiber is leasing. Submit uses it to spot a
// reentrant call and run that task inline. It is fiber-scoped: while
// this fiber is parked the thread runs someone else, and the value has
// to come back as it was when the fiber resumes.
thread_local ibSession* tl_currentLease = nullptr;

// Saved and put back on every switch, and registered at static initialisation as every other slot is. The first
// pool's constructor used to register it, and a thread converted to a fiber before any pool existed sealed the set
// first: the registration aborted the process (the benches, from 2026-10-10).
struct ibRegisterLeaseLocal {
	ibRegisterLeaseLocal()
	{
		ibFiberLocals::RegisterTrivial<ibSession*>(
			[](void* dst) { *static_cast<ibSession**>(dst) = tl_currentLease; },
			[](const void* src) { tl_currentLease = *static_cast<ibSession* const*>(src); });
	}
} s_registerLeaseLocal;

// Set when this thread's pool is destroyed out from under WorkerLoop.
// The rest of the loop must not touch the pool again. A destructor that
// runs on its own worker detaches that handle; the thread then leaves
// without bookkeeping on a freed object.
thread_local bool tl_poolAbandoned = false;

// Idle worker self-exits after this much inactivity, unless it's one
// of the last kMinIdle survivors which stay alive for fast response
// on the next Submit. A worker with a parked fiber is not idle in the
// sense that matters for shutdown: it must stay to resume that fiber.
constexpr auto       kIdleTimeout = std::chrono::seconds(30);
constexpr std::size_t kMinIdle    = 1;

// How often Stop() says out loud that it is still waiting. Not a
// deadline — the wait is unbounded by design; see Stop().
constexpr auto       kStopWaitReport = std::chrono::seconds(5);

// (No polling slice for a parked fiber. Its wake comes by name: an answer and a withdrawn question Wake, a cancel is
//  ibSession::Cancel, which Wakes as its own step, and Stop notifies everyone. The flag a wake sets is read in the
//  wait's predicate, so a worker holding parked fibers waits as long as an idle one.)

// What the POOL failed at — its own loop, not a task (a task's exception goes to its future; see RunTask).
void LogWorkerException(const ibString& location)
{
	// Reraise to identify the type — the outer catch(...) keeps the exception alive across this nested rethrow.
	try { throw; }
	catch (const ibCoreException& e) {
		ibJournalWarning(ibT("session.worker"),ibT("%s: ibBackendException: %s"),
		             location, e.GetErrorDescription());
	}
	catch (const std::exception& e) {
		ibJournalWarning(ibT("session.worker"),ibT("%s: std::exception: %s"),
		             location, ibString::FromUTF8(e.what()));
	}
	catch (...) {
		ibJournalWarning(ibT("session.worker"),ibT("%s: unknown exception"), location);
	}
}

void JoinWorkers(std::vector<std::thread> workers)
{
	for (std::thread& worker : workers) {
		if (worker.joinable())
			worker.join();
	}
}

// A thread the system has ended by itself: a process on its way out ends every other thread before the libraries' own
// destructors run. Such a worker never comes out of its loop, and never counts itself out. Elsewhere the threads live on
// till the last of those destructors.
bool IsEnded(std::thread& worker)
{
#ifdef __IBMSW__
	return worker.joinable() && ::WaitForSingleObject(worker.native_handle(), 0) == WAIT_OBJECT_0;
#else
	return false;
#endif
}

// Moves the handles `wanted` picks out of `workers`.
template <typename Worker, typename Wanted>
std::vector<std::thread> TakeThreads(std::vector<Worker>& workers, Wanted wanted)
{
	std::vector<std::thread> out;
	const auto self = std::this_thread::get_id();
	auto it = workers.begin();
	while (it != workers.end()) {
		// Joining the thread we are on deadlocks. A destructor that
		// re-enters the pool leaves that handle for the next other
		// thread, or for Stop.
		if (!wanted(*it) || (it->thread.joinable() && it->thread.get_id() == self)) {
			++it;
			continue;
		}
		if (it->thread.joinable())
			out.push_back(std::move(it->thread));
		it = workers.erase(it);
	}
	return out;
}

} // namespace

const ibSession* ibWorkerPoolHeadless::CurrentLease() noexcept
{
	return tl_currentLease;
}

std::vector<std::thread> ibWorkerPoolHeadless::TakeExitedLocked()
{
	return TakeThreads(m_workers, [](const ibWorker& worker) {
		return worker.exited && worker.exited->load(std::memory_order_acquire);
	});
}

std::vector<std::thread> ibWorkerPoolHeadless::TakeJoinableLocked()
{
	return TakeThreads(m_workers, [](const ibWorker&) { return true; });
}

std::vector<ibWorkerPoolHeadless::ibParked>& ibWorkerPoolHeadless::ParkedFibers()
{
	thread_local std::vector<ibParked> parked;
	return parked;
}

ibWorkerPoolHeadless::ibWorkerPoolHeadless(std::size_t maxWorkers)
	: m_maxWorkers(maxWorkers)
{
	// Lazy spawn — no workers at construction. The first Submit kicks
	// the first worker into existence; load growth spawns more up to
	// m_maxWorkers (0 — no limit); idle ones eventually self-exit via timeout.
}

ibWorkerPoolHeadless::~ibWorkerPoolHeadless()
{
	Stop();

	// Stop will not join the calling thread: that join would deadlock.
	// The handle is still in m_workers, and destroying a joinable
	// std::thread is std::terminate. It can only be this thread.
	std::vector<std::thread> left;
	{
		std::lock_guard<std::mutex> lk(m_workersMtx);
		for (ibWorker& worker : m_workers) {
			if (worker.thread.joinable())
				left.push_back(std::move(worker.thread));
		}
		m_workers.clear();
	}
	const auto self = std::this_thread::get_id();
	for (std::thread& worker : left) {
		if (!worker.joinable())
			continue;
		if (worker.get_id() == self) {
			// ibJournalWarning compiles out of Release. This line is the
			// only record that a worker detached itself on the way out.
			if (ibTechJournal::IsOpen()) {
				ibTechJournal::Print(ibJournalMark::Warning, ibT("session.worker"),
					ibT("worker pool: detaching the worker that is destroying the pool"));
			}
			tl_poolAbandoned = true;
			worker.detach();
		}
		else {
			worker.join();
		}
	}
}

void ibWorkerPoolHeadless::TrySpawnWorker()
{
	// Joined by the new worker, before WorkerLoop, so Submit does not wait
	// out another thread's thread_local destructors. Shared so a failed
	// std::thread constructor can put the handles back instead of
	// destroying them joinable (that is std::terminate).
	std::shared_ptr<std::vector<std::thread>> toJoin;
	{
		std::lock_guard<std::mutex> lk(m_workersMtx);
		// Re-check inside the lock so two concurrent Submits don't both
		// spawn past the cap. A question is a parked fiber and its thread is
		// free, so the cap is the real cap — nothing is added for the waiting.
		// At the cap, or while stopping, idle self-exits stay in m_workers
		// for the next spawn or for Stop. Taking them here would make this
		// Submit join them.
		if (m_stop.load(std::memory_order_acquire))
			return;
		if (m_maxWorkers != 0
		    && m_aliveWorkers.load(std::memory_order_acquire) >= m_maxWorkers)
			return;

		auto finished = TakeExitedLocked();
		if (!finished.empty())
			toJoin = std::make_shared<std::vector<std::thread>>(std::move(finished));

		// No allocation under the push: a throw after the thread
		// exists would destroy a still-joinable std::thread.
		m_workers.reserve(m_workers.size() + 1);
		auto exited = std::make_shared<std::atomic<bool>>(false);
		m_aliveWorkers.fetch_add(1, std::memory_order_acq_rel);
		try {
			m_workers.push_back(ibWorker{
				exited,
				std::thread([this, exited, toJoin]() {
					if (toJoin)
						JoinWorkers(std::move(*toJoin));
#ifdef __IBMSW__
					// ⭐ A WORKER IS IN A COM APARTMENT, entered and left HERE by the pool that owns the thread: a script's
					// COMObject is made and called on it (valueCOM.cpp). A single-threaded one, so an object and its events
					// stay on this thread. Left after the loop, outside the loader lock: the object once left it from a
					// thread_local's destructor, which runs under that lock, and CoUninitialize there released an
					// out-of-process server's proxies while the RPC thread carrying the answer waited for the same lock —
					// the process hung on exit (2026-11-03, Excel).
					const HRESULT apartment = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
					WorkerLoop();
#ifdef __IBMSW__
					if (SUCCEEDED(apartment))
						::CoUninitialize();
#endif
					// Still before thread_local destructors. The next
					// spawn joins an idle self-exit that has stored
					// this; Stop joins every handle, and that join is
					// what waits the destructors out.
					exited->store(true, std::memory_order_release);
				})
			});
		}
		catch (...) {
			m_aliveWorkers.fetch_sub(1, std::memory_order_acq_rel);
			if (toJoin != nullptr) {
				for (std::thread& worker : *toJoin) {
					if (worker.joinable())
						m_workers.push_back(ibWorker{ nullptr, std::move(worker) });
				}
			}
			throw;
		}
	}
}

std::future<void> ibWorkerPoolHeadless::Submit(ibSession* session, Task task)
{
	auto promise = std::make_shared<std::promise<void>>();
	auto future  = promise->get_future();

	// Pool already stopped — reject submission with a ready exception
	// future rather than enqueuing a task no one will ever run.
	if (m_stop.load(std::memory_order_acquire)) {
		promise->set_exception(std::make_exception_ptr(
			std::runtime_error("worker pool is stopped")));
		return future;
	}

	// Reentrant Submit on the same session running on this fiber —
	// run inline. The fiber is already leasing this session and would
	// otherwise wait forever for itself to release. A parked fiber has
	// its lease saved away, so a submit from another session on this
	// same OS thread does not look reentrant.
	if (tl_currentLease != nullptr && tl_currentLease == session) {
		try {
			task();
			promise->set_value();
		}
		catch (...) {
			promise->set_exception(std::current_exception());   // the one who holds the future says it (see RunTask)
		}
		return future;
	}

	bool parked = false;
	ibSessionQueue* queue = nullptr;
	{
		std::unique_lock<std::mutex> lk(m_mtx);
		auto& slot = m_sessions[session];
		if (!slot) slot = std::make_unique<ibSessionQueue>();
		queue = slot.get();
		// Taken on every submit, not only on the first: a queue outlives the drop that retired it
		// (the identity comes back, see ThePoolStaysUsableAfterADeferredErase), and what we want is
		// a hold on the session THIS task belongs to. Empty for a session nobody holds by
		// shared_ptr — a test's own, a stack one — and empty is the right answer there too: such a
		// session cannot be cancelled by us, and must not be reached for.
		if (session != nullptr)
			slot->owner = session->weak_from_this();
		slot->tasks.push_back({ std::move(task), std::move(promise) });
		// A script of this session waits in Await on the fiber that holds it. That fiber runs this
		// task, no other worker may. Its home thread is in m_cv, so the flag and a broadcast are what
		// resume it: notify_one can be taken by a worker that does not hold the fiber.
		if (slot->waiting > 0) {
			slot->woken = true;
			parked = true;
		}
	}
	if (parked)
		m_cv.notify_all();
	else
		m_cv.notify_one();

	// Lazy spawn. If no worker is currently idle, kick a new one into
	// existence — TrySpawnWorker says whether there is room under the cap.
	// m_idleWorkers is incremented in WorkerLoop right before the CV wait
	// and decremented on wake-up — so "idle == 0" means every alive worker
	// is busy on a session. A parked question does not count: its fiber is
	// suspended and the thread is back in this wait, which is idle.
	if (m_idleWorkers.load(std::memory_order_acquire) == 0) {
		// ⚠ THE TASK IS QUEUED, SO THE ANSWER IS THE FUTURE AND NOTHING THROWS PAST IT. No thread to be had (the
		// address space gone, 300 sessions on x86, 2026-10-31) came out of here: the caller left without waiting, and
		// its task ran later on the references it had captured to that caller's frame. A worker there is runs it in
		// its turn, as at the cap; with none, nobody will, and that is the refusal.
		try {
			TrySpawnWorker();
		}
		catch (const std::exception&) {
			LogWorkerException(ibT("worker pool: no room for a thread"));
			if (m_aliveWorkers.load(std::memory_order_acquire) == 0)
				RefuseQueued(queue, "the session could not start: there is no room for a thread");
		}
	}

	return future;
}

void ibWorkerPoolHeadless::Drop(ibSession* session)
{
	std::unique_lock<std::mutex> lk(m_mtx);
	auto it = m_sessions.find(session);
	if (it == m_sessions.end())
		return;
	// A LEASED QUEUE IS NOT OURS TO ERASE — a fiber is standing on it right now,
	// running or parked, and the teardown that called us usually runs from inside
	// one of its tasks. Record the drop; the home thread erases it when the fiber
	// has unwound and the lease is released.
	if (it->second && it->second->leased.load(std::memory_order_acquire)) {
		it->second->dropped = true;
		return;
	}
	m_sessions.erase(it);
}

bool ibWorkerPoolHeadless::ShouldInterrupt(ibSession* session) const
{
	if (m_stop.load(std::memory_order_acquire))
		return true;
	return session != nullptr && ibRunCancelled(session->RunState());
}

bool ibWorkerPoolHeadless::HasRunnableParkedLocked() const
{
	for (const ibParked& parked : ParkedFibers()) {
		if (parked.queue == nullptr)
			continue;
		if (parked.queue->woken || !parked.queue->tasks.empty())
			return true;
		if (m_stop.load(std::memory_order_acquire))
			return true;
		if (parked.session != nullptr && ibRunCancelled(parked.session->RunState()))
			return true;
	}
	return false;
}

void ibWorkerPoolHeadless::RunTask(ibSessionTask& item)
{
	try {
		item.task();
		item.promise->set_value();
	}
	catch (...) {
		// ⭐ HANDED TO THE FUTURE, AND SAID BY WHOEVER HOLDS IT — the pool is a door: it runs the task or hands
		// back what the task threw, and does not act for the owner. It used to say every one itself, as a
		// warning, "the double-logging an acceptable cost": a person's refusal («posting cancelled by the
		// handler», «required fields are not filled») the client host had already put in the frame's messages
		// and journalled (ibClientHost::Settle) was told a second time, as a warning, and filled the server's
		// console with them (2026-10-06). A caller that does not wait for its task catches in the task itself.
		item.promise->set_exception(std::current_exception());
	}
}

void ibWorkerPoolHeadless::DrainLease(ibSessionQueue* q)
{
	// Top-level drain. A task that Await threw out of has already left
	// the stack by the time we get back here, so a barrier queued behind
	// it runs now — not under the waiter. Cancel is intentionally not
	// checked: Stop's contract is that queued work still runs, and the
	// cancel belongs to the task that was waiting.
	for (;;) {
		ibSessionTask item;
		{
			std::unique_lock<std::mutex> lk(m_mtx);
			if (q->tasks.empty())
				return;
			item = std::move(q->tasks.front());
			q->tasks.pop_front();
		}
		RunTask(item);
		// The task may have destroyed this pool. Nothing below is still there.
		if (tl_poolAbandoned)
			return;
		// item dies HERE, inside the lease — the task's closure may own
		// the session, and teardown must see tl_currentLease still set.
	}
}

void ibWorkerPoolHeadless::Await(ibSession* session, const std::function<bool()>& done)
{
	// Only the fiber that holds the session may run its work, so only it may wait this way — anywhere else
	// the tasks it waits through would be run by nobody (a task of ANOTHER session would also keep that
	// session's fiber on this one).
	if (session == nullptr || tl_currentLease != session)
		throw std::logic_error("ibWorkerPool::Await outside a task of its session");
	ibFiber* const self = ibFiber::Current();
	if (self == nullptr || self->IsScheduler())
		throw std::logic_error("ibWorkerPool::Await outside a task of its session");

	// SetSessionParameters may ask. Its trust and its write window live on the
	// session, and the tasks below are that session's, so they would run
	// privileged — RLS off, parameters writable — for as long as the question
	// is open. Calls that arrive meanwhile run under RLS with the parameters
	// not yet set, so they fail closed. The pause clears both flags and puts
	// them back on every exit, including the cancel. A role handler is refused
	// at the question and never parks here, so it cannot wait with m_applyMtx held.
	ibSessionTrustPause pause(session);

	std::unique_lock<std::mutex> lk(m_mtx);
	const auto it = m_sessions.find(session);
	if (it == m_sessions.end() || it->second == nullptr)
		throw std::logic_error("ibWorkerPool::Await: a held session without its queue");
	// Stays: a held queue is never erased (Drop only marks it, see ibSessionQueue::dropped).
	ibSessionQueue* const q = it->second.get();

	// Counted on the queue only. The OS thread is about to be free; counting this wait against the cap
	// (or lifting the cap because of it) would put a thread back under every open question.
	++q->waiting;

	// ⭐ THE WAIT IS A RUN — the work that asked is on the stack, there to hear a cancel as a script is. A question
	// asked by the engine with no script beneath (a report's drill-down menu) found the run Idle, and a cancel, being
	// for what runs, passed it by: a client's exit then ran its teardown INSIDE the wait, and the frame the question
	// stood in was gone when the wait woke (2026-10-23). Raised only from Idle — under a script the run is the
	// script's — and lowered on the way out by the wait that raised it, as ibProcStackGuard lowers its own.
	ibProcUnitState* const state = ibSession::PUStateOf(session);
	
	std::atomic<ibRunState>& run = state->m_runState;
	ibRunState idle = ibRunState::Idle;
	const bool raised = run.compare_exchange_strong(idle, ibRunState::Running);

	// ⭐ THE WORK RUN WHILE THIS WAITS IS A RUN OF ITS OWN, on top of the script that asked: a failure that leaves it is
	// said by its first frame, not by the first on the stack — the script beneath never sees it (ibProcUnit::
	// ExecuteFrame). Put back on every exit, the cancel's too.
	ibON_BLOCK_EXIT_SET(state->m_runContextBase, state->m_runContextBase);
	state->m_runContextBase = state->GetCountRunContext();

	for (;;) {
		// The cancel BEFORE the next task, and done() under this lock: a flag read, nothing that calls
		// back into the pool. A teardown cancels, then submits its barrier, and the barrier must run
		// after this script is out, not under it. The check and the pop stay in one hold of the lock,
		// so a barrier submitted after the cancel cannot slip between them.
		if (ShouldInterrupt(session)) {
			--q->waiting;
			if (raised)
				run = ibRunState::Idle;
			lk.unlock();
			ibBackendInterruptException::Error();
		}
		if (done()) {
			--q->waiting;
			if (raised)
				run = ibRunState::Idle;
			return;
		}
		if (q->tasks.empty()) {
			// A wake that landed in this same hold, with done() still false and nothing queued, is
			// consumed so it cannot spin the scheduler. A wake that lands after the unlock is the
			// flag TakeRunnable sees once we have switched.
			q->woken = false;
			lk.unlock();

			ParkedFibers().push_back(ibParked{ session, q, self });
			self->SwitchTo(ibFiber::Scheduler());

			lk.lock();
			continue;
		}

		{
			ibSessionTask item = std::move(q->tasks.front());
			q->tasks.pop_front();
			lk.unlock();
			RunTask(item);
			// item dies HERE, outside the lock — its closure may tear something down that takes it.
			if (tl_poolAbandoned)
				return;
		}
		lk.lock();
	}
}

void ibWorkerPoolHeadless::Wake(ibSession* session)
{
	// Looked up by address only — a session we were never told about, or one already gone, finds nothing.
	bool notify = false;
	{
		std::lock_guard<std::mutex> lk(m_mtx);
		const auto it = m_sessions.find(session);
		if (it != m_sessions.end() && it->second != nullptr && it->second->waiting > 0) {
			it->second->woken = true;
			notify = true;
		}
	}
	// The home thread is the one that can switch to the fiber, and it waits on m_cv with the rest.
	// Every worker wakes; the one that parked it notices.
	if (notify)
		m_cv.notify_all();
}

void ibWorkerPoolHeadless::LeaseEntry(void* raw)
{
	std::unique_ptr<ibLeaseArgs> args(static_cast<ibLeaseArgs*>(raw));
	ibWorkerPoolHeadless* const pool = args->pool;
	ibSession* const session = args->session;
	ibSessionQueue* const q = args->queue;
	args.reset();

	// The scope's previous-binding lives on THIS stack. The map slot it
	// writes is per OS thread, so the fiber snapshot (registered from
	// session.cpp) is what puts the binding back when we resume — the
	// scope destructor only runs when the lease actually ends.
	ibSessionScope scope(session);
	struct ClearLease {
		~ClearLease() { tl_currentLease = nullptr; }
	} clear;
	tl_currentLease = session;
	pool->DrainLease(q);
}

void ibWorkerPoolHeadless::StartLease(ibSession* session, ibSessionQueue* q)
{
	auto* args = new ibLeaseArgs();
	args->pool = this;
	args->session = session;
	args->queue = q;
	ibFiber* fiber = nullptr;
	try {
		fiber = ibFiber::Create(&ibWorkerPoolHeadless::LeaseEntry, args, ibFiber::kStackReserve);
	}
	catch (const std::bad_alloc&) {
		delete args;
		LogWorkerException(ibT("worker pool lease: no room for the stack"));
		RefuseQueued(q, "the session could not start: there is no room for its stack");
		return;
	}
	catch (...) {
		delete args;
		throw;
	}
	ibFiber::Scheduler()->SwitchTo(fiber);
	if (tl_poolAbandoned) {
		// FinishFiber would take the pool's lock. The fiber itself is
		// done; only its stack is left.
		if (fiber->Finished())
			ibFiber::Destroy(fiber);
		return;
	}
	if (fiber->Finished())
		FinishFiber(session, q, fiber);
}

void ibWorkerPoolHeadless::RefuseQueued(ibSessionQueue* q, const char* reason)
{
	std::deque<ibSessionTask> doomed;
	{
		std::lock_guard<std::mutex> lk(m_mtx);
		doomed.swap(q->tasks);
		q->leased.store(false);
	}
	const auto refusal = std::make_exception_ptr(std::runtime_error(reason));
	for (ibSessionTask& item : doomed) {
		try {
			item.promise->set_exception(refusal);
		}
		catch (...) {
			// Already satisfied. The task is still not run again.
		}
	}
}

void ibWorkerPoolHeadless::FinishFiber(ibSession* session, ibSessionQueue* q, ibFiber* fiber)
{
	if (std::exception_ptr escaped = fiber->TakeException()) {
		try {
			std::rethrow_exception(escaped);
		}
		catch (...) {
			// Logged here, and not rethrown onto the worker. A throw out of
			// the scheduler would kill the thread and skip the unwind of
			// every other fiber parked on it.
			LogWorkerException(ibT("worker pool fiber"));
		}
	}

	bool more = false;
	{
		std::lock_guard<std::mutex> lk(m_mtx);
		q->woken = false;
		q->leased.store(false);
		auto it = m_sessions.find(session);
		if (it != m_sessions.end() && it->second.get() == q
		    && q->dropped && q->tasks.empty()) {
			m_sessions.erase(it);
			more = false;
		}
		else {
			more = !q->tasks.empty();
		}
	}
	if (more)
		m_cv.notify_all();
	// The fiber has unwound (LeaseEntry returned, its scopes destroyed).
	// Only now is the stack free of live objects.
	ibFiber::Destroy(fiber);
}

std::pair<ibSession*, ibWorkerPoolHeadless::ibSessionQueue*>
ibWorkerPoolHeadless::ClaimSessionLocked()
{
	for (auto& kv : m_sessions) {
		ibSessionQueue* q = kv.second.get();
		if (q->tasks.empty()) continue;
		bool expected = false;
		if (q->leased.compare_exchange_strong(expected, true))
			return { kv.first, q };
	}
	return { nullptr, nullptr };
}

bool ibWorkerPoolHeadless::TakeRunnable(ibParked& out)
{
	std::vector<ibParked>& parked = ParkedFibers();
	for (auto it = parked.begin(); it != parked.end(); ++it) {
		bool run = false;
		{
			std::lock_guard<std::mutex> lk(m_mtx);
			ibSessionQueue* q = it->queue;
			if (q == nullptr)
				continue;
			run = q->woken || !q->tasks.empty()
				|| m_stop.load(std::memory_order_acquire)
				|| (it->session != nullptr && ibRunCancelled(it->session->RunState()));
			if (run)
				q->woken = false;
		}
		if (!run)
			continue;
		out = *it;
		parked.erase(it);
		return true;
	}
	return false;
}

void ibWorkerPoolHeadless::WorkerLoop()
{
	// RAII-guard for the m_aliveWorkers decrement + Stop-cv notify.
	// Pre-2026-05-26 this bookkeeping lived at function tail; an
	// exception escaping the inner try (set_exception OOM, predicate
	// fault, ibSessionScope ctor throwing) bypassed it, the worker
	// died alive-counted, and Stop() blocked forever on the cv. Tying
	// it to a local dtor closes that hole: any path out of WorkerLoop
	// (clean exit, exception, std::terminate after std::set_terminate
	// transforms it back) walks past this and decrements once.
	struct BookkeepingOnExit {
		ibWorkerPoolHeadless* self;
		~BookkeepingOnExit() {
			// The pool was destroyed on this thread. The counters are gone.
			if (tl_poolAbandoned)
				return;
			self->m_aliveWorkers.fetch_sub(1, std::memory_order_acq_rel);
			std::lock_guard<std::mutex> lk(self->m_stopMtx);
			self->m_stopCv.notify_all();
		}
	} bookkeeping{ this };

	try {
	ibFiber::ConvertThread();
	struct ReleaseScheduler {
		~ReleaseScheduler() { ibFiber::ReleaseThread(); }
	} releaseScheduler;

	const std::vector<ibParked>& parked = ParkedFibers();
	for (;;) {
		ibParked runnable;
		if (TakeRunnable(runnable)) {
			ibFiber::Scheduler()->SwitchTo(runnable.fiber);
			if (runnable.fiber->Finished())
				FinishFiber(runnable.session, runnable.queue, runnable.fiber);
			continue;
		}

		if (m_stop.load(std::memory_order_acquire) && parked.empty())
			break;

		ibSession*       session = nullptr;
		ibSessionQueue*  q       = nullptr;
		bool             gotWork = false;

		{
			std::unique_lock<std::mutex> lk(m_mtx);
			m_idleWorkers.fetch_add(1, std::memory_order_acq_rel);
			gotWork = m_cv.wait_for(lk, kIdleTimeout, [this, &session, &q]() {
				session = nullptr;
				q = nullptr;
				if (HasRunnableParkedLocked())
					return true;
				if (m_stop.load(std::memory_order_acquire))
					return true;
				auto pair = ClaimSessionLocked();
				session = pair.first;
				q       = pair.second;
				return q != nullptr;
			});
			m_idleWorkers.fetch_sub(1, std::memory_order_acq_rel);
		}

		if (m_stop.load(std::memory_order_acquire) && parked.empty() && q == nullptr)
			break;

		if (!gotWork || q == nullptr) {
			// Nothing to do for so long: the small blocks this thread keeps for its next work go back (ibMemoryPool) — a
			// large report lets go of thousands of them here, and the next work may be another thread's.
			if (!gotWork)
				ibMemoryPool::Drain();
			// Idle timeout, or we woke because a parked fiber is runnable
			// (handled at the top of the loop). Self-exit only when this
			// thread holds nothing parked — a parked fiber's home thread
			// is the only thread that can resume it.
			if (!parked.empty())
				continue;
			if (m_aliveWorkers.load(std::memory_order_acquire) > kMinIdle)
				break;
			continue;
		}

		// Bind session for the duration of the lease — on the FIBER, not
		// on this thread stack. Current() and GetPUState() resolve to this
		// session inside every task, and the snapshot puts that binding
		// back after the fiber has been parked under somebody else.
		try {
			StartLease(session, q);
		}
		catch (...) {
			if (tl_poolAbandoned)
				break;
			LogWorkerException(ibT("worker pool lease"));
			{
				std::lock_guard<std::mutex> lk(m_mtx);
				q->leased.store(false);
			}
			m_cv.notify_all();
		}
		if (tl_poolAbandoned)
			break;
	}
	}
	catch (...) {
		// Last-chance log of an unexpected escape from the inner loop —
		// every individual task is already wrapped above, so reaching
		// here implies a fault in the worker scaffolding itself
		// (ibSessionScope ctor, mutex lock, set_exception OOM). Log,
		// then fall through to BookkeepingOnExit. Without this catch,
		// std::terminate would fire and skip the bookkeeping dtor.
		LogWorkerException(ibT("worker pool loop"));
	}

	// m_aliveWorkers decrement + Stop-cv notify happen in BookkeepingOnExit's
	// dtor — guarantees one notify per WorkerLoop entry regardless of how
	// we leave.
}

void ibWorkerPoolHeadless::Stop()
{
	std::vector<std::shared_ptr<ibSession>> alive;
	{
		std::unique_lock<std::mutex> lk(m_mtx);
		m_stop.store(true);
		// CANCEL EVERY KNOWN SESSION. m_stop alone is only read
		// between tasks — a task already running reads nothing, and a task
		// that blocks for minutes (the Firebird maintenance poll) turns
		// this wait into a hang with no way out. The session's cancel
		// is what such a task hears, so shutdown sends it, before
		// waiting for anyone. The sessions are COLLECTED here and cancelled
		// below, outside m_mtx: a cancel rings the session's Await
		// through Wake, which takes this lock. A script waiting in Await
		// is rung here as well — it hears m_stop itself, on its fiber.
		// 🛑 AN ENTRY NAMES A SESSION THAT MAY ALREADY BE GONE, and the key cannot say so. It is
		// legal to look a freed address up (a map compares addresses) and a use-after-free to call
		// through one. Two ways a session leaves without us: it DROPS while leased — `dropped` is
		// set and the worker erases later, the case answered on 2026-09-22 — or it simply ENDS,
		// telling nobody, which is what a pool declared before its sessions meets at scope exit
		// (ThePoolStaysUsableAfterADeferredErase, AddressSanitizer, 2026-09-24).
		//
		// ⭐ So the question is not "was it dropped" but "is it still there", and only the holder
		// can answer: the queue keeps a weak hold on its session and Cancel goes through a lock.
		// A session nobody holds by shared_ptr answers empty, and is left alone — we do not own it
		// and cannot cancel what is already gone.
		for (auto& kv : m_sessions) {
			if (kv.second == nullptr || kv.second->dropped) continue;
			if (kv.second->waiting > 0)
				kv.second->woken = true;
			if (std::shared_ptr<ibSession> session = kv.second->owner.lock())
				alive.push_back(std::move(session));
		}
	}
	m_cv.notify_all();
	for (const std::shared_ptr<ibSession>& session : alive)
		session->Cancel();
	alive.clear();   // let them go before the wait below — this pool holds no session for longer than a cancel

	// A Stop from inside a worker cannot wait for that worker: it is this
	// call. Leave it in m_workers; the destructor detaches it.
	bool selfHere = false;
	{
		std::lock_guard<std::mutex> lk(m_workersMtx);
		const auto self = std::this_thread::get_id();
		for (const ibWorker& worker : m_workers) {
			if (worker.thread.get_id() == self) {
				selfHere = true;
				break;
			}
		}
	}
	const std::size_t leave = selfHere ? 1 : 0;

	// Wait until every WorkerLoop has returned. m_aliveWorkers decrements
	// in that function's last destructor and notifies m_stopCv. A parked
	// fiber is resumed by the notify above, throws on its own stack, and
	// only then does its home thread leave — Stop does not return while
	// a fiber is still suspended.
	//
	// That counter is not the thread. The thread function returns, then
	// its thread_local destructors run — the per-worker parked-fiber
	// vector frees its buffer here — and only then is the thread gone.
	// Returning on the counter left those destructors overlapping the
	// caller freeing sessions and, on the way out of the process, wx.
	// macOS arm64 reports that fault as a bus error. The join is the
	// rest of the wait.
	//
	// Timed, and it keeps waiting — leaving early would let a worker run
	// on into session teardown, which is the use-after-free this drain
	// exists to prevent. What the deadline buys is a VOICE: a wait that
	// says nothing is indistinguishable from a deadlock, and reading
	// that difference cost a full-memory dump (2026-08-03: main parked
	// here while a worker sat in the Firebird sweep poll, which was
	// passing nullptr for its cancel token).
	//
	// …AND A WORKER THE SYSTEM HAS ENDED IS WAITED FOR NO MORE: a program that returned without stopping its host waited
	// here for threads that were gone already, nine hours of it (2026-12-30).
	{
		std::unique_lock<std::mutex> lk(m_stopMtx);
		while (!m_stopCv.wait_for(lk, kStopWaitReport, [this, leave]() {
			if (m_aliveWorkers.load(std::memory_order_acquire) <= leave)
				return true;
			std::lock_guard<std::mutex> workers(m_workersMtx);
			// …none held is none to come: the count and the handle are written under this one lock (TrySpawnWorker), and an
			// earlier Stop took the handles of the ended.
			return std::all_of(m_workers.begin(), m_workers.end(), [](ibWorker& worker) { return IsEnded(worker.thread); });
		})) {
			ibJournalWarning(ibT("session.worker"),ibT("worker pool: still waiting on %lu worker(s) after stop"),
			             (unsigned long)m_aliveWorkers.load(std::memory_order_acquire));
		}
	}

	std::vector<std::thread> joining;
	{
		std::lock_guard<std::mutex> lk(m_workersMtx);
		joining = TakeJoinableLocked();
	}
	JoinWorkers(std::move(joining));
}
