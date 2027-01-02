#include "session.h"
#include "sessionRegistry.h"
#include "sessionException.h"   // the session's own refusals — single-user mode held / others active

#include "backend/moduleManager/moduleManager.h"
#include "backend/metadataApplication.h"
#include "backend/compiler/procUnit.h"
#include "backend/compiler/procUnitState.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/appData.h"
#include "backend/appHost.h"                      // the gate and the unbound thread's base
#include "workerPool.h"
#include "core/fiber/fiberLocals.h"
#include "core/localization/dictionary.h"   // ibDictionary — the language the engine speaks to the session
#include "core/localization/locale.h"       // ibLanguageOf — a locale ICU has a language for

#include <new>
#include <memory>
#include <utility>
#include <chrono>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <algorithm>
#include <functional>

#include "backend/query/dataQueryBuilder.h"          // ibAccessPolicy — held, and asked by the L3 door
#include "backend/moduleManager/runtimeAccessPolicy.h"
#include "backend/metaCollection/metaIntrospect.h"   // ibApplicationWritesInWords — the session's code style
#include "backend/backend_exception.h"               // ibBackendAccessException
#include "backend/job/jobManager.h"                  // TenantsOf — a cancel reaches the runs reading for this session

namespace {

// THE REGISTRY A SESSION ANSWERS TO — its owner, down the chain session → registry → base, with no "current
// base" asked. A session made outside any registry (tests, benchmarks) has none and answers to the current
// base's, the way that cannot throw.
ibSessionRegistry* RegistryOf(const ibSession& session)
{
	// A session its registry has let go answers to no registry — not to "the current one" either.
	if (session.State() == ibSessionState::Gone)
		return nullptr;
	if (ibSessionRegistry* const owner = session.GetRegistry())
		return owner;
	return ibApplicationInstance::GetSessionRegistry(ibApplicationInstance::Get(false));
}


} // namespace

namespace {
// Per-thread current-session map. Lookup semantics depend on the
// access mode owned by ibSessionRegistry — see ibSession::Current.
//
// weak_ptr storage so a session destroyed while a binding still
// references it auto-expires. Critical for the nested-SessionScope
// refresh-cycle race: the inner scope's dtor restores its captured
// m_prev into the map; if that previous session got destroyed in the
// meantime, restoring a raw pointer would resurrect a dangling
// reference. With weak_ptr the expired binding either unlocks to
// nullptr (Current returns null/fallback) or is simply erased on the
// next observation — no UAF.
std::shared_mutex s_currentMutex;
std::unordered_map<std::thread::id, std::weak_ptr<ibSession>> s_currentByThread;

// ⭐ A THREAD KEEPS ITS OWN ANSWER. Current() is asked twice on every script call (the interpreter's
// entry and the frame's run stack), and the map above answers with a shared lock, a thread-id hash and
// a weak_ptr lock — 24 ns alone, and every session in the process taking the SAME lock: two threads
// asking at once paid 72 ns, four 200, eight 640 (SessionBench.CallCost, 2026-09-28).
//
// A binding changes rarely, and only in the places that write the map — so the thread keeps the answer
// it read and the EPOCH it read it at. Every writer bumps the epoch holding the unique lock, and a
// session's destruction bumps it too, since that expires its weak entries without writing the map. An
// answer read at the current epoch is the answer the map would give now.
//
// Trivial and zero-initialised: no lazy-init guard on Windows, and epoch 0 is never current.
std::atomic<uint64_t> s_bindingEpoch{ 1 };

struct ibThreadBinding {
	uint64_t   m_epoch;
	ibSession* m_session;   // nullptr: the thread had no binding at m_epoch
};

// 🛑 THE DEFAULT TLS MODEL, NOT initial-exec — the backend is LOADED, not only linked. A program opening a
// file base dlopens libfileserver and the backend with it (the web server, the thin client on Linux), and one
// initial-exec variable makes the library's whole TLS block (2.3 KB) static, of which a dlopened library gets
// some 512 bytes: "libbackend.so: cannot allocate memory in static TLS block", the demo server's first night
// (2026-10-30). The fixed offset is core's alone (memoryPool.cpp), which every program has from the start.
thread_local ibThreadBinding t_binding;

void BindingsChanged() noexcept
{
	s_bindingEpoch.fetch_add(1, std::memory_order_release);
}

// The map slot is per OS thread, and two fibers of this thread suspend out of
// stack order, so each fiber keeps the weak_ptr that was current when it
// parked. Restoring it also refreshes t_binding at the epoch the map is at
// now: CurrentCached() would otherwise keep answering the fiber that ran
// here last. The epoch is not bumped — every other thread's cache is still
// true, and writers bump it themselves under this same unique lock.
void SaveSessionBinding(void* dst)
{
	auto* slot = static_cast<std::weak_ptr<ibSession>*>(dst);
	const auto tid = std::this_thread::get_id();
	std::shared_lock<std::shared_mutex> lk(s_currentMutex);
	const auto it = s_currentByThread.find(tid);
	if (it != s_currentByThread.end())
		*slot = it->second;
	else
		slot->reset();
}

void RestoreSessionBinding(const void* src)
{
	const auto* slot = static_cast<const std::weak_ptr<ibSession>*>(src);
	const auto tid = std::this_thread::get_id();
	const std::shared_ptr<ibSession> alive = slot->lock();
	std::unique_lock<std::shared_mutex> lk(s_currentMutex);
	if (!alive)
		s_currentByThread.erase(tid);
	else
		s_currentByThread[tid] = *slot;
	const uint64_t epoch = s_bindingEpoch.load(std::memory_order_relaxed);
	t_binding = { epoch, alive.get() };
}

struct ibRegisterBindingLocal {
	ibRegisterBindingLocal()
	{
		ibFiberLocals::Register(
			sizeof(std::weak_ptr<ibSession>),
			alignof(std::weak_ptr<ibSession>),
			[](void* dst) { new (dst) std::weak_ptr<ibSession>(); },
			[](void* dst) { static_cast<std::weak_ptr<ibSession>*>(dst)->~weak_ptr(); },
			&SaveSessionBinding,
			&RestoreSessionBinding);
	}
} s_registerBindingLocal;

} // namespace

// The copy Current() keeps, read the way its own fast path reads it: good only at the epoch it was taken, and
// then as alive as Current()'s answer would be.
ibSession* ibSession::CurrentCached() noexcept
{
	const ibThreadBinding cached = t_binding;
	if (cached.m_session == nullptr || cached.m_epoch != s_bindingEpoch.load(std::memory_order_acquire))
		return nullptr;
	return cached.m_session;
}

ibSession::ibSession(ibString id, ibSessionKind kind)
	: m_id(std::move(id))
	, m_kind(kind)
	, m_workDate(ibDateTime::Now())
{
}

ibApplicationInstance* ibSession::GetApplicationInstance() const
{
	ibSessionRegistry* const registry = GetRegistry();   // none once the registry has let it go
	return registry != nullptr ? registry->GetApplicationInstance() : nullptr;
}

ibSession::~ibSession()
{
	// FIRST, so no thread answers Current() with this session from its own copy (t_binding): the weak
	// entries have just expired, and the copies are only good for the epoch they were read at.
	BindingsChanged();

	// s_currentByThread holds weak_ptr<ibSession>; when the last strong
	// reference drops, every entry pointing here auto-expires. Subsequent
	// Current() calls do lock() and observe nullptr. The normal teardown
	// path also calls UnbindSession(this) explicitly from appData's
	// OnDisconnect listener — that's the place that does the cleanup;
	// duplicating it here would only walk the bindings map under a unique
	// lock on every destruction, contending with Current() readers, with
	// no correctness benefit.

	// Ensure the destruction chain for objects created by this session
	// runs even when the session falls off without an explicit ClearRoot
	// (registry-driven Remove, abnormal teardown). Idempotent — ClearRoot
	// is a no-op when m_root is already null.
	ClearRoot();
}

ibValueModuleManagerRuntimeApplication* ibSession::GetManagerModule() const
{
	return m_root;   // ibValuePtr's implicit operator T*()
}

ibValueModuleManager* ibSession::GetEditModuleManager(const ibMetaData* metaData) const
{
	// Two roads off one seam, keyed on THIS session's kind (not the process-global
	// appData->StudioMode()): a Studio session has no per-session runtime root —
	// it reads the lightweight studio manager from the metadata's compile cache.
	// Every other kind (Enterprise / WebClient / Service / …) uses its root mm.
	if (m_kind == ibSessionKind::Studio) {
		if (auto* cc = metaData ? metaData->GetCompileCache() : nullptr)
			return cc->GetModuleManager();
		return nullptr;
	}
	return m_root;
}

ibValueModuleManager* ibSession::EditModuleManagerFor(const ibMetaData* metaData)
{
	ibSession* session = ibSession::Current();
	return session ? session->GetEditModuleManager(metaData) : nullptr;
}

bool ibSession::Close(bool force)
{
	// Close does ONE thing: hand the decision to whatever this session
	// is — a desktop window, a web tab, a job runner. It is the same as
	// the user pressing [X], just arriving from the backend. It does not
	// tear anything down itself: the thing it just asked to close will
	// die, its holder will be released, and THAT is the teardown.
	//
	// A refusal is a normal answer — nothing happened, try again later.
	const ibSessionState state = State();
	if (state == ibSessionState::Stopping || state == ibSessionState::Gone)
		return true;

	// Force also stops whatever is running: the interpreter sees the flag
	// at its next opcode and unwinds, so nothing executes while the close
	// goes through — and the current operation is cancelled (Cancel: its
	// statement, its tenants), so nothing the session waits on holds the
	// close up. HERE, not in OnClose: a window and a web tab close their own
	// way and never reach the base, and a forced close of either must not
	// be the one that hangs.
	if (force) {
		RequestForceExit();
		Cancel();
	}

	// And that is all Close does — start the close of whatever owns us.
	// It deliberately does NOT tear the session down itself, not even
	// under force: the teardown belongs to the holder release, and a
	// session torn down while its holder still lives would leave the
	// owner sitting on a corpse — a live window whose GetSession()
	// answers with a session that has no row, no runtime and no state.
	//
	// When there is nothing to close (no window, no tab) the default
	// OnClose ends the session right there, because in that case the
	// holder belongs to plain code that will drop it on its own.
	return OnClose(force);
}

void ibSession::Teardown()
{
	// The other half: what actually dismantles the session. Reached only
	// by releasing the owning holder — so it runs exactly once, when the
	// owner is really gone, and closing a window does NOT have to tell
	// the session anything: the holder release says it.
	const ibSessionState state = State();
	if (state == ibSessionState::Stopping || state == ibSessionState::Gone)
		return;

	// Mark the point of no return synchronously. The registry stamps
	// Stopping too, but on its own thread after the Remove below is
	// drained; without this line a second release in that gap would run
	// the whole teardown again.
	Transition(ibSessionState::Stopping);

	// --- quiesce ---------------------------------------------------
	// Expiring weak thread-bindings is not enough to make teardown safe:
	// a script thread holds its session by RAW pointer on its own stack,
	// where no weak_ptr can reach it. So we ask any in-flight script to
	// stop (checked at loop boundaries in ibProcUnit::Execute) and then
	// wait behind it in the session's own FIFO — when our empty task
	// runs, everything queued before it is done and the worker has given
	// up its lease on us.
	//
	// Re-entrant by construction: Submit runs inline when we are already
	// on this session's worker — the headless pool when we hold its lease,
	// the GUI pool when we are on the wx main thread it drains onto, and
	// trivially when there is no pool. So the future is ready before Submit
	// returns and this never deadlocks against itself.
	//
	// The run's state only, not Cancel(): every session passes through here, a rented read once per scrolled
	// page, and a close that is not a forced one lets a statement it is waiting on finish (OnClose).
	m_procUnitState.m_runState = ibRunState::Cancelled;
	// No memory to queue the task (the process at its limit) is no place to wait behind: as when the five seconds run out.
	try {
		std::future<void> drained = Submit([] {});
		if (drained.valid())
			drained.wait_for(std::chrono::seconds(5));
	}
	catch (const std::bad_alloc&) {
	}
	// Idle again: the teardown below still runs script-visible
	// handlers (per-kind hooks, module OnDestroy through DestroyRoot),
	// and a latched cancel would abort them at their first loop check.
	m_procUnitState.m_runState = ibRunState::Idle;

	// NEVER TAKEN IN, SO NOTHING TO GIVE BACK. An unlisted session (a rented read —
	// see m_listed) has no row to DELETE, no index entry to drop and nothing that
	// ever announced itself, so a Remove would only make the registry thread fire
	// disconnect listeners for it — an audit row per scrolled page. What it does
	// own is a queue in the worker pool, keyed on this pointer; drop that and we
	// are done. The connection goes back with the holder in ~ibSession.
	// ITS OWNER, IF IT STILL STANDS — a release can arrive from a dtor chain after the base is gone, and then
	// there is nothing to do: the registry went with it. Asked of the process by pointer, because the owner
	// itself cannot be touched to ask it.
	ibSessionRegistry* regPtr = RegistryOf(*this);
	if (!ibApplicationHost::HasRegistry(regPtr))
		regPtr = nullptr;

	if (!m_listed) {
		if (ibWorkerPool* const pool = regPtr != nullptr ? GetWorkerPool() : nullptr)
			pool->Drop(this);
		Transition(ibSessionState::Gone);
		return;
	}

	// Submit Remove@Urgent — the registry thread DELETEs the sys_session
	// row and drops the index entry. It does NOT free the object: m_own
	// is a weak index, so the object dies when the last holder does,
	// which is normally the window that just went down.
	if (regPtr == nullptr) return;
	auto& reg = *regPtr;

	// TAKE OUR RUNTIME DOWN OURSELVES, on this thread — the mirror of Open, which brought it up here. The
	// listeners detach the runtime and destroy the root, and the last one out closes the application.
	// Left to the Remove, the registry thread did it, and the studio's cached forms died off the main
	// thread at exit (dump of 2026-10-04). Before IsFatal: a dead registry thread does not excuse us.
	reg.NotifyDisconnect(this);

	if (reg.IsFatal())
		return;

	// SAY GOODBYE OURSELVES, before queueing anything. We are closing normally, so the row we put
	// in sys_session goes now — one DELETE, on this thread, over our own connection.
	//
	// Leaving it to the Remove below would keep the row alive for as long as the registry thread
	// takes to reach it, and that thread serves every session in the process. Meanwhile the row is
	// what everyone else reads: peers poll sys_session, and a row that is still there means a
	// session that is still running. Sessions that come and go quickly — a job on a short interval
	// creates one per run — would otherwise pile up as rows nobody has got round to deleting.
	//
	// If we never reach this line (killed, crashed, power cut) the row stays and the stale sweep
	// reaps it. That is the difference between a normal close and an abnormal one, and it is worth
	// having.
	reg.DeleteOwnSessionRow(*this);

	// The Remove still follows: it drops the index entry and releases the worker queue — bookkeeping
	// that touches no database, so the shared thread barely feels it.
	ibRegistryRequest req;
	req.kind    = ibRegistryRequestKind::Remove;
	req.session = shared_from_this();
	reg.Submit(std::move(req), ibPriority::Urgent);
}

void ibSession::SetActivity(const ibString& activity)
{
	ibSessionRegistry* const regPtr = RegistryOf(*this);
	if (regPtr == nullptr) return;
	auto& reg = *regPtr;
	if (reg.IsFatal()) return;

	ibRegistryRequest req;
	req.kind     = ibRegistryRequestKind::SetActivity;
	req.session  = shared_from_this();
	req.activity = activity;
	reg.Submit(std::move(req), ibPriority::Low);
}

bool ibSession::SetTokenHash(const ibString& tokenHash)
{
	ibSessionRegistry* const regPtr = RegistryOf(*this);
	if (regPtr == nullptr || regPtr->IsFatal())
		return false;

	ibRegistryRequest req;
	req.kind      = ibRegistryRequestKind::SetTokenHash;
	req.session   = shared_from_this();
	req.tokenHash = tokenHash;
	req.written   = std::make_shared<std::promise<bool>>();
	std::future<bool> written = req.written->get_future();
	regPtr->Submit(std::move(req), ibPriority::Normal);

	// As long as Add and Attach are waited for: a registry that has not answered by then is a busy server.
	if (written.wait_for(std::chrono::seconds(20)) != std::future_status::ready)
		return false;
	try {
		return written.get();   // false - the row held; the base refusing the write raises its refusal here
	}
	catch (const std::future_error&) {
		return false;   // the registry stopped with the request still queued
	}
}

void ibSession::SetSingleUser(bool on)
{
	// Registry runs the queue handshake + wait and gives us back the
	// verdict; we only translate it into an exception for the script
	// layer. Granted == success path (acquire AND release).
	ibSessionRegistry* const regPtr = RegistryOf(*this);
	if (regPtr == nullptr)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::RegistryRefused, _("Session registry not initialised"));
	const ibSingleUserResult r = regPtr->SetSingleUser(this, on);
	switch (r) {
	case ibSingleUserResult::Granted:
		return;
	// ⭐⭐ THE SESSION'S OWN VARIETY, because these are not malfunctions and the caller can act on them.
	//
	// Both used to be ibBackendRuntimeException — "something went wrong" — which is the one thing they
	// are not: nothing is broken, somebody else is simply in the base. The TYPE now says who refused
	// and the Kind says which of the two situations it is, so a caller can wait, or offer to ask the
	// other user to leave, or (the restructuring's case) explain that the apply needs the base to
	// itself. Told apart by Kind rather than by matching the message text.
	case ibSingleUserResult::HeldByOther:
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::SingleUserHeld,
			_("Another session is in single-user mode"));
	case ibSingleUserResult::NotSole:
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::OthersActive,
			_("Cannot acquire single-user mode: other sessions are active"));
	case ibSingleUserResult::JobRunning:
		// Only jobs in the way — each ends by itself, so the request can be made again. Which one runs is in Active
		// Users (its activity); the refusal does not name it.
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::OthersActive,
			_("Cannot acquire single-user mode while a job is running. Try again when it finishes."));
	case ibSingleUserResult::Pending:
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::RegistryRefused,
			_("Single-user mode request did not complete"));
	}
}

ibValueModuleManagerRuntimeApplication* ibSession::CreateRoot(ibMetaDataApplicationBase* metaData)
{
	// Per-session root mm — replaces the legacy ibMetaDataApplicationFile
	// process-singleton. Each session owns its own copy of the metadata
	// tree's runtime state. CreateRoot only allocates; CreateMainModule
	// (compile) runs from RunDatabase after shared-module descriptors are
	// registered via OnBeforeRunMetaObject. Idempotent — second call with
	// the same metadata returns the existing root unchanged.
	if (metaData == nullptr)
		return nullptr;
	if (m_root)
		return m_root;
	auto* rootObject = metaData->GetRootMetaObject();
	if (rootObject == nullptr)
		return nullptr;

	m_root = ibValuePtr<ibValueModuleManagerRuntimeApplication>(
		new ibValueModuleManagerRuntimeApplication(metaData, rootObject));

	return m_root;
}

bool ibSession::CompileRoot()
{
	if (!m_root) return false;
	// This session's modules are compiled in ITS application's syntax, and it speaks its application's main
	// language when its user has none — the one it acquired, taken before the first compile. One server may hold
	// bases written in different syntaxes and different languages.
	const ibMetaDataApplicationBase* const metaData = GetMetaData();
	CompileStateOf(this)->m_codeStyle = ibApplicationWritesInWords(metaData)
		? ibProgramSyntax::syntax_ves : ibProgramSyntax::syntax_ces;
	if (metaData != nullptr) {
		m_translateState.m_defLanguageCode = metaData->GetLangCode();
		ResolveLanguage();
	}
	if (!m_root->CreateMainModule()) return false;

	// Runtime bring-up — formerly an explicit mm->AttachRuntime(s)
	// call from appData / webSession after CompileRoot. Folded in
	// here so callers see one entry point: compile + attach is the
	// session's own responsibility. AttachRuntime self-gates by
	// session kind (Enterprise / WebClient / Service execute; others
	// short-circuit), so no external wantsRuntime check is needed.
	// An application that does not start THROWS here (and from CreateMainModule above), and the
	// session is refused by whoever opens it — nothing below is built over a half-raised runtime.
	m_root->AttachRuntime(this);

	// SESSION PARAMETERS — filled BEFORE the access policy exists, and that order is the whole
	// point: the policy filters rows by what this module sets, so it has to run first. It also
	// runs for EVERY kind of session — client, web, background and scheduled job alike — which is
	// why it lives here and not beside beforeStart / onStart, events only an interactive client
	// ever fires.
	//
	// Inside a TRUSTED window: the module reads data itself (find the organisation for this user,
	// the period, whatever this application parameterises access by), and at this moment there is
	// nothing to filter that read by. Without the scope it would either be refused or, worse,
	// filtered by half-set values. The same door the role modules use for the same reason.
	SetSessionParameters();

	// RLS — build the session's access policy HERE, right AFTER runtime bring-up: the role modules
	// attach as shared modules DURING AttachRuntime, so their procUnits (FindSharedModule -> GetProcUnit)
	// are only live NOW — the policy ctor resolves + caches them once. Still before the session serves
	// any user query (CompileRoot finishes first), so it is in place before anything it must guard.
	// Studio never enforces (it runs off the edit-time manager, not this runtime root).
	if (!m_accessPolicy && !appData->StudioMode()) {
		// The registry's session already holds the application it was let in on. A session
		// built over an application it has not acquired yet (a test, a root created first)
		// still enforces the roles of the application its root was compiled against.
		const ibMetaData* meta = GetMetaData();
		if (meta == nullptr && m_root != nullptr && m_root->GetMetaManager() != nullptr)
			meta = m_root->GetMetaManager()->GetMetaData();
		m_accessPolicy = ibCreateRuntimeAccessPolicy(this, meta);
	}

	return true;
}

bool ibSession::EvaluateInRoot(const ibString& expression, ibValue& produced)
{
	produced = ibValue();
	if (expression.IsEmpty())
		return true;   // nothing to evaluate is not a failure

	ibValueModuleManagerRuntimeApplication* const root = GetManagerModule();
	const std::shared_ptr<ibProcUnit> rootUnit = root != nullptr ? root->GetProcUnit() : nullptr;

	if (!rootUnit) {
		produced = ibValue(ibString(_("this session has no root to evaluate against")));
		return false;
	}

	// THE ROOT'S OWN FRAME, and it never leaves this call — see the note in the header. It is the
	// only thing that carries both halves an evaluation needs: the bytecode the names compile
	// against, and the slots they resolve into.
	return ibProcUnit::Evaluate(expression, &rootUnit->m_cCurContext, produced, false);
}

bool ibSession::DestroyRoot()
{
	if (!m_root) return false;
	// The access policy caches the role-module procUnits resolved at CompileRoot; drop it so a later
	// CompileRoot rebuilds it against the recompiled modules (no stale procUnits after a reload).
	m_accessPolicy.reset();
	// Symmetric to CompileRoot: detach runtime before destroying the
	// main module so shared-module ProcUnits drop in order. Formerly
	// an explicit mm->DetachRuntime(s) call from webSession.
	m_root->DetachRuntime(this);
	return m_root->DestroyMainModule();
}

void ibSession::ClearRoot()
{
	m_accessPolicy.reset();   // rebuilt by the next CompileRoot (cached role procUnits go stale here)

	if (m_root) {
		m_root->DetachRuntime(this);
		m_root->DestroyMainModule();
		m_root = nullptr;
	}
}

void ibSession::AcquireMetaData()
{
	if (m_metaData)
		return;
	// ⭐ A STUDIO'S SESSION WORKS IN A WORLD OF ITS OWN (Max, 2026-10-20: *"the studio's metadata is held only
	// by the studio's session; the rest live with the active one, by reference count"*) — the application it
	// edits, made for it and held by it alone. The base's active one it leaves to the rest, and only an apply
	// replaces it.
	if (GetKind() == ibSessionKind::Studio) {

		// Held BEFORE it loads — a session's own application is the first answer `activeMetaData` gives on its
		// thread (ibApplicationInstance::GetActiveMetaData), and its loading asks for it. The session is bound to the
		// thread for its bring-up (NotifyAuthenticated), so the rights checked and the language pinned are its user's.
		m_metaData = ibMetaData::MakeShared<ibMetaDataApplicationStorage>(ib::AppDataCtorToken{ GetApplicationInstance(), GetKind() });

		// …and one that did not come up goes with the reference: nobody else holds it. One that refused — a person
		// without the right to the studio — goes with the session: the refusal burns it (ibSessionRegistry::Attach), its
		// holder lets it go, and the last reference with it.
		if (!m_metaData->OnInitialize(_app_start_default_flag) || !m_metaData->RunDatabase())
			m_metaData.reset();
	}
	else if (ibMetaDataApplicationBase* const active = ibApplicationInstance::GetActiveMetaData(GetApplicationInstance()))
		m_metaData = std::static_pointer_cast<ibMetaDataApplicationBase>(active->shared_from_this());
}

void ibSession::ReleaseMetaData()
{
	ClearRoot();
	m_metaData.reset();
}

void ibSession::EnsureRoot()
{
	// Wired by ibSessionRegistry::NotifyAuthenticated to land between
	// AcquireMetaData and OnAuthenticated (CompileRoot).
	// CreateRoot itself is idempotent; this wrapper just
	// guards on the acquired application so headless sessions
	// (Launcher, technical) without metadata don't fault.
	if (m_root) return;
	if (GetMetaData() == nullptr) return;
	// Studio never executes script — it has its own lightweight studio
	// module manager in the compile cache (ibValueModuleManagerStudio). No
	// per-session runtime root mm is created; studio-path consumers read the
	// manager module from the compile cache instead of session->GetManagerModule().
	if (appData->StudioMode()) return;

	// RLS — the access policy is NOT built here: it is built in CompileRoot, between module compile and
	// run, so its ctor can resolve the user's role-module procUnits (see there). The L3 door pulls it via
	// GetAccessPolicy(); no query fires before CompileRoot, so it is always in place when needed.
	CreateRoot(GetMetaData());
}

void ibSession::RefuseQuestion()
{
	ibString refusal;
	if (RefuseQuestion(&refusal))
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::WrongPhase, refusal);
}

bool ibSession::RefuseQuestion(ibString* refusal)
{
	// Only OnAccessRead / OnAccessWrite set the name; SetSessionParameters is not one of them.
	if (m_roleHandler != nullptr && !m_roleHandler->IsEmpty()) {
		if (refusal != nullptr)
			*refusal = ibBackendSessionException::Format(_("Role handler '%s' cannot ask the user"), *m_roleHandler);
		return true;
	}

	// ⭐ NO QUESTION FROM A SCRIPT IN AN OPEN TRANSACTION. The question waits for the person — a minute, a lunch — and
	// the transaction waits with it, holding every row it wrote or locked: whoever needs one of them waits for a person
	// at another desk. The asker is a script frame above the wait it may run on (m_runContextBase); with none, the
	// platform asks — the apply's ledger, inside the apply's transaction by design (ApplyApplication).
	if (m_procUnitState.GetCountRunContext() > m_procUnitState.m_runContextBase && m_dbHolder.IsActiveTransaction()) {
		if (refusal != nullptr)
			*refusal = _("A script cannot ask the user while a transaction is open: the transaction would hold its rows "
				"until the user answers. Ask before the transaction begins or after it ends.");
		return true;
	}
	return false;
}

const ibUserInfo& ibSession::GetUserInfo() const
{
	// A RENTED read (ibJobTenancy::Tenant) has no user of its own: it reads for the session that started it — its
	// owner, Server() — under that session's policy (GetAccessPolicy below) and under that session's RIGHTS, which
	// are asked of the user. So it answers the owner's, straight from the owner: whoever the owner works as, nobody
	// included.
	//
	// Only a rented read borrows. A client a server hosts answers its own user, or none — and none stays
	// none. The owner outlives the reference: the run holds its parent for its whole life (jobBackground.cpp).
	if (IsUnlisted())
		if (const std::shared_ptr<ibSession> owner = Server())
			return owner->m_userInfo;
	return m_userInfo;
}

const ibAccessPolicy* ibSession::GetAccessPolicy() const
{
	// Inside a trusted window (a role module runs privileged) the door must see
	// no policy even though m_accessPolicy is real — the handler's own queries
	// must not re-enter RLS. The bypass is CONSTRUCTIVE (ibAccessTrustScope is
	// the only thing that sets the flag), so it never masks a forgotten policy.
	if (m_accessTrusted)
		return nullptr;
	if (m_accessPolicy)
		return m_accessPolicy.get();

	// NO POLICY OF ITS OWN — A RENTED READ ANSWERS ITS OWNER'S. A session builds a
	// policy at CompileRoot, out of the user's role modules; a session with no
	// identity and no runtime therefore has none to build. A RENTED run is exactly
	// that (see ibJobTenancy): it reads on behalf of the session that started it —
	// its owner, Server() — so the rows it may see are the rows that session may
	// see, and the policy that says so already exists, straight from the owner (as
	// its user is, GetUserInfo) rather than a second copy that could answer
	// differently.
	//
	// The owner's TRUST flag is deliberately not consulted: a trusted window is a
	// property of what the owner is doing on its own thread, and lifting
	// enforcement here because the owner happens to be inside one would be a
	// bypass nobody asked for. Only a rented read borrows: a client a server hosts
	// answers its own policy, or none.
	if (IsUnlisted())
		if (const std::shared_ptr<ibSession> owner = Server())
			return owner->m_accessPolicy.get();
	return nullptr;
}

void ibSession::Cancel()
{
	// THIS session's base, through its registry - not the thread's. A cancel arrives on any thread: a kick on
	// the registry's, which works for no base, and asking "the current one" there threw and stopped the
	// application (2026-10-01).
	ibJobManager* const jobs = ibApplicationInstance::GetJobManager(GetApplicationInstance());
	const std::vector<std::shared_ptr<ibSession>> tenants =
		jobs != nullptr ? jobs->TenantsOf(this) : std::vector<std::shared_ptr<ibSession>>();
	ibJournalInfo(ibT("cancel"), ibT("session %s: cancel - its connection, its runtime, %u tenant(s)"),
		GetId(), static_cast<unsigned>(tenants.size()));
	// The database first, then the runtime: the statement running now answers with the interruption, and
	// the runtime, told next, throws it again at every level until the run is out — and lowers it itself.
	Holder()->Cancel();
	// ⭐ A CANCEL IS FOR WHAT IS RUNNING. A job's session is its run — made for one and ended with it — so there
	// it stands whatever it finds, for the script or the native loops still to come. A host's (the
	// application's, a web client's) runs one script after another, so there it is only for a script that is
	// running: Running becomes Cancelled, and Idle stays Idle. A cancel raised between two scripts used to stay
	// up with nobody to lower it — the debugger's Pause on an idle application left every native read of that
	// session throwing the interruption until some script happened to start (audit 2026-09-12). One atomic step
	// either way, so a script that starts or ends meanwhile is never left holding a cancel it was not given; the
	// statement in flight, if any, has already been told above by its connection.
	if (IsJobSessionKind(GetKind()))
		m_procUnitState.m_runState = ibRunState::Cancelled;
	else {
		ibRunState running = ibRunState::Running;
		m_procUnitState.m_runState.compare_exchange_strong(running, ibRunState::Cancelled);
	}
	// Work that waits for its client (ibWorkerPool::Await — a question on the web) hears it too, a script's or the
	// engine's own (the wait is a run of its own when no script is under it): rung, it finds the run cancelled and
	// throws the interruption up the work that asked.
	if (ibWorkerPool* const pool = GetWorkerPool())
		pool->Wake(this);
	for (const std::shared_ptr<ibSession>& tenant : tenants)
		tenant->Cancel();
}

ibSession* ibSession::Current()
{
	// Hot path — runs from BackendError handlers, logging, every script
	// opcode that asks for the current session. Must tolerate pre-appData
	// (bootstrap statics) and post-appData (process teardown listeners)
	// states without faulting.
	//
	// ⚠ THE GATE ASKS THE PROCESS, NOT A BASE. The base is found THROUGH the session (`appData` is the
	// session's), so a session found through "the current base" would be a circle.
	// docs/private/multi-base-process.md § 3.1.
	if (ibApplicationHost::IsEmpty())
		return nullptr;

	// The thread's own copy of its binding, while no binding has changed since it was read (t_binding).
	const ibThreadBinding cached = t_binding;
	const bool cachedIsCurrent = cached.m_epoch == s_bindingEpoch.load(std::memory_order_acquire);
	if (cachedIsCurrent && cached.m_session != nullptr)
		return cached.m_session;

	const auto tid = std::this_thread::get_id();

	// ⭐⭐ A THREAD THAT BOUND ITSELF MEANS IT — and it is asked FIRST, before the debug redirect below,
	// because a binding is a STATEMENT and the redirect is a GUESS. A debug handler that has been told
	// which stop it is working on binds that session for the length of the work; one that has not been
	// told falls through to the guess, as everything did before. (The evaluations need neither now: they
	// run on the stopped thread itself — RunInParkedSession in debugServer.cpp.)
	//
	// 🛑 THE GUESS USED TO WIN. With two runtimes stopped — an application at its own startup breakpoint
	// and a background run inside a print — every evaluation was worked out in the FIRST of them, while
	// the stack and the locals on screen belonged to the second (2026-09-25).
	//
	// Read from the map only when the copy is stale; a current copy saying "no binding" skips it. The
	// epoch is read UNDER the lock, where no writer can move it, so it names exactly the map state read.
	if (!cachedIsCurrent) {
		std::shared_lock<std::shared_mutex> lk(s_currentMutex);
		const uint64_t epoch = s_bindingEpoch.load(std::memory_order_acquire);
		if (auto it = s_currentByThread.find(tid); it != s_currentByThread.end()) {
			if (auto sp = it->second.lock()) {
				t_binding = { epoch, sp.get() };
				return sp.get();
			}
		}
		t_binding = { epoch, nullptr };
	}

	// AN UNBOUND THREAD is answered by the registry of the base it is bound to (the thread that opened it), or
	// by the one it registered with as a debug worker (the debugger's connection). A thread with neither has
	// no registry to ask, and this hot path answers "no session" rather than throw.
	ibSessionRegistry* regPtr = ibApplicationInstance::GetSessionRegistry(ibApplicationInstanceScope::Current());
	if (regPtr == nullptr)
		regPtr = ibSessionRegistry::ForDebugThread();
	if (regPtr == nullptr) return nullptr;
	auto& reg = *regPtr;

	// Debug-thread redirection: a thread registered as a debug-server
	// worker resolves Current() to "whichever script thread is parked
	// at a breakpoint right now" (front of the FIFO queue maintained
	// by EnterDebugLoop / LeaveDebugLoop). Lets debug command handlers
	// (Eval, ExpandExpression, EvalToolTip, EvalAutocomplete) reach
	// the right session through the same Current() call other code
	// uses, without an explicit sid threaded through every handler.
	if (reg.IsDebugThread(tid)) {
		// Raw out of a temporary hold — the caller keeps nothing, and the
		// session stays alive because its owner does. Debug commands run
		// synchronously while the script thread is parked, so it cannot
		// go away for the duration of the handler.
		if (auto s = reg.GetActiveDebugTarget().Share()) return s.get();
		// No session parked → fall through to the regular path below
		// so a debug worker can still observe its own Studio-side
		// connection on a thread that was bound separately.
	}

	// ONE RULE, EVERY HOST: the calling thread's own binding, else the fallback.
	//
	// There used to be two. Single mode meant "one session per process — hand the
	// lone map entry to whoever asks, regardless of thread", and that was true
	// right up until a desktop process stopped having one session. It has not had
	// one for a while: the job manager gives platform jobs their own, background
	// runs take their own, and a window's reader takes one more. With two entries
	// `begin()` on an unordered_map is an arbitrary one of them, so the UI thread
	// could resolve to a reader's session and a reader's thread to the window's —
	// silently, and differently from run to run.
	//
	// The fix is not a better Single; it is not having one. A thread that bound
	// itself means it (that is the whole point of ibSessionScope, asked at the top
	// of this function), and a thread that did not gets the base's fallback — the
	// process's own session there, which on a desktop IS the lone session the old
	// branch was reaching for (never a job's: see OnAuthenticated in appData.cpp).
	return reg.GetFallback();
}

ibSession* ibSession::GetByThread(std::thread::id tid)
{
	ibSessionRegistry* const regPtr = ibApplicationInstance::GetSessionRegistry();
	if (regPtr == nullptr) return nullptr;
	// Same one rule as Current(), for a named thread rather than this one.
	std::shared_lock<std::shared_mutex> lk(s_currentMutex);
	if (auto it = s_currentByThread.find(tid); it != s_currentByThread.end()) {
		if (auto sp = it->second.lock()) return sp.get();
	}
	return regPtr->GetFallback();
}

std::vector<std::pair<std::thread::id, ibSession*>> ibSession::SnapshotByThread()
{
	std::shared_lock<std::shared_mutex> lk(s_currentMutex);
	std::vector<std::pair<std::thread::id, ibSession*>> out;
	out.reserve(s_currentByThread.size());
	for (const auto& kv : s_currentByThread) {
		// Skip expired entries — the binding's session was destroyed.
		// Snapshot reflects live state, not historical bindings.
		if (auto sp = kv.second.lock())
			out.emplace_back(kv.first, sp.get());
	}
	return out;
}

void ibSession::BindSessionToThread(ibSession* s, std::thread::id tid)
{
	std::unique_lock<std::shared_mutex> lk(s_currentMutex);
	if (s != nullptr)
		// weak_from_this doesn't throw if the session isn't
		// yet wrapped in a shared_ptr — returns expired weak_ptr in
		// that case. All ibSession instances are made via make_shared
		// in the registry's typed factory, so by the time anyone calls
		// Bind the shared control block exists. If a future code path
		// constructs ibSession on the stack, the binding silently
		// expires on next lookup — safer than dangling raw pointer.
	{
		s_currentByThread[tid] = s->weak_from_this();
	}
	else
	{
		s_currentByThread.erase(tid);
	}
	
	BindingsChanged();
	// Interpreter state needs no separate setup — ibSession::GetPUState()
	// resolves via Current() each call, so the binding above is the
	// single point that "switches" the state visible to this thread.
}

void ibSession::UnbindThread(std::thread::id tid)
{
	std::unique_lock<std::shared_mutex> lk(s_currentMutex);
	s_currentByThread.erase(tid);
	
	BindingsChanged();
}

void ibSession::UnbindSession(ibSession* s)
{
	// Idempotent cleanup. Erases entries pointing to `s` AND any expired
	// weak_ptr entries we encounter while iterating — defensive, since
	// the bindings would auto-expire on next lookup anyway. Caller still
	// passes raw `ibSession*` (this) for ergonomics.
	std::unique_lock<std::shared_mutex> lk(s_currentMutex);
	for (auto it = s_currentByThread.begin(); it != s_currentByThread.end();) {
		auto locked = it->second.lock();
		if (!locked || (s != nullptr && locked.get() == s))
			it = s_currentByThread.erase(it);
		else
			++it;
	}
	
	BindingsChanged();
}

// A sessionless FRAME fallback lived here — a raw thread_local pointer with a
// setter, so a host with no session could still say where output goes. It was
// never once called: nothing in the tree set it, and the seam it promised was
// documented rather than used. A host that wants to catch output overrides the
// context value that DECLARES the output verb, which is one mechanism instead of
// two and has no lifetime to get wrong. (`ts_fallbackPUState` below is the real
// one and stays: it holds STATE by value, not a pointer somebody must remember
// to take back.)
ibBackendDocFrame* ibSession::CurrentFrame()
{
	ibSession* s = Current();
	if (s == nullptr)
		return nullptr;

	// A force-exiting session hands out no window. The frame is still
	// there and still owns the session — this says nothing about lifetime,
	// and the closing sequence itself does not come this way (it holds its
	// frame directly). It says that from the outside the window is already
	// gone: nothing may open a form on it, ask a question through it, or
	// draw into it while it is going down.
	//
	// One gate instead of one per question, because "no frame" is a state
	// every caller already knows how to be in: the save prompts read it as
	// "ok to close", the status / message / refresh calls become no-ops,
	// and the context functions answer that they are not available.
	if (s->IsForceExit())
		return nullptr;

	return s->GetFrame();
}

ibProcUnitState* ibSession::PUStateOf(ibSession* session)
{
	if (session != nullptr)
		return &session->m_procUnitState;

	// Sessionless fallback — coderunner.exe, the test binary, and any other host
	// that runs ad-hoc scripts without a session needs a real ibProcUnitState to
	// back m_currentRunModule / the run-context stack / error_place during Compile
	// + Execute. thread_local so concurrent sessionless callers each get their own
	// — no shared mutation, no race.
	//
	// It lives HERE rather than in GetPUState because this is the function that
	// answers "given the session (or the lack of one), which state?". The first
	// version delegated to GetPUState() instead, which calls Current() — so a
	// caller who had already resolved the session to nullptr paid for a SECOND
	// resolution to be told the same thing. That is exactly the case the test and
	// benchmark binaries run in, which is why a profile of them showed the whole
	// point of this function not firing.
	static thread_local ibProcUnitState ts_fallbackPUState;
	return &ts_fallbackPUState;
}

ibCompileState* ibSession::CompileStateOf(ibSession* session)
{
	if (session != nullptr)
		return &session->m_compileState;

	// Sessionless fallback — coderunner, the tests: each thread its own, here and not in GetCompileState for
	// the reason PUStateOf gives.
	static thread_local ibCompileState ts_fallbackCompileState;
	return &ts_fallbackCompileState;
}

ibTranslateState* ibSession::TranslateStateOf(ibSession* session)
{
	if (session != nullptr)
		return &session->m_translateState;

	// Sessionless fallback — coderunner, the tests: each thread its own, here and not in GetTranslateState for
	// the reason PUStateOf gives.
	static thread_local ibTranslateState ts_fallbackTranslateState;
	return &ts_fallbackTranslateState;
}

// The words of a Locale a language or a base names; null where it names none, or one ICU has no data for: a month's name in it
// is a refusal (ibCalendarName).
static const ibDictionary* DictionaryOfLocale(const ibString& locale)
{
	return ibLanguageOf(locale).IsEmpty() ? nullptr : ibDictionary::ForLanguage(locale);
}

void ibSession::ResolveLanguage()
{
	m_translateState.Resolve();
	// ⭐ THE CODE BINDS THE APPLICATION'S TEXTS, THE LOCALE THE PLATFORM'S (Max, 2026-12-17): the engine speaks to the session in
	// the Locale of the language whose texts it reads — uk_UA for a Ukrainian, en_US for an English one.
	const ibMetaDataApplicationBase* const metaData = GetMetaData();
	m_dictionary = metaData != nullptr ? DictionaryOfLocale(metaData->GetLangLocale(GetLanguageCode())) : nullptr;

	const ibApplicationInstance* const base = GetApplicationInstance();
	m_numberDictionary = base != nullptr ? base->GetDictionary() : nullptr;
	if (m_numberDictionary == nullptr && metaData != nullptr)
		m_numberDictionary = DictionaryOfLocale(metaData->GetLangLocale(metaData->GetLangCode()));
	if (m_numberDictionary == nullptr && base != nullptr)
		m_numberDictionary = DictionaryOfLocale(base->GetLocale());
}

const ibDictionary* ibSession::GetDictionary() const
{
	if (m_dictionary != nullptr)
		return m_dictionary;
	const ibApplicationInstance* const base = GetApplicationInstance();
	return base != nullptr ? base->GetDictionary() : nullptr;
}

ibString ibSession::GetLocale() const
{
	if (const ibDictionary* const speaking = GetDictionary())
		return speaking->GetLanguage();
	const ibApplicationInstance* const base = GetApplicationInstance();
	return base != nullptr ? base->GetLocale() : ibString();
}

void ibSession::WakeDebugLoop()
{
	// Mark the session for cancellation and pop any parked debug loop.
	//
	// Step 1 — set m_forceExit so ibProcUnit::Execute's opcode loop
	// unwinds on the next iteration (after returning from DoDebugLoop)
	// instead of resuming user script. We bypass RequestForceExit
	// because its OnForceExit side effect (a host's exit hook) may kill
	// the entire process; here we want to cancel only THIS session's interpreter.
	// Direct atomic store; deduplication against a later RequestForceExit
	// is fine since the destroy path doesn't follow up with one.
	m_forceExit.store(true, std::memory_order_release);
	// Step 2 — flip the debug-park flag and notify the per-session CV
	// so a script worker parked in ibDebuggerServer::DoDebugLoop
	// returns immediately. Mirrors the per-session wake performed by
	// ibDebuggerServer::WakeDebugSession on studio disconnect — same
	// graceful LeaveLoop is sent on the wire when the loop unwinds.
	m_debug.m_debugLoop = false;
	std::lock_guard<std::mutex> lk(m_debug.m_mutex);
	m_debug.m_cv.notify_all();
}

bool ibSession::OnClose(bool /*force*/)
{
	// A forced close has already cancelled the work (Close). The teardown goes BEHIND that work, on this
	// session's own worker: run where the close arrives — the registry thread, for a kick — it waited five
	// seconds for the script to unwind and then took the runtime down under it if it had not. Queued, it runs
	// once the script is out, whatever that takes, and the registry thread waits for nobody. Where nothing can
	// run it — no pool (it then ran inline), a stopped one, a session nobody holds by shared_ptr — it runs here.
	const std::shared_ptr<ibSession> self = weak_from_this().lock();
	if (!self) {
		Teardown();
		return true;
	}
	// Not waited for once it is queued — so what the teardown throws is said in the task (the pool hands an exception
	// to the future only, and this one is dropped).
	std::future<void> queued = Submit([self]() {
		try {
			self->Teardown();
		}
		catch (const std::exception& err) {
			ibJournalWarning(ibT("session"), ibT("a session's teardown ended with an exception: %s"), ibString::FromUTF8(err.what()));
		}
		catch (...) {
			ibJournalWarning(ibT("session"), ibT("a session's teardown ended with an exception"));
		}
	});
	if (queued.valid() && queued.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
		try { queued.get(); }
		catch (...) { Teardown(); }   // refused (a stopped pool) — or it threw, and a second call is a no-op
	}
	return true;
}

void ibSession::RequestForceExit()
{
	// Raise the flag only. The interpreter observes it on its next opcode
	// loop iteration and unwinds. Announcing the close is NOT done here —
	// Close() does that exactly once, right after calling us; doing it in
	// both places fired OnClose twice on every forced close.
	if (m_forceExit.exchange(true, std::memory_order_acq_rel))
		return;   // already requested

	// Registry fan-out — covers session kinds with nothing of their own
	// to close (wes' WebServer technical session). Without it,
	// a debug-thread Current() that falls back to the system row would
	// close it but no host listener would learn about it. Tolerate a
	// post-teardown trigger silently — there's no one left to notify.
	if (auto* reg = RegistryOf(*this))
		reg->NotifyForceExit(this);
}

ibWorkerPool* ibSession::GetWorkerPool() const
{
	ibSessionRegistry* const regPtr = RegistryOf(*this);
	return regPtr != nullptr ? regPtr->GetWorkerPool() : nullptr;
}

std::future<void> ibSession::Submit(std::function<void()> task)
{
	if (ibWorkerPool* pool = GetWorkerPool())
		return pool->Submit(this, std::move(task));

	// No pool for this session: either none is installed in the process,
	// or the session answered nullptr on purpose because its work belongs
	// on the calling thread (the desktop GUI session). Run inline so the
	// future contract still holds — the call returns with it already
	// fulfilled, or carrying the exception the task threw.
	//
	// BOUND EITHER WAY. A worker takes an ibSessionScope around every task it
	// drains, and work that runs here must not be the exception to that: what a
	// task resolves through Current() — the interpreter state, the connection, the
	// access policy the query layer reads — would otherwise be somebody else's.
	// The case that made it visible is a RENTED read: it mints a session precisely
	// to get a connection of its own, and unbound it would go straight back to
	// reading through the parent's, which is the one that is busy.
	//
	// Costs nothing where the binding already holds (the GUI session submitting to
	// itself, a re-entrant submit from inside this session's own worker): the scope
	// saves and restores whatever was there.
	ibSessionScope scope(this);
	std::promise<void> p;
	try { task(); p.set_value(); }
	catch (...) { p.set_exception(std::current_exception()); }
	return p.get_future();
}

ibString ibSession::Reason() const
{
	std::lock_guard<std::mutex> lk(m_mtx);
	return m_reason;
}

void ibSession::SetReason(const ibString& reason)
{
	std::lock_guard<std::mutex> lk(m_mtx);
	m_reason = reason;
}

void ibSession::Transition(ibSessionState next, const ibString& reason)
{
	{
		std::lock_guard<std::mutex> lk(m_mtx);
		if (!reason.IsEmpty()) m_reason = reason;
		m_state.store(next, std::memory_order_release);
	}
	// notify_all — multiple producers may wait on different predicates
	// (WaitForState vs WaitForAuth). Spurious wakes short-circuit via the
	// predicate lambda.
	m_cv.notify_all();
}

void ibSession::TransitionAuth(ibAuthState next, const ibString& reason)
{
	{
		std::lock_guard<std::mutex> lk(m_mtx);
		if (!reason.IsEmpty()) m_reason = reason;
		m_auth.store(next, std::memory_order_release);
	}
	m_cv.notify_all();
}

ibSessionState ibSession::WaitForState(ibSessionState from, std::chrono::milliseconds timeout)
{
	std::unique_lock<std::mutex> lk(m_mtx);
	m_cv.wait_for(lk, timeout, [this, from]{
		return m_state.load(std::memory_order_acquire) != from;
	});
	return m_state.load(std::memory_order_acquire);
}

ibAuthState ibSession::WaitForAuth(ibAuthState from, std::chrono::milliseconds timeout)
{
	std::unique_lock<std::mutex> lk(m_mtx);
	m_cv.wait_for(lk, timeout, [this, from]{
		return m_auth.load(std::memory_order_acquire) != from;
	});
	return m_auth.load(std::memory_order_acquire);
}

ibSession::OpenResult ibSession::Open(const ibString& user, const ibString& password)
{
	// Must be Added (registry accepted the session) and never tried — a session is let in once (Attach refuses another).
	// ⭐ Failed IS THE NAME OR THE PASSWORD: a session that cannot be let in for any other reason RAISES it, so its client
	// says why instead of asking for a password nobody questioned (2026-12-14).
	if (State() != ibSessionState::Added)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::RegistryRefused, _("the session is closing"));

	ibSessionRegistry* const regPtr = RegistryOf(*this);
	if (regPtr == nullptr)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::RegistryRefused, _("Session registry not initialised"));
	auto& reg = *regPtr;
	if (reg.IsFatal())
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::RegistryRefused, _("registry not running"));

	// A refusal is the name or the password: the client's login window asks again. A registry that did not write the
	// login throws (RegistryRefused) — nothing was said of the creds, and a dialog would ask for a password that was
	// never the question. Let in, the session is up: Attach ran the whole start, and bound this session for it, so a
	// breakpoint hit inside resolves Current() to THIS session.
	return reg.Attach(this, user, password) ? OpenResult::Authenticated : OpenResult::Failed;
}

// --- ibSandboxScope ----------------------------------------------------

ibSandboxScope::ibSandboxScope(ibSession* session)
	: m_layer(session != nullptr ? session->EnsureConnection() : nullptr), m_tried(eval_testing)
{
	if (m_layer == nullptr)
		ibBackendException::Error(_("There is no connection to the base, so there is nothing to try this over and no transaction to undo it with"));
	m_within = m_layer->IsActiveTransaction();
	ibDbTxOptions tried;
	tried.rollbackOnly = true;
	m_layer->BeginTransaction(tried);
}

// A transaction left open would hold its locks on a live base, so the levels the work itself left open go with it. One that could not
// be rolled back went with its connection: nothing of it is kept either.
ibSandboxScope::~ibSandboxScope()
{
	try {
		do
			m_layer->RollBack();
		while (!m_within && m_layer->IsActiveTransaction());
	}
	catch (const ibCoreException& error) {
		ibJournalError(ibT("session"), ibT("A sandbox could not be rolled back: %s"), error.GetErrorDescription());
	}
	catch (...) {
		ibJournalError(ibT("session"), ibT("A sandbox could not be rolled back"));
	}
}

// --- ibSessionThreadBinding --------------------------------------------

ibSessionThreadBinding::ibSessionThreadBinding(ibSession* s) noexcept
	: m_tid(std::this_thread::get_id())
{
	ibSession::BindSessionToThread(s, m_tid);
}

ibSessionThreadBinding::~ibSessionThreadBinding()
{
	ibSession::UnbindThread(m_tid);
}

// --- per-session state, keyed by type (see ibSession::Local) ------------

std::shared_ptr<void> ibSession::FindLocal(const std::type_index& key) const
{
	for (std::size_t i = 0; i < m_locals.size(); ++i)   // by index — no iterator to register (see m_locals)
		if (m_locals[i].first == key)
			return m_locals[i].second;
	return std::shared_ptr<void>();
}

void ibSession::SetLocal(const std::type_index& key, const std::shared_ptr<void>& value)
{
	for (std::size_t i = 0; i < m_locals.size(); ++i)
		if (m_locals[i].first == key) {
			m_locals[i].second = value;
			return;
		}
	m_locals.emplace_back(key, value);
}

// --- ibSessionScope -----------------------------------------------------

ibSessionScope::ibSessionScope(ibSession* s)
{
	const std::thread::id tid = std::this_thread::get_id();
	std::unique_lock<std::shared_mutex> lk(s_currentMutex);
	auto it = s_currentByThread.find(tid);
	// Save the previous binding as a weak_ptr COPY (not raw). If the
	// referenced session is destroyed while this scope is alive, the
	// dtor's restore-step lock()s and either falls back to "no binding"
	// or restores a still-live session — never resurrects a freed
	// pointer. Was the root cause of the rapid-F5 UAF in CurrentFrame
	// (see project_refresh_execute_crash 2026-04-27).
	if (it != s_currentByThread.end()) m_prev = it->second;
	if (s != nullptr) {
		s_currentByThread[tid] = s->weak_from_this();
	}
	else
	{
		s_currentByThread.erase(tid);
	}
	
	BindingsChanged();
	// Interpreter state — no separate cache to manage. ibSession::GetPUState()
	// resolves through Current() each call; the binding update above is
	// what makes the new session's state visible.
}

ibSessionScope::~ibSessionScope()
{
	const std::thread::id tid = std::this_thread::get_id();
	std::unique_lock<std::shared_mutex> lk(s_currentMutex);
	if (auto sp = m_prev.lock())
		s_currentByThread[tid] = m_prev;   // weak_ptr copy of still-live binding
	else
		s_currentByThread.erase(tid);

	BindingsChanged();
}

// --- ibSingleUserScope --------------------------------------------------

ibSingleUserScope::ibSingleUserScope(ibSession* s)
{
	if (s == nullptr || s->IsSingleUser() || RegistryOf(*s) == nullptr)
		return;
	s->SetSingleUser(true);   // refused in the session's words, which the caller hands back
	m_session = s;
}

// The registry's own verb, not the session's: the session's raises on a refusal, and a destructor does not raise.
ibSingleUserScope::~ibSingleUserScope()
{
	if (m_session == nullptr)
		return;
	if (ibSessionRegistry* const registry = RegistryOf(*m_session))
		registry->SetSingleUser(m_session, false);
}

std::shared_ptr<ibDatabaseLayer> ibSession::DatabaseLayer()
{
	ibSession* sess = ibSession::Current();
	// A programming fault at the boundary rather than a condition of the base — something asked for
	// session-scoped state from a thread that has no session bound. Typed so a caller that can cope
	// (a job registering itself before a base is open, a test) tells it apart from "the base refused"
	// without reading the message: jobRegister.cpp already does exactly that one level up.
	if (sess == nullptr)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoSession,
			_("ses_query: no active session"));
	// Single entry — holder's EnsureConnection resolves TX > scope >
	// fresh Checkout (auto-bound as scope). See connectionHolder.h.
	auto conn = sess->EnsureConnection();
	if (!conn || !conn->IsOpen())
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("ses_query: session failed to acquire a database connection"));
	return conn;
}
