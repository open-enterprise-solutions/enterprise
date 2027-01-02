#ifndef __IB_SESSION_H__
#define __IB_SESSION_H__

// ibSession — per-session record owned by ibSessionRegistry. Identity
// (guid, user, computer, app mode, started) + runtime state machine
// (lifecycle / auth) + script bindings (module manager, ProcUnit map).
//
// Renamed from ibSessionContext as part of the session-registry
// refactor. The thread's binding (ibSessionScope, Current()) is the road
// this platform takes to "which session — and which base — is this code
// working for": a process of several bases resolves its base through it
// (docs/private/multi-base-process.md). Passing a session explicitly where
// one is already in hand remains the better spelling.

#include "backend/backend.h"
#include "backend/userInfo.h"
#include "backend/appData.h"      // ibRunMode
#include "backend/backend_exception.h"
#include "backend/compiler/value.h" // ibValue (base for ibValuePtr)
#include "backend/compiler/procUnitState.h"   // ibProcUnitState — per-session interpreter swap target
#include "backend/compiler/compileState.h"    // ibCompileState — per-session compiler state
#include "backend/translateState.h"           // ibTranslateState — per-session translation state
#include "backend/value_ptr.h"    // ibValuePtr for m_root
#include "backend/databaseLayer/connectionHolder.h"   // ibDatabaseConnectionHolder for m_dbHolder
#include "backend/databaseLayer/connectionScope.h"    // ibConnectionScope for OpenScope return type

#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

class ibValueModuleManager;
class ibValueModuleManagerRuntimeApplication;
class ibRuntimeModuleDataObject;
class ibProcUnit;

#include "backend/databaseLayer/connectionHolder.h"
struct ibRunContext;
class ibMetaData;
class ibValueMetaObjectApplication;
class ibAccessPolicy;   // RLS — the L3 door pulls it opaquely; concrete impl is session-side
class BACKEND_API ibBackendDocFrame;

// ------------------------------------------------------------------
// ibSessionState — lifecycle axis. Advances strictly forward through
// Created → Added → Stopping → Gone, with Rejected as a terminal
// branch out of Created. Auth axis lives in ibAuthState separately.
// ------------------------------------------------------------------
enum class ibSessionState : int {
	Created   = 0,  // object constructed, not yet submitted to registry
	Added     = 1,  // policies passed, row in sys_session, lock held
	Rejected  = 2,  // terminal: policy veto / DbError / duplicate guid
	Stopping  = 3,  // ~ticket or Kick in progress
	Gone      = 4,  // row DELETED, lock released, safe to destroy
};

// ------------------------------------------------------------------
// ibAuthState — auth axis, independent of lifecycle. A session can be
// Anonymous (anonymous phase while the login dialog / cookie is open,
// or technical session that never attaches a user) and switch to
// Authenticated via Attach. AuthFailed is non-terminal — retry is
// legal within the same session.
// ------------------------------------------------------------------
enum class ibAuthState : int {
	Anonymous     = 0,
	Authenticated = 1,
	AuthFailed    = 2,  // retry allowed; session still Added
};

// ------------------------------------------------------------------
// ibSessionKind — WHAT A SESSION IS: the studio, the workspace, a job,
// a server's own login. The process says only how it holds the base
// (ibRunMode); a file base has its studio, its workspace and its jobs as a
// server does. A file base is started as something — its first session is that
// (the studio's window, the workspace's window); a server is started as the
// server — its first session is its own, and the clients of every kind come
// later. A number on disk (sys_session.kind): never renumbered.
// ------------------------------------------------------------------
enum class ibSessionKind : int {
	Unknown    = 0,                    // nobody said
	Service    = 4,                    // a server's own login
	// A job's own session. A job is not a way of running the process: any host
	// can hold one alongside its normal sessions, so "what kind of session is
	// this" is not answerable from how the process was started.
	//
	// THREE kinds rather than one, because an administrator looking at Active
	// Users has a different decision for each. A stuck BackgroundJob has a user
	// waiting on it and a form to tell. A stuck ScheduledJob belongs to the
	// application — someone wrote it, and it will come back on its interval
	// whether or not this run is killed. A stuck SystemJob is the engine's own
	// housekeeping, which is safe to kill precisely because it is housekeeping
	// (a skipped fold costs a slightly wider read and nothing else). Collapsing
	// them into one row type would hide exactly the distinction that decides
	// whether to wait or to kick.
	BackgroundJob = 101,   // started by hand from script, under the caller's identity
	ScheduledJob  = 102,   // declared by the application, runs on its interval
	SystemJob     = 103,   // the platform's own (totals fold, maintenance)

	// A CLIENT OF THE PROTOCOL working in the application — the workspace, the web, the assistant (frmserver):
	// a person at it, whatever process hosts it. Its run mode is its host's — a server's or a file base's — so the
	// kind is what says what it is.
	Workspace     = 104,
	// …working on the application — the studio: no runtime, the one studio of the base.
	Studio        = 105,
	// ONE REQUEST TO AN HTTP SERVICE of the application (backend/httpService/httpServiceCall.h): made for the
	// request, under the identity it came with, and ended once it is answered. Nobody sits at it.
	HttpService   = 106,
	// AN ASSISTANT FROM OUTSIDE, signed in at the base's assistant address (OAuth, backend/served/oauthServer.h): the
	// session its grant works in, under the account it signed in as, ended when it falls idle. Nobody sits at it either.
	Assistant     = 107,
	// THE TESTING APPLICATION, and each run of a scenario it makes (frmserver/schema/testing/scenarios.h): the application is there
	// and its runtime, and NOTHING IS KEPT — its own start is run in a sandbox (ibSandboxScope), and so is every test.
	Testing       = 108,

};

// IS THIS SESSION A JOB — one of the three above, whatever host it lives in.
//
// Worth one question because a job lives in whatever process started it — the
// studio's, the workspace's, a server — and is none of them. The KIND is what
// answers, and this is the shorthand for asking.
inline bool IsJobSessionKind(ibSessionKind k) {
	return k == ibSessionKind::BackgroundJob
	    || k == ibSessionKind::ScheduledJob
	    || k == ibSessionKind::SystemJob;
}

// …DOES SOMEBODY WORK IN THE APPLICATION HERE — the workspace, and the testing application, which runs the same and keeps nothing.
inline bool IsWorkspaceSessionKind(ibSessionKind k) {
	return k == ibSessionKind::Workspace
	    || k == ibSessionKind::Testing;
}

// ------------------------------------------------------------------
// ibPriority — request priority for ibSessionRegistry's single-consumer
// queue. Strict descending: all Urgent drained before any Normal, etc.
// Default for Submit is Normal; callers escalate explicitly when
// needed (Remove/Kick/Stop get Urgent; SetActivity gets Low).
// ------------------------------------------------------------------
enum class ibPriority : int {
	Urgent     = 0,
	Normal     = 1,
	Low        = 2,
	Background = 3,
};

// ------------------------------------------------------------------
// ibSessionIdentity — immutable (after Add) descriptor of who/what
// this session represents. Populated by the producer at Connect time;
// the registry never mutates it except through explicit Attach (which
// fills user fields).
// ------------------------------------------------------------------
struct BACKEND_API ibSessionIdentity {
	ibGuid       m_guid;              // PK in sys_session.session
	ibString     m_userName;          // empty = anonymous phase / technical
	ibString     m_userGuid;           // sys_user row, empty before Attach
	ibString     m_computer;          // hostname
	ibString     m_address;            // "host:port" for web; "" for desktop
	ibRunMode    m_appMode;            // how its process holds the base: a file base, a server, …
	ibDateTime   m_started;
	int          m_pid = 0;            // OS pid — for kick / attach debugger
};

// ------------------------------------------------------------------
// ibSession — the record itself.
// Fields split into three groups:
//   - identity: immutable post-Add (except userInfo via Attach)
//   - state: atomic axes + activity string under mutex
//   - runtime: per-session ProcUnit map + module manager + raw password
//
// Single-consumer registry thread reads/writes identity+runtime
// freely; producers interact via the registry queue. State transitions
// are notified via m_cv so WaitState() can block producer threads
// safely.
//
// Inherits std::enable_shared_from_this so a request to the registry
// (Attach, Remove, SetActivity) carries the session without an
// ibSessionTicket in the call path — the request's shared_ptr<ibSession>
// is minted via shared_from_this(), safe because every ibSession instance
// is created via std::make_shared (registry path) or the typed factory.
// ------------------------------------------------------------------
class BACKEND_API ibSession
	: public std::enable_shared_from_this<ibSession> {
public:
	// kind = what this session does in the running process. The process-
	// level run mode (how the exe was launched) lives on appData and is
	// the same for every session inside a process — not duplicated here.
	ibSession(ibString id, ibSessionKind kind);

	// Virtual — ibGUISession (desktop) and ibWebClientSession (per web
	// tab) hang off this. The holder is the only strong reference (the
	// registry indexes weakly); the concrete dtor runs through the
	// virtual chain when that holder is released.
	virtual ~ibSession();

	ibSession(const ibSession&)            = delete;
	ibSession& operator=(const ibSession&) = delete;

	// The window driving this session, for backend callers that need to
	// reach the UI (CurrentFrame, script-side CreateNewForm). Each kind
	// answers from wherever its window already is — the desktop pair from
	// its main-window singleton, a web client from its tab — so nothing
	// is stored here and there is no registration step to get wrong.
	// Default null: appserver, coderunner, the wes technical row have no UI.
	virtual ibBackendDocFrame* GetFrame() const { return nullptr; }

	// The person's login: let in and brought up by the registry
	// (ibSessionRegistry::Attach), once. Nothing is asked of a person
	// here: a wrong name or password is Failed — the session burnt, and
	// the client's own login window asks again on a new one; a registry
	// that did not answer — a busy server, not the creds — throws
	// (ibBackendSessionException, RegistryRefused). (The thick programs'
	// login dialog, OnShowAuthenticate, went with them; left behind, its
	// "no dialog" answered a wrong password as Cancelled, which the client
	// host read as a refused start - 403 for 401, 2026-11-13.)
	enum class OpenResult {
		Authenticated,   // creds accepted
		Failed,          // creds rejected — the name or the password
		Cancelled,       // not the session's answer: its client's - a failure the frame's error window said (ibClientInstance::Open)
	};
	OpenResult Open(const ibString& user, const ibString& password);

	// Legacy id (string representation of m_guid or external cookie).
	// New code should prefer m_identity.m_guid directly.
	const ibString&    GetId()   const { return m_id; }
	ibSessionKind      GetKind() const { return m_kind; }

	// ⭐⭐ EVALUATE AN EXPRESSION AGAINST THIS SESSION'S ROOT, and answer with the VALUE. The scope is
	// what makes it worth having: `Catalogs`, `Documents`, every shared module and the platform's own
	// functions are names on the root, so this is where a computed composition parameter is worked
	// out — the current moment, a rate, a list a shared module assembles. None of that is expressible
	// in a query, and the parameter is the seam it enters through.
	//
	// 🛑 THE FRAME STAYS INSIDE. What an evaluation needs is the root's own run context, and it needs
	// BOTH halves of it: the module's BYTECODE, which is what the expression's names are compiled
	// against, and the SLOTS they resolve into at depth 1. A caller that built a bare ibRunContext and
	// set the root's ProcUnit on it had neither — every global landed in a frame of no slots — and one
	// that borrowed the lambda runtime's scope had the slots and no bytecode, so nothing compiled at
	// all. Both were tried on this road (composition/composeEvaluate.cpp, 2026-09-07); the frame is
	// not a thing to hand out, so the session performs the evaluation instead.
	//
	// False means it could NOT be evaluated, with the reason in `produced` — a caller must refuse
	// rather than carry on: an expression that failed and one that legitimately came out empty are
	// the same emptiness afterwards.
	bool EvaluateInRoot(const ibString& expression, class ibValue& produced);

	// ⭐⭐ STATE THAT LIVES ONCE PER SESSION — ASKED FOR BY ITS TYPE.
	//
	// A subsystem that needs something per session (the live reference table is the first: one
	// reference object per identity, so a row is read once however many cells name it) asks here for
	// its own type and gets the one belonging to this session, made on first use and destroyed with
	// it. Nothing is declared in advance and nothing is registered by name.
	//
	// ⭐ THE SESSION DOES NOT KNOW WHAT IT IS HOLDING, deliberately. A named member per subsystem
	// would make this header the list of everything that happens to want per-session state — and a
	// list like that is only ever right on the day it is written; the next subsystem adds a second
	// member, then a third, and the session gains a dependency on each of their headers. The type is
	// the key, so a new one costs nothing here and is impossible to collide with.
	//
	// ⚠ NOT LOCKED, and it does not need to be: a session is leased to one worker at a time (see
	// workerPoolHeadless.h), so there is never a second thread inside it.
	template <class T>
	std::shared_ptr<T> Local(bool createIfMissing = true)
	{
		const std::type_index key(typeid(T));
		std::shared_ptr<void> slot = FindLocal(key);
		if (!slot && createIfMissing) {
			slot = std::make_shared<T>();
			SetLocal(key, slot);
		}
		return std::static_pointer_cast<T>(slot);
	}

	// Root runtime of this session. Populated by CreateRoot() driven from
	// the registry's NotifyAuthenticated phase right after Open() succeeds;
	// stays nullptr for sessions that never run scripts (Studio,
	// WebServer technical session, Launcher).
	ibValueModuleManagerRuntimeApplication* GetManagerModule() const;

	// The RLS access policy for this session. The L3 door (ibDataQueryBuilder)
	// pulls it opaquely in its ctor and applies it to every read/write. Null on
	// Studio / technical sessions (no enforcement). Created at authentication
	// (EnsureRoot) for runtime sessions; the concrete impl lives in session.cpp.
	// Returns null inside an ibAccessTrustScope (a role module, a privileged module
	// runs privileged). Await pauses that window, so a task it runs while a question
	// is open does not see the bypass.
	const ibAccessPolicy* GetAccessPolicy() const;

	// The trusted window (no RLS, no rights on objects) and the session-parameter
	// write window. Await clears both for the tasks it runs and puts them back after.
	bool IsAccessTrusted() const { return m_accessTrusted; }
	bool IsSessionParametersOpen() const { return m_sessionParametersOpen; }

	// Who may not ask the user, refused before the frame asks — its two doors call this (ShowModalMessage, Request).
	// A role handler (OnAccessRead / OnAccessWrite); SetSessionParameters is not one and may ask. And a script while
	// the session's transaction is open: the question would hold the transaction until the person answers. The
	// platform's own question inside its transaction — the apply's ledger — is no script's, and is asked.
	void RefuseQuestion();
	// …and the same answer without a throw, for a door that does not ask then and says the failure otherwise — the
	// frame's error window (ibClientFrame::BackendError): true and the reason when nobody may be asked now.
	bool RefuseQuestion(ibString* refusal);

	// The module manager whose context (Manager / Catalogs / Documents / globals)
	// an object/record/module compiled against `metaData` should parent to. One
	// seam, two roads: Studio returns the lightweight studio manager held in
	// `metaData`'s compile cache (no runtime root exists in the Studio); runtime
	// returns this session's root mm. Callers that previously wrote
	// `session->GetManagerModule()` + a StudioMode branch use this instead.
	// Out-of-line (session.cpp) — needs the complete studio type.
	class ibValueModuleManager* GetEditModuleManager(const class ibMetaData* metaData) const;

	// Convenience: resolve against ibSession::Current() (the common call shape at
	// InitializeObject sites). Null-safe when there's no current session.
	static class ibValueModuleManager* EditModuleManagerFor(const class ibMetaData* metaData);

	// Create the session's root module manager. The application's
	// commonMetaObject is taken directly from metaData (typed accessor —
	// no dynamic_cast needed). Returns a pointer for immediate use;
	// nullptr on failure. Calling twice replaces the old root — previous
	// ibValuePtr releases its ref (delete-if-last) after running
	// DestroyMainModule on it. CompileRoot is separate so callers can
	// register shared modules in metadata's storage between the two.
	ibValueModuleManagerRuntimeApplication* CreateRoot(class ibMetaDataApplicationBase* metaData);

	// End this session — by asking whatever holds it to go. Close does
	// NOT dismantle anything itself; it is the backend's equivalent of
	// the user pressing [X].
	//
	//   Close()      — try. The owner runs its own close path and may
	//                  refuse (unsaved document, BeforeExit script);
	//                  then nothing happened and this returns false.
	//   Close(true)  — force. Nobody is asked.
	//
	// The teardown follows on its own: the owner dies, its holder is
	// released, and that release is what ends the session. So closing a
	// window never has to notify the session — the release says it.
	bool Close(bool force = false);

	// Fire-and-forget activity label update — submits SetActivity@Low so
	// it never preempts real Add / Remove work. Registry handler UPDATEs
	// `sys_session.currentActivity`; admin UI sees it on the next snapshot.
	void SetActivity(const ibString& activity);

	// A thin client's resume token, its digest, into `sys_session.tokenHash` — written by the registry, the row's one
	// writer (ProcessSetTokenHash). Waits for its verdict: false — refused, or not answered in time.
	bool SetTokenHash(const ibString& tokenHash);

	// Server session — back-link from a server-spawned client to the
	// session that hosts it. Set by the holder right after the client is
	// registered in the registry (e.g. wes's WebClient session points to
	// wes's WebServer system session). Empty for standalone sessions
	// (desktop main, wes system itself, coderunner) — Server() returns
	// nullptr.
	//
	// Used by:
	//   - shutdown logic: a server checks "do I still have clients?"
	//     before declining process exit (replaces the pre-2026-04-26
	//     Count() > 2 magic number on wes's keep-alive hook);
	//   - cluster topology: walking up the chain identifies which node
	//     of the cluster a session is currently homed on;
	//   - admin UI: discriminates "client of server X" vs "standalone"
	//     in Active Users / sys_session listings.
	//
	// weak_ptr so a server's premature death doesn't dangle clients;
	// children's Server().lock() returns nullptr after the server is gone.
	std::shared_ptr<ibSession> Server() const { return m_server.lock(); }
	void SetServer(ibSession* server) {
		if (server != nullptr) m_server = server->shared_from_this();
		else                   m_server.reset();
	}

	// Single-user (monopoly) mode — at most one session in the registry
	// holds it at a time. While held, every other Connect parks in
	// ibSessionRegistry::m_pendingSingleUser and only resumes when this
	// session releases or closes.
	//
	// SetSingleUser(true)  — submits SetSingleUser@Normal, waits for the
	//                       registry handler. Throws ibBackendRuntimeException
	//                       on rejection: another session already holds
	//                       the mode, or other live sessions are still
	//                       attached to the registry (acquisition needs
	//                       this session to be the sole live one).
	// SetSingleUser(false) — release. No-op when the mode is not held.
	//                       Drains parked Adds.
	bool IsSingleUser() const { return m_singleUser.load(std::memory_order_acquire); }
	void SetSingleUser(bool on);

	// Compile the root mm — runs CreateMainModule on the allocated
	// m_root. Called after metadata->RunDatabase() has populated common-
	// module descriptors in metadata's ibModuleStorage. Returns false
	// if root isn't allocated or compile fails.
	// Runs the application's session module (SetSessionParameters) inside a trusted
	// window, before the access policy is built — the policy filters by what it sets.
	// Every kind of session passes through here, including jobs, which never see
	// beforeStart / onStart.
	void SetSessionParameters();
	bool CompileRoot();

	// Symmetric teardown — DestroyMainModule on the root mm without
	// dropping it. Used by callers that want to tear down compile state
	// before metadata-side close cascade. ClearRoot also runs this
	// internally before resetting m_root.
	bool DestroyRoot();

	// Drop the session's root explicitly. Must be called before the
	// process-level metadata tree is torn down (ibMetaData::CloseDatabase),
	// otherwise the root's refs to metadata descriptors dangle. No-op
	// when the session never had a root.
	void ClearRoot();

	// Idempotent CreateRoot over the application this session acquired.
	// Called by ibSessionRegistry::NotifyAuthenticated right after
	// AcquireMetaData, before the OnAuthenticated phase (whose listeners —
	// CompileRoot — need session->mm to already exist). No-op when m_root
	// already set or the session holds no application.
	void EnsureRoot();

	// Read access — single overload, const only. The non-const reference
	// overload was removed to enforce "userInfo is mutated only via
	// SetUserInfo on the registry thread"; external callers (script-side
	// AppUser readers, GUI title-bar updaters) must not mutate fields
	// directly because that would race with concurrent SetUserInfo calls
	// on registry thread without any synchronization.
	//
	// Thread safety. Written once (SetUserInfo), by ibSessionRegistry::Attach
	// before the Authenticated transition; a session is let in once, and the
	// struct is never written after. Readers from any thread observe
	// Auth() == Authenticated before relying on the contents: pre-Auth the
	// struct is empty by ctor. The
	// gap window during which a script could see a partially-assigned
	// wxString is narrow and bounded by the auth state machine; if a
	// stricter guarantee is needed later, switch m_userInfo to
	// shared_ptr<const ...> with atomic_load/store.
	//
	// A RENTED read has none of its own and answers its host's: it reads for the session that started it,
	// so it reads under that session's rights (session.cpp).
	const ibUserInfo& GetUserInfo() const;

	// ⭐⭐ THE ONE COMMAND TO STOP: "finish your current operation" — from any thread, from anyone (a closed
	// window, Ctrl+Break, an administrator's kick, a debugger's Pause, a cancelled job, shutdown). The session
	// passes it on to everything that is doing its work:
	//   - its connection first — the statement running on it is cancelled (a thread inside the database cannot
	//     see a flag), and it answers with the interruption;
	//   - then its runtime — the run's state in m_procUnitState, heard by the interpreter between opcodes and
	//     by the engine's own long loops between rows (RunState below);
	//   - its tenants — the rented runs reading for it (ibJobTenancy::Tenant) get the same command, and pass
	//     it on in turn.
	// Each unwinds with ibBackendInterruptException, one after another. Nothing else in the engine cancels a
	// session; everything that wants to calls this. A cancel is for what is running: on a job's session (which
	// is its run) it stands, on a host's it is taken back when no script is running there.
	void Cancel();

	// The run's state ITSELF, for work that polls instead of running bytecode — asked with ibRunCancelled.
	// The Firebird Services API is the reason this exists: a sweep or a
	// backup/restore cycle sits in its own poll loop for up to 30 minutes
	// and never reaches an interpreter loop boundary, so the one signal
	// it can watch is this address. It lives in the session's runtime
	// state, which outlives the task running on it — the pool cancels in
	// Stop() before waiting for the workers, and the poll bails within one tick.
	//
	// ⭐ THE ENGINE'S OWN LOOPS HEAR IT THE SAME WAY, and throw what the interpreter throws
	// (ibBackendInterruptException): the rows of every read (ibQueryResult::Next), a report's
	// walk and the lines a sheet is written in. A report is folded and written where no
	// interpreter polls, so before them a window closed on a report composing — and a process
	// exiting under one — waited for the whole of it (2026-09-12).
	const std::atomic<ibRunState>* RunState() const { return &m_procUnitState.m_runState; }

	// Force-exit flag — "voluntary kick" of this session. The interpreter
	// breaks out of its loop at the next iteration and the window is told
	// hears OnClose(true) — no questions asked. Atomic +
	// cooperative (the script thread checks the flag); blocking I/O won't
	// notice. Kept distinct from Cancel because cancel says "interrupt
	// this task" while force-exit says "stop running on this session for
	// the rest of its life". Normally you call Close(true) instead, which
	// does both in the right order.
	void RequestForceExit();
	bool IsForceExit() const { return m_forceExit.load(std::memory_order_acquire); }

	// Eval-mode flag — set during debug-watch / Eval evaluation so
	// side-effecting calls (UpdateForm, dialogs, OLE calls) self-suppress.
	// Per-session because two concurrent web sessions can each be in/out
	// of eval independently — a debug-watch on tab 1 must not silence
	// tab 2's regular OnWrite. Replaces the thread_local gs_evalMode in
	// backend_exception.cpp.
	// ONE VALUE, THE KIND (backend_core.h), and questions read off it: this one - is it an evaluation, and not the work itself.
	ibEvalMode GetEvalMode() const { return m_evalMode.load(std::memory_order_acquire); }
	void SetEvalMode(ibEvalMode m) { m_evalMode.store(m, std::memory_order_release); }
	bool IsEvalMode() const { const ibEvalMode mode = GetEvalMode(); return mode != eval_none && mode != eval_testing; }

	// ⭐⭐ …AND WHETHER THIS EVALUATION MAY CHANGE ANYTHING — the question the WRITE gates ask.
	//
	// 🛑 THEY USED TO ASK IsEvalMode, and that answered for two different things at once: a watch,
	// which must never write or fire a handler, and the sandbox, whose entire purpose is to write
	// and be undone. BeginWriteScope and its record-set twin returned false under eval mode, so a
	// document Write() from the sandbox answered nothing, left the Ref empty, and reported no error
	// at all (measured 2026-09-02, trying to post a receipt).
	//
	// The safety that remains is the real one: a sandbox runs inside a transaction that is always
	// rolled back.
	bool IsEvalSandbox() const { const ibEvalMode mode = GetEvalMode(); return mode == eval_sandbox || mode == eval_testing; }

	// …and the finer degree of the same kind, asked by whoever decides what to ANSWER rather than
	// what to write. See eval_complete (backend_core.h).
	bool IsEvalComplete() const { return GetEvalMode() == eval_complete; }

	// Processing-backend-error flag — re-entrancy guard for
	// ibBackendException::ProcessError so a logging path can't re-throw
	// into itself. Same per-session rationale as eval-mode.
	bool IsProcessingBackendError()       const { return m_processingBackendError.load(std::memory_order_acquire); }
	void SetProcessingBackendError(bool m)      { m_processingBackendError.store(m, std::memory_order_release); }

	// Application-language code for this session — selects which
	// metadata synonym / form-label translation is shown. Distinct from
	// the process's locale (ibSetLocale, process-wide via --locale=).
	// Lives in the session's translate state (GetTranslateState): the
	// script's override (CurrentLanguage), else the user's preferred
	// language, else the application's — each session its own.
	//
	// Hot path: this getter is hit per metadata-synonym lookup, hundreds
	// of times during a single form open. m_resolvedLanguageCode is the
	// pre-computed answer — refreshed only when one of the three changes.
	// Inline + by-const-ref keeps the read at one field load with no logic.
	const ibString& GetLanguageCode() const { return m_translateState.m_resolvedLanguageCode; }
	void            SetLanguageCode(const ibString& code) {
		m_translateState.m_languageCode = code;
		ResolveLanguage();
	}

	// THE LANGUAGE THE ENGINE SPEAKS TO THIS SESSION — its own words (_()) and the calendar's names (Format's MMMM): the
	// Locale of the application's language the session reads its texts in (GetLanguageCode), when it has one; else the
	// base's (its regional setting); null when neither names one, and the thread speaks the process's — the machine's
	// (Max, 2026-12-17: an English user on a Ukrainian machine read «січень» in an English report). Asked on every _()
	// of the session's threads: one pointer read, kept ready as the language is settled (ResolveLanguage).
	const class ibDictionary* GetDictionary() const;

	// …and its name: the dictionary's language, else the base's (ibApplicationInstance::GetLocale — the process's when the
	// base names none). What the client's own words are said in (the login's answer) and what About calls the user's
	// language beside the platform's.
	ibString GetLocale() const;

	// ⭐ THE LANGUAGE THE SESSION'S NUMBERS ARE WRITTEN AND READ IN (ibSetNumberSource) — the base's, one for everybody in it, and
	// neither the person's nor the script's choice: the Locale of its regional setting, else of its application's main
	// language, else the process's. One line of a module gives one answer, whoever runs it (Max, 2027-01-02: `Number("12,5")`
	// was 12.5 for a Ukrainian and 125 for an English user of one base).
	const class ibDictionary* GetNumberDictionary() const { return m_numberDictionary; }

protected:
	// "This session is closing" — the one event, and it is about the
	// SESSION, not about a window. Not every session has a window: a
	// background worker running scheduled jobs is a perfectly good
	// session with no UI at all, and it hears this the same way.
	//
	// Each kind does what closing means for it: the desktop pair closes
	// its main frame, a web client closes its tab, a job runner stops
	// taking work, a plain headless session does nothing and inherits
	// the default. Whatever it does, the holder release that follows is
	// what actually ends the session.
	//
	// Start the close of whatever owns this session. Kinds that HAVE
	// something to close (window, tab) do exactly that and no more —
	// their teardown arrives with the holder release that follows, so the
	// owner is never left holding a session that has already been
	// dismantled.
	//
	// The default is the other case: nothing to close. Then there is no
	// owner whose death would release a holder — the holder sits in plain
	// code (appserver's scope, a job runner, wes's technical global) — so
	// this IS the end and the session ends here.
	//
	// Returning false means "not now": nothing happened and the caller
	// may try again. Under force the answer is not asked for.
	// A FORCED CLOSE PUTS OUT THE WORK FIRST — in Close, before this is called, so every kind gets it,
	// including the ones that close their own way. Whoever has no window to close still has a worker that
	// may be draining a task, and tearing the session down around a running body is how a job's
	// Job.<name> claim ends up held by nobody. Cancelling first means the body unwinds (the
	// interpreter checks between opcodes, a native pass through the session's cancel flag) and the
	// teardown then waits behind an idle queue instead of a live one.
	//
	// This is what makes an admin kick sensible on a session that is not a seat: the kick calls
	// Close(true) on whatever the session is, and each kind answers for itself — a desktop session
	// closes its frame, a web client destroys its tab, and one with neither stops its work and ends.
	// Nothing above has to know which is which.
	virtual bool OnClose(bool force);

public:

	// Which pool runs THIS session's tasks. Virtual because the answer
	// belongs to the session kind, not to the process: one process can
	// hold an interactive session that must stay on the UI thread and
	// background / scheduled sessions that must not. Branching on kind
	// inside Submit would put that knowledge in the wrong place.
	//
	// Base answer is the registry's pool. Returning nullptr is a valid
	// answer and means "run inline on the calling thread" — which is what
	// the desktop GUI session does, keeping script on the wx main thread.
	virtual class ibWorkerPool* GetWorkerPool() const;

	// Submit a task to run on the session's worker. Routed through
	// GetWorkerPool() above, so pool ownership stays on the registry
	// while the CHOICE of pool stays with the session. When that
	// resolves to no pool the task runs inline on the calling thread
	// and the returned future is fulfilled before Submit returns.
	std::future<void> Submit(std::function<void()> task);

	// (A read that must leave this thread does NOT get a door here. It is a RENTED
	//  background run — ibJobManager::StartBackground with ibJobTenancy::Tenant —
	//  which gives a read the one thing it cannot borrow (a connection, since this
	//  session owns exactly one and it is busy) and borrows everything else: no
	//  identity, no runtime, no row, and THIS session's user and access policy, so
	//  it sees exactly what this session sees. Run once, gone.
	//
	//  An earlier attempt kept a per-window reader session alive between portions
	//  to save the start-up cost. It was removed: a session held open is one that
	//  can sit in Active Users holding a connection with nobody able to tell
	//  working from stuck, and a run that ends by construction cannot.)

	// Per-session "working date" — the conceptual business-date used by
	// script's WorkingDate() helper (reports, document registration,
	// etc.). Initialized to the session-creation wall-clock; scripts
	// that want a pinned past/future date call SetWorkDate. Replaces
	// the legacy static ibValueSystemFunction::ms_workDate so two web
	// sessions in the same process don't step on each other's value.
	//
	// Returned by value (not const ref) so a concurrent SetWorkDate can
	// never race with a long-lived caller-side reference. A date is one
	// word (fdatetime.h), copy is cheap. Both Get and Set are
	// expected to be called from the per-session script thread (single
	// in-flight per session), so the copy itself is also race-free in
	// practice — value semantics document the invariant.
	ibDateTime GetWorkDate()         const { return m_workDate; }
	void       SetWorkDate(const ibDateTime& d) { m_workDate = d; }

	// Per-session interpreter state slot — currentRunModule, runContext
	// stack, errorPlace, recCount. Single source of truth for the script
	// interpreter; ibProcUnit forwarders go through this method which
	// resolves to Current()'s session each call. The session-binding
	// primitives (ibSessionScope, BindSessionToThread) update the
	// thread→session map; GetPUState() then sees the new state visible
	// transparently — no separate cache or activation step.
	//
	// On debug-server worker threads Current() redirects to whichever
	// session is parked at a breakpoint (see m_debugQueue on
	// ibSessionRegistry); GetPUState() therefore yields the parked
	// session's stack/locals to debug eval handlers without an explicit
	// sid threaded through.
	//
	// Returns nullptr when no session is bound on this thread.
	static ibProcUnitState* GetPUState() { return PUStateOf(Current()); }

	// THE SAME ANSWER, WHEN THE CALLER ALREADY HOLDS THE SESSION.
	//
	// GetPUState() is Current() plus a member address, and Current() is a
	// shared_lock on a shared_mutex, a thread-id hash into an unordered_map and a
	// weak_ptr::lock — two atomic read-modify-writes at least. A caller that has
	// just called Current() for its own reasons should not pay for it twice.
	//
	// `ibProcUnit::Execute` did exactly that: it resolved Current() for the cancel
	// flag and then GetPUState() for the state, and the ibProcStackGuard built one
	// line earlier resolved it a third time — three lookups per call for one
	// answer that cannot change while the call runs.
	static ibProcUnitState* PUStateOf(ibSession* session);

	// Per-session COMPILER state — the twin of the interpreter's above (ibCompileState): what every compile of
	// this session shares, the code style first. The current session's; a thread without one gets its own, as
	// with GetPUState — coderunner compiles that way.
	static ibCompileState* GetCompileState() { return CompileStateOf(Current()); }

	// The same answer, when the caller already holds the session — as PUStateOf.
	static ibCompileState* CompileStateOf(ibSession* session);

	// Per-session TRANSLATION state (ibTranslateState) — each session speaks its own language: the script's
	// override, else the user's, else its application's. The current session's; a thread without one gets its
	// own, as with GetPUState.
	static ibTranslateState* GetTranslateState() { return TranslateStateOf(Current()); }

	// The same answer, when the caller already holds the session — as PUStateOf.
	static ibTranslateState* TranslateStateOf(ibSession* session);

	// State accessors — lock-free reads.
	ibSessionState State() const { return m_state.load(std::memory_order_acquire); }
	ibAuthState    Auth()  const { return m_auth.load(std::memory_order_acquire); }

	const ibSessionIdentity& Identity() const { return m_identity; }

	// Diagnostic string set by the registry thread on Rejected / AuthFailed
	// transitions. Read after State() / Auth() changes to report the
	// reason to producers. Returned by value to avoid exposing the mutex.
	ibString Reason() const;

	// Same string, set WITHOUT a state change — for a close that owes the
	// user an explanation. An admin kick writes it here before Close(true);
	// the frontend's force-exit listener shows it and stays silent when it
	// is empty (an ordinary process shutdown force-closes too, and that one
	// explains itself by the user having asked for it).
	void SetReason(const ibString& reason);

	// Canonical "session this code is currently working on": the calling
	// thread's own binding, else its base's fallback — the process's own
	// session there (set by the base when that session is let in).
	static ibSession* Current();

	// Current() as far as the thread ALREADY KNOWS it — its own copy of its binding while no binding has
	// changed since it was read; null otherwise. No lock and no registry, so it never waits: for callers that
	// run under anybody's locks, the journal above all. Everything else asks Current().
	static ibSession* CurrentCached() noexcept;

	// Diagnostic — given a thread id, what session is currently scoped on
	// that thread? The same rule as Current(): its binding, else the fallback.
	static ibSession* GetByThread(std::thread::id tid);

	// Explicit bind — pin a session under an arbitrary thread id without
	// going through ibSessionScope. Use cases: eval / parallel-execute
	// scenarios where one session is shared across worker threads, or
	// pre-binding a session for a thread that hasn't started yet.
	// Pairs with UnbindThread; not RAII — caller owns lifetime.
	static void BindSessionToThread(ibSession* s, std::thread::id tid);
	static void UnbindThread(std::thread::id tid);

	// Erase every thread-binding pointing to this session, regardless of
	// which thread put it there. Used by registry-thread teardown
	// (OnDisconnect listener) where the original binding-thread isn't
	// available — find by session pointer instead.
	static void UnbindSession(ibSession* s);

	// Diagnostic — atomic snapshot of the full thread→session map. The
	// k_singletonKey entry (default-constructed thread::id) appears in
	// the snapshot when singleton mode is active. Snapshot is by-value;
	// safe to iterate after returning.
	static std::vector<std::pair<std::thread::id, ibSession*>> SnapshotByThread();

	// Convenience: frame of the currently-scoped session. Single
	// canonical entry point for backend code reaching the process's
	// main UI window. Equivalent to:
	//   ibSession* s = Current(); return s ? s->GetFrame() : nullptr;
	// Null when no scope is active or when the scoped session is
	// frameless (web-server, headless, coderunner).
	static ibBackendDocFrame* CurrentFrame();

	// Convenience: whether the currently-scoped session has been
	// force-exited. Returns false when no session is bound. Drop-in
	// replacement for the legacy process-level ibApplicationInstance::
	// IsForceExit() at frontend / GUI startup checks.
	static bool IsCurrentForceExit() {
		auto* s = Current();
		return s != nullptr && s->IsForceExit();
	}

	// …and whether the code that runs now is inside a trusted window, where nobody's rights are asked (ibAccessTrustScope).
	static bool IsCurrentAccessTrusted() {
		auto* s = Current();
		return s != nullptr && s->IsAccessTrusted();
	}

private:
	friend class ibSessionScope;
	friend class ibSessionRegistry;
	friend class ibSessionHolder;   // releasing the holder tears us down
	friend class ibJobManager;      // mints an unlisted session for a rented read
#ifdef OES_TESTING
	friend struct FileSchemaAccess;  // the file request test gives its unlisted session the guid its files are kept under
#endif

	// WAS THIS SESSION EVER TAKEN IN BY THE REGISTRY?
	//
	// A rented read is minted straight (ibJobManager::StartBackground with
	// ibJobTenancy::Tenant): it takes no row, passes no policy and answers no
	// lookup, so Add has nothing to do for it — and Add is not free. It is a
	// handshake with the consumer thread plus, inside ProcessAdd, a cluster-snapshot
	// refresh (a SELECT over sys_session), paid on the thread that asked, per
	// scrolled page.
	//
	// Nothing taken in means nothing to give back: Teardown skips the Remove, which
	// would otherwise fire the disconnect listeners — an audit row per page for a
	// session nobody was ever told about.
	bool m_listed = true;
	void SetUnlisted() { m_listed = false; }

	// ⭐ ITS OWNER — the registry that made it. A process may hold several bases
	// (docs/private/multi-base-process.md), and a session answers "which one" by itself, down the chain:
	// session → its registry → the registry's base → that base's pool. The registry stamps every session
	// it creates; a rented read takes the registry of the session it rents. Stamped once, never moved.
	// Null for a session made outside any registry (tests, benchmarks) — it belongs to no base.
	class ibSessionRegistry* m_registry = nullptr;

	// THE APPLICATION IT WORKS IN — its own reference (GetMetaData), let go when it leaves (ReleaseMetaData).
	// Declared before everything the session builds over it — the root, the access policy, its locals: members die
	// in reverse, so a session that never left lets the application go last of all.
	std::shared_ptr<class ibMetaDataApplicationBase> m_metaData;

public:
	// …WHILE IT IS IN IT. A session its registry has let go (Gone — ProcessRemove's last word) answers none:
	// that registry may be gone with its base by now — a window outlives its base on the way out — and the
	// stamp kept past it led every `appData` and every journal line into freed memory.
	class ibSessionRegistry* GetRegistry() const {
		return State() == ibSessionState::Gone ? nullptr : m_registry;
	}
	ibApplicationInstance* GetApplicationInstance() const;   // through the registry

	// ⭐ THE APPLICATION THIS SESSION WORKS IN — its own reference to its base's active one, taken when it is let
	// in and kept for its whole life (Max, 2026-10-06: *"the session adds one to the count; if the active one
	// changes, the session uses the old one"*). An update that replaces the base's active application does it for
	// the sessions to come. What `activeMetaData` answers on a thread this session works on. Null before it is let
	// in, after it has left, and in a base that holds none (the launcher).
	ibMetaDataApplicationBase* GetMetaData() const { return m_metaData.get(); }

	// ⭐ IS THIS A RENTED READ? The registry row is the honest signature — a session minted to fetch
	// one page on somebody's behalf takes none, and nothing else in the tree is unlisted. Asked by
	// callers that must treat "reading FOR a session" differently from "being a session": the
	// reference register keeps such a read's objects in the HOST's table rather than in a table that
	// dies with the page (reference.cpp, TableOfCurrentSession).
	bool IsUnlisted() const { return !m_listed; }

private:

	// The teardown: quiesce the worker, then Remove@Urgent so the
	// registry drops us, DELETEs the sys_session row and fires
	// OnDisconnect (where DetachRuntime + DestroyRoot live). Reached ONLY
	// by releasing the owning holder — that is what makes "the owner
	// died, so the session died" true by construction rather than by
	// convention, and why nothing else needs to report a close.
	void Teardown();
	friend class ibAccessTrustScope;   // toggles m_accessTrusted (RLS privileged window)
	friend class ibRoleHandlerScope;   // names the OnAccess* handler that is on the stack
	friend class ibSessionParameterWriteWindow; // toggles m_sessionParametersOpen
	friend class ibSessionTrustPause;  // Await clears both for the tasks it runs

	ibString       m_id;
	ibSessionKind  m_kind;

	// Registry-only API. Takes m_mtx, mutates the state machine, and
	// cv.notify_all so producers waiting on WaitForState* wake up.
	// Call sites outside ibSessionRegistry's single-consumer thread are
	// bugs by construction — that's why the friend declaration above is
	// the only access path.
	void Transition(ibSessionState next, const ibString& reason = ibEmptyString);
	void TransitionAuth(ibAuthState   next, const ibString& reason = ibEmptyString);

	// Block the calling thread until the lifecycle state changes away
	// from `from` (or timeout). Returns the new state on success, `from`
	// on timeout. Producers (registry-internal only) use this to wait for
	// Add/Attach to settle.
	ibSessionState WaitForState(ibSessionState from, std::chrono::milliseconds timeout);
	ibAuthState    WaitForAuth (ibAuthState    from, std::chrono::milliseconds timeout);

	// Its +1 — the base's active application as it stands when the session is let in (GetMetaData); a studio's
	// session makes one of its own instead, the application it edits (ibMetaDataApplicationStorage), held by it
	// alone.
	// Acquired once, by the registry (NotifyAuthenticated), before the root is built over it; a rented read takes
	// its parent's instead (ibJobManager).
	void AcquireMetaData();
	// …and its −1, when it leaves (NotifyDisconnect): the root built over it first, then the reference. The last
	// session working in an application the base has replaced closes it here, on the thread that takes it down.
	void ReleaseMetaData();

	// The language it speaks, settled anew: the code of its texts (ibTranslateState::Resolve), the dictionary of the Locale
	// its application gives that language, and the one its numbers take.
	void ResolveLanguage();

	// Identity / sys_session-row tracking. Identity is filled in by the
	// registry as the session moves through Add → Attach; the inserted
	// flag tracks whether a sys_session row has actually been INSERTed
	// (relevant when creds-at-Connect defers INSERT to Attach success).
	void SetIdentity(const ibSessionIdentity& id) { m_identity = id; }
	bool Inserted()      const { return m_inserted; }
	void SetInserted(bool v)   { m_inserted = v; }

	// Auth-flow mutators. Driven only through ibSessionRegistry façades
	// (InstallUser) — registry is the single
	// mutator of session state, callers from appData / login dialogs
	// route through it.
	void SetUserInfo(const ibUserInfo& info) {
		m_userInfo = info;
		// The new user's preferred language — under an explicit
		// SetLanguageCode override, over the application's.
		m_translateState.m_userLanguageCode = info.m_strLanguageCode;
		ResolveLanguage();
	}

public:
	// Per-session debug state — where a stop of this session parks. MADE WITH THE SESSION: a studio
	// attaches at any moment, and a stop must find it then. It was made only for a session that logged in
	// under --debug, so attaching to a running application took the breakpoints and the Pause and every
	// stop was dropped in DoDebugLoop without a word (Max, 2026-10-21, desktop and thin alike). Whether
	// anything stops is the debug server's (m_bUseDebug, the breakpoints). Here and not on ibDebuggerServer
	// so concurrent sessions of one server each enter their own debug loop without blocking
	// the others.
	struct ibDebugSession {
		// True while ibProcUnit::Execute is parked in DoDebugLoop's CV
		// wait. Studio's Continue/Step/Detach commands clear this and
		// notify the CV for the matching session.
		std::atomic<bool>       m_debugLoop{false};

		// Run context of the script frame currently stopped at the
		// breakpoint. Eval / locals / stack on the debugger side resolve
		// through this.
		ibRunContext*           m_runContext{nullptr};

		// CV + mutex pair: producer (script thread inside DoDebugLoop)
		// waits on m_cv; consumer (studio command handler in the
		// debug-server worker) flips m_debugLoop and notifies.
		std::condition_variable m_cv;
		std::mutex              m_mutex;

		// The debugger's work for this stop — an evaluation and the reading of its answer — handed over
		// by the debug thread and run by the stopped thread itself between two waits (DoDebugLoop): the
		// frame, the session and the objects the work touches are that thread's. Valid while waiting to
		// be taken; guarded by m_mutex.
		std::packaged_task<void()> m_work;

		// The step this session was told to make: into the next line, or on until its frame is no deeper than so many - 0, none. Kept for the
		// whole server, a step in one session stopped whichever came to a line first.
		std::atomic<bool>         m_stepInto{false};
		std::atomic<unsigned int> m_stepContext{0};
		bool IsStepping() const { return m_stepInto || m_stepContext != 0; }
		// …and it ends on a line `depth` frames deep.
		bool IsStepEnd(unsigned int depth) const { return m_stepInto || m_stepContext >= depth; }

		// Per-session watch expressions (id -> source). Breakpoints
		// stay process-level on ibDebuggerServer because module bytecode
		// is shared across sessions.
		std::map<unsigned long long, ibString> m_expressions;
	};

	// Read by debug-server connection threads, web HTTP handlers and ibProcUnit on script threads: it is
	// made with the session and never replaced, so there is no write to race; what changes inside it is
	// guarded by its own mutex and flag.
	ibDebugSession& Debug() { return m_debug; }

	// Drop the debug-park flag and notify the per-session CV so any
	// script worker stopped at a breakpoint inside DoDebugLoop wakes
	// up immediately and unwinds. Used by session-destroy paths (web
	// F5 → ibWebSession::OnExit → worker join) so the parked thread
	// doesn't hold the worker indefinitely while the destroy waits to
	// release the registry slot.
	void WakeDebugLoop();

	// --- Database connection façade ----------------------------------
	// Composition over inheritance: session OWNS a connection holder
	// rather than BEING one. Each session has ONE connection; runtime
	// descriptor work all funnels through EnsureConnection. The raw
	// holder pointer is exposed for pool's CurrentHolder cast and for
	// scope-binding from ibConnectionScope.
	//
	// AcquireFreeConnection is intentionally NOT mirrored on session —
	// "session has one conn" invariant. Background subsystems that
	// genuinely need a side-channel conn (meta-watcher polling,
	// registry's separate write/probe holders) declare their own
	// holders and call AcquireFreeConnection on those directly.
	std::shared_ptr<class ibDatabaseLayer> EnsureConnection() {
		return m_dbHolder.EnsureConnection();
	}
	ibConnectionScope OpenConnectionScope() {
		return m_dbHolder.OpenConnectionScope();
	}
	ibDatabaseConnectionHolder*       Holder()       { return &m_dbHolder; }
	const ibDatabaseConnectionHolder* Holder() const { return &m_dbHolder; }

	// Static — backs the ses_query macro. Resolves to
	// Current()->EnsureConnection() with explicit-failure throws if
	// no session is bound or the conn isn't open.
	static std::shared_ptr<class ibDatabaseLayer> DatabaseLayer();

private:
	// Owned holder identity — session uses its own holder for pool
	// reservations (TX pin / scope binding). Const-mutable not needed:
	// every method that touches m_dbHolder is non-const.
	//
	// SELF-CLEANING ON PURPOSE. ibSingleConnectionHolder's dtor releases every
	// reservation this holder took out of the pool; the plain base's dtor is
	// trivial and releases nothing. EnsureConnection BINDS the checked-out entry to
	// this holder and nothing else ever unbinds it — no scope object is involved —
	// so with the base type a session that had ever touched the database left its
	// entry marked "bound", pointing at a holder that no longer exists. Checkout
	// skips a bound entry and the idle reaper never reclaims one, so the connection
	// was lost to the pool for the life of the process.
	//
	// Invisible while a session was one-per-window. Fatal the moment a session is
	// created per scrolled page (a rented read): thirty-odd portions drain a
	// 32-connection pool, and everything after that waits out its checkout timeout
	// before failing. The registry's own write holder is an ibSingleConnectionHolder
	// for exactly this reason.
	ibSingleConnectionHolder m_dbHolder;
	// Root runtime — intrusive-refcounted owner (ibValuePtr is the
	// project convention for ibValue-derived types). Nested descriptors
	// (shared modules, object instances, forms) parent up through
	// m_parent chain. See project_runtime_facade_plan.md.
	ibValuePtr<ibValueModuleManagerRuntimeApplication> m_root;

	ibDebugSession m_debug;   // made with the session — see Debug()

	// RLS — the concrete session-side policy (created at auth)
	std::unique_ptr<ibAccessPolicy> m_accessPolicy;

	// RLS trusted window. While set, GetAccessPolicy() returns null (bypass)
	// EVEN THOUGH m_accessPolicy is real: a role module runs privileged, so any
	// query its body spins up (reading the very source it restricts) does not
	// re-enter RLS. Toggled ONLY through ibAccessTrustScope (RAII save/restore —
	// survives a handler throw). Per-session, never process-global: a trusted
	// window on one web session must not lift enforcement on another.
	bool m_accessTrusted = false;

	// Set only by ibRoleHandlerScope, and only around OnAccessRead / OnAccessWrite.
	// Null the rest of the time, including inside SetSessionParameters, which may ask.
	const ibString* m_roleHandler = nullptr;

	// SESSION PARAMETERS — declared in metadata, filled once by the session module,
	// read everywhere. Keyed by the parameter's NAME, which is what a script writes.
	//
	// They live on the SESSION and nowhere else: two users signed in at the same
	// moment work under different organisations, and a process-wide store would let
	// one of them answer for the other. Isolation here is structural, not a rule
	// anybody has to keep.
	std::map<ibString, ibValue> m_sessionParameters;

	// WRITABLE ONLY WHILE THE SESSION MODULE RUNS. Not "frozen afterwards" — closed
	// by default, opened for the length of that one call and closed again:
	//
	//     read       — always, from anywhere
	//     write      — only inside SetSessionParameters
	//     write else — raises, before and after alike
	//
	// This is the whole protection, and it needs no rights to enforce. Row access is
	// filtered by these values, so a later assignment — from a report a user wrote
	// themselves, say — would be a way around the policy. "Nobody may write them"
	// cannot be got around by running under a different role, while "only the right
	// code may" would have to be checked, and every check has a way past it.
	//
	// It RAISES rather than ignoring the write: a silently dropped assignment leaves
	// an application author certain the value was set, and the row filter says
	// otherwise somewhere far away.
	bool m_sessionParametersOpen = false;

public:

	// Read one, by the name a script used. Answers an empty value for a name that
	// was never declared — the caller sees Undefined, which is what an unset
	// parameter is.
	ibValue GetSessionParameter(const ibString& name) const;
	// Write one. Refused (raises) once the session module has returned — see the
	// freeze note above.
	void SetSessionParameter(const ibString& name, const ibValue& value);

private:

	// Per-session state, keyed by the asking type — see Local() above. The list holds the only owning
	// pointer, so everything parked here is released when the session goes.
	std::shared_ptr<void> FindLocal(const std::type_index& key) const;
	void SetLocal(const std::type_index& key, const std::shared_ptr<void>& value);

	// ⚠ A LIST, NOT A HASH MAP — it holds a handful of types, and it is asked on the hottest path there
	// is: the reference register looks its table up here once per reference per cell. A hash map's
	// lookup made two iterators under a checked build's global lock each time, which on 200 thousand
	// cells of a report stood in the stack samples beside the register itself (2026-09-12, Debug).
	std::vector<std::pair<std::type_index, std::shared_ptr<void>>> m_locals;

	// Identity fields — populated progressively as the session moves
	// through Add → Attach. Registry thread is the sole writer.
	ibSessionIdentity m_identity;
	bool              m_inserted = false;  // sys_session row present

	// State machine. atomic for lock-free reads by observers
	// (IsActive / Auth checks from snapshot readers, admin UI).
	std::atomic<ibSessionState> m_state { ibSessionState::Created };
	std::atomic<ibAuthState>    m_auth  { ibAuthState::Anonymous };

	// cv + mutex — producer waits for state transitions here. Registry
	// thread notifies after each Transition(). NotifyAll because
	// multiple producers may be waiting on different predicates
	// (e.g. WaitAdded, WaitAttachSettled).
	mutable std::mutex              m_mtx;
	mutable std::condition_variable m_cv;

	ibString m_reason;     // guarded by m_mtx; reject / auth-fail diagnostic

	// Authoritative user identity for this session. Populated by InstallUser
	// (registry's ProcessAttach for headless paths, the GUI login dialog
	// under a ibSessionScope on the main thread). m_identity holds the row
	// fields written to sys_session; m_userInfo carries the full user record
	// (roles, language) used by script-side AppUser() readers and access
	// checks. ⚠ NO PASSWORD IS KEPT: a program started beside a client is
	// given its password by the client (frmclient's RunApplication).
	ibUserInfo 				  m_userInfo;

	// Script-visible "working date" — see GetWorkDate/SetWorkDate.
	// Initialized to the session-creation wall-clock in the ctor.
	ibDateTime                m_workDate;

	// Force-exit request flag — see RequestForceExit / IsForceExit.
	// One-shot: set once, never cleared. The script thread observes it
	// and exits its loop; OnForceExit dispatches the per-kind action.
	std::atomic<bool>         m_forceExit       { false };

	// Eval / processing-backend-error flags — see Get/Set above.
	std::atomic<ibEvalMode>   m_evalMode                { eval_none };
	std::atomic<bool>         m_processingBackendError  { false };

	// Per-session interpreter state (currentRunModule, runContext stack,
	// errorPlace, recCount). Today the interpreter still reads/writes its
	// thread_local mirrors in procUnit.cpp; this slot is the staging
	// ground for the worker pool refactor (docs/private/worker-pool-tls-audit.md).
	// Step 1 of that refactor only allocates the slot — the swap helpers
	// at the worker boundary land in step 2. Default-constructed empty;
	// no reads from here yet.
	ibProcUnitState           m_procUnitState;

	// The compiler's — see GetCompileState().
	ibCompileState            m_compileState;

	// Translation's — see GetTranslateState() — and the set the engine speaks it in, see GetDictionary(), with the one its
	// numbers take, see GetNumberDictionary().
	ibTranslateState          m_translateState;
	const class ibDictionary* m_dictionary = nullptr;
	const class ibDictionary* m_numberDictionary = nullptr;

	// Single-user mode — see SetSingleUser(). True only on the session that
	// currently holds monopoly. Atomic for lock-free IsSingleUser() reads
	// from any thread (script-side, listeners). Mutated by the registry
	// thread inside ProcessSetSingleUser, with a notify_all on m_cv after
	// the result lands so SetSingleUser() callers can resume.
	std::atomic<bool>          m_singleUser { false };

	// SetSingleUser() handshake — Pending while a SetSingleUser request is
	// in the queue, set by ProcessSetSingleUser to the final outcome.
	// SetSingleUser() reads it under m_mtx after WaitForState wakes up.
public:
	enum class ibSingleUserResult : int {
		Pending     = 0,
		Granted     = 1,   // either acquire ok or release ok
		HeldByOther = 2,   // another session holds the mode
		NotSole     = 3,   // other live sessions present — can't acquire
		JobRunning  = 4,   // only jobs present — each ends by itself, the request can be made again
	};
private:
	ibSingleUserResult         m_singleUserResult { ibSingleUserResult::Pending };

	// Server (parent) session — non-owning back-link populated by the
	// holder of the client after the server spawns it. See Server() /
	// SetServer above.
	std::weak_ptr<ibSession>   m_server;
};

// RAII binding for the calling thread — calls
// ibSession::BindSessionToThread on construction and ibSession::UnbindThread
// on destruction. Use in app entry points (OnRun) where the binding
// should live for the entire app lifetime: declare on the stack
// alongside the session pointer and let it cover every error-return
// path automatically. Differs from ibSessionScope in that it doesn't
// nest / restore prior values — the calling thread is expected to be
// unbound before construction and after destruction.
class BACKEND_API ibSessionThreadBinding {
public:
	explicit ibSessionThreadBinding(ibSession* s) noexcept;
	~ibSessionThreadBinding();

	ibSessionThreadBinding(const ibSessionThreadBinding&)            = delete;
	ibSessionThreadBinding& operator=(const ibSessionThreadBinding&) = delete;

private:
	std::thread::id m_tid;
};

// RAII guard that makes a session the Current() on the calling
// thread for the duration of the scope. Nested scopes restore the
// prior value on exit. Legacy — will be removed once direct ibSession
// pointer passing reaches all script call sites.
//
// m_prev is a weak_ptr (not raw): if the previously-bound session is
// destroyed while this scope is active, the dtor's restore step
// lock()s and either falls back to "no binding" or re-binds a still-
// live session — never restores a dangling pointer. Critical for
// rapid-F5 / refresh-cycle paths where nested scopes' inner dtor
// could resurrect a freed binding into s_currentByThread.
class BACKEND_API ibSessionScope {
public:
	explicit ibSessionScope(ibSession* s);
	~ibSessionScope();

	ibSessionScope(const ibSessionScope&)            = delete;
	ibSessionScope& operator=(const ibSessionScope&) = delete;

private:
	std::weak_ptr<ibSession> m_prev;
};

// RAII: the session ALONE in its base for the scope's lifetime — single-user (monopoly) mode taken for it
// (SetSingleUser(true), refused in the session's words while others are in the base) and let go on every exit, a
// throw included. A whole-base operation stands in one: the base's unload, its load, its clear, an apply that moves
// the structure (Max, 2026-12-17: "all these unloads and loads are monopoly operations"). A mode already held — by
// the caller, by an outer scope — is left as it is; a null session, or one with no registry (a base being opened,
// nobody else can be in it), takes nothing.
class BACKEND_API ibSingleUserScope {
public:
	explicit ibSingleUserScope(ibSession* s);
	~ibSingleUserScope();

	ibSingleUserScope(const ibSingleUserScope&)            = delete;
	ibSingleUserScope& operator=(const ibSingleUserScope&) = delete;

private:
	ibSession* m_session = nullptr;   // the session the mode was taken for; null - nothing was taken
};

// RAII: mark the session's access context TRUSTED for the scope's lifetime, so
// the code it runs is PRIVILEGED — every query its body builds sees GetAccessPolicy()
// return null and therefore bypasses RLS, and every right on an object is granted
// (ibValueMetaObject::IsFullAccess). Opened by a role module — which dissolves
// re-entrancy, the module may read the very source it restricts — by the session
// parameters' handler, and by every call into a privileged shared module
// (ibValueModuleDataObject::ExecAsProc). Saves and restores the PRIOR value, so nested
// trusted scopes compose; the dtor runs on every exit INCLUDING a handler throw, so
// enforcement is always restored. The bypass is CONSTRUCTIVE (only this scope sets
// the flag) — never a failure default, so a genuinely absent policy stays fail-closed.
class BACKEND_API ibAccessTrustScope {
public:
	explicit ibAccessTrustScope(ibSession* s)
		: m_session(s), m_prev(s != nullptr && s->m_accessTrusted)
	{
		if (m_session != nullptr) m_session->m_accessTrusted = true;
	}
	~ibAccessTrustScope() { if (m_session != nullptr) m_session->m_accessTrusted = m_prev; }

	ibAccessTrustScope(const ibAccessTrustScope&)            = delete;
	ibAccessTrustScope& operator=(const ibAccessTrustScope&) = delete;

private:
	ibSession* m_session;
	bool       m_prev;
};

// Names the role handler on the stack. Question and every modal refuse while it is open.
// Not every trusted window is a role handler: SetSessionParameters uses the trust scope
// and may still ask. The name is copied so a temporary at the call survives the scope.
class BACKEND_API ibRoleHandlerScope {
public:
	ibRoleHandlerScope(ibSession* session, const ibString& handler)
		: m_session(session)
		, m_name(handler)
		, m_prev(session != nullptr ? session->m_roleHandler : nullptr)
	{
		if (m_session != nullptr)
			m_session->m_roleHandler = &m_name;
	}
	~ibRoleHandlerScope()
	{
		if (m_session != nullptr)
			m_session->m_roleHandler = m_prev;
	}

	ibRoleHandlerScope(const ibRoleHandlerScope&)            = delete;
	ibRoleHandlerScope& operator=(const ibRoleHandlerScope&) = delete;

private:
	ibSession*       m_session;
	ibString         m_name;
	const ibString*  m_prev;
};

// A SANDBOX: the work under it is done over the base as any work is (eval_testing) and reads what it wrote, and everything it wrote is
// taken back when the window closes, however it is left. The debugger's (CommandId_RunSandbox), a trial's (jobRunByteCode.cpp), a
// scenario's test, the start of a testing session. Opened inside a transaction already begun it takes back its own level, and that
// transaction can no longer be kept. Throws where there is no connection: nothing would be taken back.
class BACKEND_API ibSandboxScope {
public:
	explicit ibSandboxScope(ibSession* session);
	~ibSandboxScope();

	ibSandboxScope(const ibSandboxScope&)            = delete;
	ibSandboxScope& operator=(const ibSandboxScope&) = delete;

private:
	const std::shared_ptr<ibDatabaseLayer>      m_layer;
	bool                                        m_within = false;   // opened inside a transaction already begun
	const ibBackendException::ibEvalModeScope   m_tried;
};

// The write window SetSessionParameters opens around the one call that may
// write. Saves the prior flag, so a nested window composes, and closes on
// every exit including a throw.
class BACKEND_API ibSessionParameterWriteWindow {
public:
	explicit ibSessionParameterWriteWindow(ibSession* s)
		: m_session(s), m_prev(s != nullptr && s->m_sessionParametersOpen)
	{
		if (m_session != nullptr) m_session->m_sessionParametersOpen = true;
	}
	~ibSessionParameterWriteWindow()
	{
		if (m_session != nullptr) m_session->m_sessionParametersOpen = m_prev;
	}

	ibSessionParameterWriteWindow(const ibSessionParameterWriteWindow&)            = delete;
	ibSessionParameterWriteWindow& operator=(const ibSessionParameterWriteWindow&) = delete;

private:
	ibSession* m_session;
	bool       m_prev;
};

// Await holds this for the whole wait. SetSessionParameters may ask, and its
// trust and write window live on the session. The tasks Await runs are that
// session's, so they would run privileged — RLS off, parameters writable —
// for as long as the question is open. Clearing the flags here is what keeps
// that work from inheriting the bypass; the destructor puts them back,
// including when the wait is cancelled. A role handler never reaches this:
// it is refused at the question, before it can park.
class BACKEND_API ibSessionTrustPause {
public:
	explicit ibSessionTrustPause(ibSession* s)
		: m_session(s)
		, m_trusted(s != nullptr && s->m_accessTrusted)
		, m_parametersOpen(s != nullptr && s->m_sessionParametersOpen)
	{
		if (m_session == nullptr)
			return;
		m_session->m_accessTrusted = false;
		m_session->m_sessionParametersOpen = false;
	}
	~ibSessionTrustPause()
	{
		if (m_session == nullptr)
			return;
		m_session->m_accessTrusted = m_trusted;
		m_session->m_sessionParametersOpen = m_parametersOpen;
	}

	ibSessionTrustPause(const ibSessionTrustPause&)            = delete;
	ibSessionTrustPause& operator=(const ibSessionTrustPause&) = delete;

private:
	ibSession* m_session;
	bool       m_trusted;
	bool       m_parametersOpen;
};

// ibApplicationInstance::CreateSession<SessionT> template bodies live in
// sessionRegistry.h — they delegate through ibSessionRegistry's factory
// methods, which require the registry's full type at instantiation.
// Callers that use the typed overload include sessionRegistry.h.

// ses_query — symmetric to db_query but routes through the active
// session's holder so the work joins the session's TX/scope-bound
// connection. Throws ibBackendRuntimeException if no session is
// current or the session has no bound connection — explicit failure
// instead of silent fall-through. Use in descriptor / runtime code
// that must be transactionally cohesive with the outer document
// save; keep db_query for DDL / service / bootstrap paths.
//
// Returns shared_ptr (same as db_query) so callsites can use
// operator-> directly: ses_query->RunQuery(...).
#define ses_query (ibSession::DatabaseLayer())

#endif