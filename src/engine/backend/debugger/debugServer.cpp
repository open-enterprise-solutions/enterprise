////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : debugger - server part
////////////////////////////////////////////////////////////////////////////

#include "debugServer.h"

#include <chrono>                             // steady_clock — how long a sandbox run actually took
#include <future>                             // packaged_task — the debugger's work, run by the stopped thread
#include <system_error>                       // std::system_error — a thread the system would not start

#include "core/net/httpServer.h"              // the port the studio reaches this process by
#include "core/net/webSocketFrame.h"          // ibWebSocketClose — what a socket is told as it is let go

#include "backend/logger/logger.h"            // the screenshot is written down before it is handed over

#include "backend/compiler/procUnit.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/session/sessionSnapshot.h"   // the base's sessions, of which a command acts for the one person
#include "backend/session/workerPool.h"

#include "core/memory/memoryStream.h"
#include "backend/system/systemManager.h"     // Message — the person is told before code runs
#include "backend/databaseLayer/databaseLayer.h"   // …and the transaction that undoes it
#include "backend/job/jobRunByteCode.h"       // sent code is a background job, and it lives with them
#include "backend/compiler/byteCode.h"        // ...and what arrives for it to run is compiled code
#include "backend/composition/composeRunSchema.h"  // …and a report is run here, where the data is
#include "runtimeProfiler.h"                  // …and the person's measurement is held here
#if _USE_NET_COMPRESSOR == 1
#include "utils/fs/lz/lzhuf.h"
#endif

#include "backend/appData.h"
#include "backend/appHost.h"
#include "core/startProcess.h"   // ibStopProcess — the debugger's "end the program"

///////////////////////////////////////////////////////////////////////
ibDebuggerServer* ibDebuggerServer::ms_debugServer = nullptr;
ibDebuggerServer::ibProfileMaker ibDebuggerServer::ms_profileMaker = nullptr;
///////////////////////////////////////////////////////////////////////

namespace {
// ⭐⭐ THE SESSION AN EVALUATION IS ABOUT — NAMED, not guessed. The studio knows which stop it is
// showing (every loop-entry packet carries the session's id, and the studio keeps it), and it says the
// name back on every step. An evaluation is a question about THE SAME stop, so it says it too.
//
// 🛑 IT USED TO ASK `ibSession::Current()`, which on the debug thread answers with the FRONT OF THE DEBUG
// QUEUE — the session that parked FIRST. With one runtime stopped nobody could tell; with two it answered
// about the wrong one, silently. Measured 2026-09-25: an application stopped at its own startup
// breakpoint, a background run then stopped inside a print, and every evaluation about the print was
// worked out in the startup frame — `1 + 1` and `CurrentDate()` answered, while `line`, `Ref` and the
// module's own `Money(1)` came back "Var is not found". The stack and the locals were the print's: the
// two halves of one window disagreed about what they were looking at.
//
// An empty name still means "whoever is at the front" — the fallback WakeDebugSession has always had, for
// a command from a studio that has not learnt to say which.
std::shared_ptr<ibSession> ParkedSession(const ibString& sessionGuid)
{
	// The registry of the base whose application owns this debugger — asked down the chain, because this
	// runs on the debug thread, which has no session of its own.
	auto* reg = debugServer != nullptr ? ibApplicationInstance::GetSessionRegistry(debugServer->GetApplicationInstance()) : nullptr;
	if (reg == nullptr)
		return nullptr;

	ibSessionWatch target = sessionGuid.IsEmpty() ? ibSessionWatch() : reg->Find(sessionGuid);
	if (!target) target = reg->GetActiveDebugTarget();

	return target.Share();
}

// Is THAT session parked — the same question the answer below is about, asked about the same session.
bool IsSessionParked(const ibString& sessionGuid)
{
	auto sess = ParkedSession(sessionGuid);
	return sess && sess->Debug().m_debugLoop.load(std::memory_order_acquire);
}

// ⭐⭐ THE SESSION A COMMAND THAT NEEDS NO STOP ACTS FOR — a report read, sent code, a picture of the window: the
// stopped one while there is a stop, else the process's own (what this thread's Current() answers — a server's
// login), else THE ONE PERSON working in this base.
//
// 🛑 NOBODY'S, SINCE A WORKSPACE STOPPED BEING THE PROCESS'S OWN (2026-10-31, appData.cpp — a web server's visitors
// each took it). In a workspace nothing answered on this thread: a report's computed parameter had no root to be
// worked out against ("there is no runtime in this process to evaluate against"), its read rented nobody's policy,
// sent code ran as no user, and a picture found no window and was written down as refused (2026-12-04).
//
// ⚠ SEVERAL PEOPLE ARE NOT GUESSED BETWEEN: the one to act for is named by stopping it. A guess would read, run and
// photograph as somebody else.
std::shared_ptr<ibSession> DebuggedSession(ibString& refusal)
{
	if (std::shared_ptr<ibSession> stopped = ParkedSession(ibString()))
		return stopped;
	if (ibSession* const current = ibSession::Current())
		return current->shared_from_this();

	auto* reg = debugServer != nullptr ? ibApplicationInstance::GetSessionRegistry(debugServer->GetApplicationInstance()) : nullptr;
	if (reg == nullptr) {
		refusal = _("The application is not running here, so there is nobody to act for.");
		return nullptr;
	}

	// The base's rows, of every process; Find keeps this one's.
	const ibSessionSnapshot sessions = reg->GetClusterSnapshot();
	std::shared_ptr<ibSession> person;
	unsigned int people = 0;
	for (unsigned int idx = 0; idx < sessions.GetSessionCount(); ++idx) {
		if (sessions.GetSessionKind(idx) != static_cast<int>(ibSessionKind::Workspace))
			continue;
		if (std::shared_ptr<ibSession> found = reg->Find(sessions.GetSession(idx)).Share()) {
			person = std::move(found);
			++people;
		}
	}
	if (people == 1)
		return person;

	refusal = people == 0
		? ibString(_("Nobody is working in this application, so there is no session to act for."))
		: ibString::Format(_("%u people are working in this application. Stop the one to act for at a breakpoint "
			"and ask again."), people);
	return nullptr;
}

// ⭐⭐ THE DEBUGGER'S WORK RUNS ON THE STOPPED THREAD, not on this one: handed to the session parked in
// DoDebugLoop, run there between two waits with the frame the stop shows, and waited for here — what it
// throws is thrown here. An evaluation and the reading of its answer are one piece of work, and so is the
// answer's end: a value made there is let go there.
//
// That thread is where everything the frame touches belongs. Its session answers the questions a frame does
// not — watch or sandbox (the eval mode), cancelled or not, whose rights, which connection the sandbox's
// transaction must be on; an error is kept by the thread that raised it (GetLastError); and an object of
// another program answers only on the thread that made it — reading a COM object from here took every one
// of them marshalled into this thread on every frame (#644).
//
// And the frame cannot go while the work runs: the thread that would unwind it is the one running it. (It
// used to be this thread holding the debug mutex across the evaluation — against the use-after-free of
// 2026-06-05, `thisForm` expanded as the worker resumed, read back from a dead frame as 0xdddddddd.)
//
// False when that session is not parked, or leaves its stop before taking the work: nothing ran.
bool RunInParkedSession(const ibString& sessionGuid, const std::function<void(ibRunContext*)>& work)
{
	auto sess = ParkedSession(sessionGuid);
	if (!sess)
		return false;

	ibSession::ibDebugSession& dbg = sess->Debug();
	std::future<void> done;
	{
		std::unique_lock<std::mutex> lock(dbg.m_mutex);
		if (!dbg.m_debugLoop.load(std::memory_order_acquire) || dbg.m_runContext == nullptr)
			return false;

		ibRunContext* const runContext = dbg.m_runContext;
		dbg.m_work = std::packaged_task<void()>([&work, runContext]() { work(runContext); });
		done = dbg.m_work.get_future();
		dbg.m_cv.notify_all();

		dbg.m_cv.wait(lock, [&dbg]() {
			return !dbg.m_work.valid() || !dbg.m_debugLoop.load(std::memory_order_acquire);
		});
		if (dbg.m_work.valid()) {
			dbg.m_work = std::packaged_task<void()>();   // the stop ended first: taken back, never run
			return false;
		}
	}
	done.get();
	return true;
}
} // namespace

ibDebuggerServer::ibDebuggerServer(ibApplicationInstance* applicationInstance) :
	m_applicationInstance(applicationInstance),
	m_bUseDebug(false), m_bDebugStopLine(false),
	m_numCurrentNumberStopContext(0)
{
	// One per process — owned by ibApplicationInstance. The static
	// `ms_debugServer` is a hot-path cache (interpreter steps read it
	// every opcode through the `debugServer` macro); ctor publishes,
	// dtor retires. If somebody constructs a second one before the
	// first dies, last-writer wins and the first will null the slot
	// in its dtor only if it still owns it.
	ms_debugServer = this;
}

ibMetaDataApplicationBase* ibDebuggerServer::GetMetaData() const
{
	return ibApplicationInstance::GetActiveMetaData(m_applicationInstance);
}

ibDebuggerServer::~ibDebuggerServer()
{
	// Hard guarantee: worker thread is joined BEFORE the CV/mutex fields disappear.
	// Safe to call twice — ShutdownServer already handles nullptr m_socketConnectionThread.
	ShutdownServer();

	if (ms_debugServer == this)
		ms_debugServer = nullptr;
}

bool ibDebuggerServer::CreateServer(const ibString& hostName, unsigned short startPort, bool wait)
{
	ShutdownServer();

	m_socketConnectionThread = std::make_unique<ibDebuggerServerConnection>(hostName, startPort);
	// must be set BEFORE the thread starts — EntryClient reads m_waitConnection in the worker thread
	m_socketConnectionThread->m_waitConnection = wait;

	try {
		m_socketConnectionThread->m_thread = std::thread(&ibDebuggerServerConnection::Entry, m_socketConnectionThread.get());
	}
	catch (const std::system_error&) {
		ShutdownServer();
		return false;
	}

	if (wait) {
		// Hold the bootstrap until the debug client is on the socket, so breakpoints
		// exist before OnStart runs. Bounded, because a process started with --debug
		// and no studio would otherwise never finish starting; when the bound
		// expires it goes on without a debugger. An assertion used to stand here and
		// it fired on a race nobody at the window could act on - the studio scans
		// the ports while this process is still connecting to its database, so the
		// two miss each other on a slow start.
		// The bound is TIME, read off the clock: a count of 5 ms sleeps is not one — on Windows such a sleep lasts
		// a timer tick, ~15 ms, and the 30 s outlasted 67 s with no warning written (2026-12-01).
		const int kWaitForClientMs = 30000;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kWaitForClientMs);

		while (m_socketConnectionThread != nullptr) {

			if (m_bUseDebug || m_socketConnectionThread->m_acceptConnection)
				break;

			if (std::chrono::steady_clock::now() >= deadline) {
				ibJournalWarning(ibT("debugger"),
					ibT("no debug client connected within %d ms - starting without a debugger"),
					kWaitForClientMs);
				break;
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}
	else {
		// Non-blocking server (wes / studio auto-debug): wait for the
		// worker thread to finish binding a port before returning.
		// Caller (e.g. wes's manifest write + listen_after_bind) can now
		// rely on the debug listener already being live, removing the
		// race that left studio's SearchServer scanning empty ports.
		// 500 ms cap is enough for a successful bind in practice — if
		// every port in the diapason is taken the loop exits with the
		// flag still set (worker stores it after the loop terminates,
		// successful or not, see EntryClient).
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
		while (std::chrono::steady_clock::now() < deadline) {
			if (m_socketConnectionThread == nullptr) break;
			if (m_socketConnectionThread->m_bindReady.load(std::memory_order_acquire))
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	}

	return m_socketConnectionThread != nullptr;
}

void ibDebuggerServer::ShutdownServer()
{
	// Moved out FIRST so other threads observing m_socketConnectionThread
	// (e.g. bytecode thread in DoDebugLoop) see null and stop touching it
	// while we join.
	std::unique_ptr<ibDebuggerServerConnection> thread = std::move(m_socketConnectionThread);
	if (thread == nullptr)
		return;

	// Wake any parked DoDebugLoop so the script worker thread(s) unblock.
	// Drains every per-session m_debugLoop + CV — the server-global loop
	// flag this used to clear is gone, so this is the only wake path.
	m_bUseDebug = false;
	WakeAllDebugSessions();

	// Self-join guard: if ShutdownServer is reached from the worker thread itself
	// (e.g. CommandId_Destroy → ForceExit → ~ibDebuggerServer), the join would deadlock.
	// The thread ends when Entry() returns; the object is left behind on purpose — it
	// cannot be destroyed from under its own thread.
	if (std::this_thread::get_id() == thread->m_thread.get_id()) {
		thread->m_stop = true;
		thread->m_thread.detach();
		(void)thread.release();
	}
	// Otherwise the connection's end stops its thread and waits it out (~ibDebuggerServerConnection).
}

#include "backend/backend_mainFrame.h"

void ibDebuggerServer::ClearCollectionBreakpoint()
{
	std::unique_lock<std::shared_mutex> lock(m_breakpointsMutex);

	m_listBreakpoint.clear();
}

namespace {

	// Line `line` of the module stops, on the condition — one breakpoint per line of a module, the last one sent.
	void SetBreakpoint(std::vector<std::vector<std::pair<ibString, ibString>>>& listBreakpoint,
		const ibString& strModuleName, unsigned int line, const ibString& condition)
	{
		if (line >= listBreakpoint.size())
			listBreakpoint.resize(line + 1);
		for (auto& breakpoint : listBreakpoint[line]) {
			if (breakpoint.first == strModuleName) {
				breakpoint.second = condition;
				return;
			}
		}
		listBreakpoint[line].emplace_back(strModuleName, condition);
	}
}

void ibDebuggerServer::WakeDebugSession(const ibString& sessionGuid)
{
	// Empty guid -> wake everyone (legacy / pre-multi-session studio
	// command). Otherwise route only to the matching session so siblings
	// stay parked at their own breakpoints.
	if (sessionGuid.IsEmpty()) { WakeAllDebugSessions(); return; }

	auto* reg = ibApplicationInstance::GetSessionRegistry(GetApplicationInstance());
	if (reg == nullptr) return;

	// Resolve by sid (GetId(), echoed back by the studio from EnterLoop).
	// Find() now searches the live m_own map; it used to hit the dead legacy
	// m_sessions map and return null, so this wake was a no-op masked by the
	// old server-global m_bDebugLoop flag.
	// Fallback: the session actually parked at the breakpoint (front of the
	// debug queue). Guards against sid drift so Continue / Step never strand
	// the parked worker — the failure mode that surfaced when the global flag
	// was removed.
	ibSessionWatch target = reg->Find(sessionGuid);
	if (!target) target = reg->GetActiveDebugTarget();

	// Held for the whole wake — the session cannot be torn down between
	// resolving it and notifying its CV.
	auto sess = target.Share();
	if (!sess) return;

	ibSession::ibDebugSession& d = sess->Debug();
	d.m_debugLoop = false;
	std::lock_guard<std::mutex> lk(d.m_mutex);
	d.m_cv.notify_all();
}

void ibDebuggerServer::WakeAllDebugSessions()
{
	// Iterate live sessions, flip their per-session m_debugLoop off and
	// kick the CV so the script-thread parked in DoDebugLoop returns.
	// Used on connection loss / server shutdown so sibling tabs in a
	// wes process don't stay frozen after the studio disconnects.
	for (auto& [tid, s] : ibSession::SnapshotByThread()) {
		(void)tid;
		if (s == nullptr) continue;
		ibSession::ibDebugSession& d = s->Debug();
		d.m_debugLoop = false;
		std::lock_guard<std::mutex> lk(d.m_mutex);
		d.m_cv.notify_all();
	}
}

bool ibDebuggerServer::IsDebugLooped() const
{
	// Per-session park check. On the debug-server thread ibSession::Current()
	// redirects to the front-of-queue parked session (session registry's
	// debug queue), which is the one any incoming Eval/Step command targets.
	// Advisory only — the eval path re-checks under dbg.m_mutex in
	// RunInParkedSession; the step path re-routes via WakeDebugSession(sid).
	ibSession* sess = ibSession::Current();
	return sess != nullptr && sess->Debug().m_debugLoop.load(std::memory_order_acquire);
}

void ibDebuggerServer::DoDebugLoop(const ibString& strDocPath, const ibString& strModuleName, int numLine, ibRunContext* runContext)
{
	// Own the doc/module path up front. Both params are `const&` into the
	// caller's `byteCode` fields; the LeaveLoop packet below is built AFTER
	// the CV park, by which point the byteCode owner may have been freed
	// (startup-form rebuild) — using the references there would dangle
	// (Face B of the 0xdd debugger UAF, see docs/private/debugger-per-session.md).
	// Local copies survive a free during the park.
	const ibString docPath    = strDocPath;
	const ibString moduleName = strModuleName;

	// Resolve the script-thread's session — caller is ibProcUnit::Execute
	// which runs under ibSessionScope, so Current() is the session that
	// actually hit the breakpoint. The per-session ibDebugSession is the
	// one we'll park on (so concurrent web sessions don't share a global
	// CV / m_runContext).
	ibSession* sess = ibSession::Current();
	if (sess == nullptr) {
		// A run no session stands behind has nowhere to park — bail without touching server-global
		// state. ResetDebugger here would clear breakpoints for everyone.
		return;
	}
	ibSession::ibDebugSession& dbg = sess->Debug();

	dbg.m_runContext = runContext;

	// Snapshot the thread pointer once — ShutdownServer nulls m_socketConnectionThread
	// from another thread and we must not deref the member twice with a concurrent null.
	ibDebuggerServerConnection* const thread = m_socketConnectionThread.get();
	if (thread == nullptr || !thread->IsConnected()) {
		ibDebuggerServer::ResetDebugger();
		return;
	}

	m_numCurrentNumberStopContext = 0;

	if (ConnectionType::ConnectionType_Debugger == thread->GetConnectionType()) {

		ibWriterMemory commandChannelEnterLoop;

		commandChannelEnterLoop.w_u16(CommandId_EnterLoop);
		// Session guid travels with every loop-entry packet so the
		// studio side can route Continue/Step/Eval back to the right
		// session in a multi-tab wes process.
		commandChannelEnterLoop.w_stringZ(sess->GetId());
		commandChannelEnterLoop.w_stringZ(docPath);
		commandChannelEnterLoop.w_stringZ(moduleName);
		commandChannelEnterLoop.w_s32(numLine);

		SendCommand(commandChannelEnterLoop.pointer(), commandChannelEnterLoop.size());
	}

	//send expressions from user
	SendExpressions(runContext);

	//send local variable
	SendLocalVariables(runContext);

	//send stack data to studio
	SendStack();

	//start debug loop
	dbg.m_debugLoop = true;
	m_bDebugStopLine = false;

	// Register this session in the registry's debug queue so debug-thread
	// Current() redirects to it (front-of-queue is the active target).
	// Multiple sessions can be parked simultaneously — they rotate as
	// each one resumes and is removed from the queue. Skip when the
	// registry is gone (post-teardown debug step) — the loop below will
	// just exit on dbg.m_debugLoop being false anyway.
	if (auto* reg = ibApplicationInstance::GetSessionRegistry(GetApplicationInstance()))
		reg->EnterDebugLoop(sess);

	// event-driven wait: woken immediately by Continue/StepInto/StepOver/Detach/Destroy.
	// CV/mutex live on the per-session ibDebugSession so a sibling tab's
	// step doesn't unpark this script thread by accident.
	// 250ms wake-up is a safety tick only.
	//
	// ⭐ …AND A STOP LASTS ONLY WHILE A DEBUGGER HOLDS IT. Every road that loses the studio — the connection
	// dropped, Detach, Destroy, the server shut down — clears m_bUseDebug, and the stop ends with it. Their
	// wake (WakeAllDebugSessions) reaches the sessions bound to a thread, and a desktop's stopped in its start
	// (BeforeStart, inside its window's Show) is not one: a studio closed while it stood there left it parked
	// for good, its window never shown and no studio able to attach (2026-10-21).
	//
	// ⭐ THE DEBUGGER'S WORK IS DONE HERE, on this thread, between two waits (RunInParkedSession): taken under
	// the lock, run outside it — what it runs may come back to this session's debug state.
	while (dbg.m_debugLoop.load(std::memory_order_acquire) && m_bUseDebug.load()) {
		std::unique_lock<std::mutex> lock(dbg.m_mutex);
		dbg.m_cv.wait_for(lock, std::chrono::milliseconds(250), [this, &dbg]() {
			return !dbg.m_debugLoop.load(std::memory_order_acquire) || !m_bUseDebug.load() || dbg.m_work.valid();
		});
		if (dbg.m_work.valid()) {
			std::packaged_task<void()> work = std::move(dbg.m_work);
			dbg.m_cv.notify_all();      // taken: the debug thread waits for the outcome now, not for the stop
			lock.unlock();
			work();
		}
	}

	// (No store here. The loop above exits once the flag reads false or the debugger is gone, and the ONE
	// authoritative clear is the one below, inside the lock, published together with the run-context
	// pointer — an unsynchronised write beside it could only make the pair disagree.)

	// Symmetric leave — front rotation happens automatically: the next
	// parked session (if any) becomes the new active target for any
	// debug-thread Current() lookup. Same tolerance as EnterDebugLoop
	// above for the post-teardown case.
	if (auto* reg = ibApplicationInstance::GetSessionRegistry(GetApplicationInstance()))
		reg->LeaveDebugLoop(sess);

	// Re-snapshot — the socket worker may have gone away during the pause.
	if (ibDebuggerServerConnection* const leaveThread = m_socketConnectionThread.get();
		leaveThread != nullptr && ConnectionType::ConnectionType_Debugger == leaveThread->GetConnectionType()) {

		ibWriterMemory commandChannelLeaveLoop;

		commandChannelLeaveLoop.w_u16(CommandId_LeaveLoop);
		commandChannelLeaveLoop.w_stringZ(sess->GetId());
		commandChannelLeaveLoop.w_stringZ(docPath);
		commandChannelLeaveLoop.w_stringZ(moduleName);
		commandChannelLeaveLoop.w_s32(numLine);

		SendCommand(commandChannelLeaveLoop.pointer(), commandChannelLeaveLoop.size());
	}

	// Activate main frame — pinned by the worker scope of the
	// suspended target's thread. Eval / debug commands route through
	// here while the worker is parked in the CV wait.
	if (auto* frame = ibSession::CurrentFrame())
		frame->RaiseFrame();

	// Drop the eval-visible run context under the per-session debug mutex. m_debugLoop is re-stamped false
	// inside the lock so the gate of RunInParkedSession (flag + pointer) observes one consistent state, and
	// the debug thread waiting there with work this loop never took is told the stop is over — it takes
	// the work back instead of waiting for a thread that has gone on.
	{
		std::lock_guard<std::mutex> lock(dbg.m_mutex);
		dbg.m_debugLoop = false;
		dbg.m_runContext = nullptr;
		dbg.m_cv.notify_all();
	}
}

// Whether an opcode is a "user-stepping" instruction in the debugger
// sense — i.e. the debugger should consider it when deciding to pause
// on step-into / step-over / breakpoint hits. Excluded categories:
//   - Frame-marker opcodes (OPER_FUNC / OPER_END) — synthetic boundaries.
//   - Param-binding opcodes (OPER_SET / OPER_SETCONST / OPER_SET_TYPE)
//     emitted at function entry / call sites — not user-visible lines.
//   - Try/EndTry markers — control-flow brackets.
//   - Tape declarators (OPER_FUNC_PARAM / FUNC_LOCAL / CTX_BEGIN / CTX_END)
//     — pure metadata, NOP at runtime, no source position to stop on.
static bool IsSteppableOpcode(short oper)
{
	switch (oper) {
	case OPER_FUNC:       case OPER_END:
	case OPER_SET:        case OPER_SETCONST:    case OPER_SET_TYPE:
	case OPER_TRY:        case OPER_ENDTRY:
	case OPER_FUNC_PARAM: case OPER_FUNC_LOCAL:
	case OPER_CTX_BEGIN:  case OPER_CTX_END:
		return false;
	default:
		return true;
	}
}

void ibDebuggerServer::EnterDebugger(const ibProcUnitState* state, ibRunContext* runContext, const ibByteUnit& byteCode,
	long& numPrevLine)
{
	if (!m_bUseDebug)
		return;

	if (IsSteppableOpcode(byteCode.m_numOper)) {

		if (byteCode.m_numLine != numPrevLine) {

			if (ibRuntimeProfiler::IsRunning())
				ibRuntimeProfiler::Line(state, runContext, byteCode);

			// ⭐ A LOCAL, and it always was one. It lived on the server as an atomic member, and
			// five command handlers wrote it — every one of those writes landed on a value this
			// line clears before anybody reads it, so they said nothing. What actually parks and
			// wakes a stopped worker is the per-session ibDebugSession::m_debugLoop and its
			// condition variable; this is only "does THIS opcode stop", asked and answered here.
			bool doLoop = false;

			// ⭐ A STEP STOPS ON A MODULE'S LINE (2026-12-15). An expression's own lines — Evaluate, Execute, a lambda
			// one of them made, a breakpoint's condition — are no module's: the studio has no text to show them in
			// (it asked for the module with the empty id and said "nothing open is the module 00000000-…"), and the
			// stack leaves their frames out (SendStack). A step goes through them to the next line of a module, as it
			// goes through a built-in.
			const bool moduleLine = byteCode.m_numLine >= 0 && !(runContext != nullptr && runContext->IsExpressionOnly());

			//step into
			if (m_bDebugStopLine && moduleLine)
			{
				m_bDebugStopLine = false;
				doLoop = true;
			}
			// step through — the run's stack is asked only while a step is pending: finding it goes
			// through the session registry (a lock and a hash of the thread id), and this is every
			// line of every run the debugger is attached to (stack samples 2026-09-14, Debug)
			else if (auto* st = m_numCurrentNumberStopContext ? ibSession::GetPUState() : nullptr;
				st && m_numCurrentNumberStopContext >= st->GetCountRunContext() && moduleLine)
			{
				m_numCurrentNumberStopContext = st->GetCountRunContext();
				doLoop = true;
			}
			else
			{
				//arbitrary breakpoint — its condition taken under the lock and asked outside it: asking runs the
				// script's code, which may come back here
				bool atBreakpoint = false;
				ibString condition;
				{
					std::shared_lock<std::shared_mutex> lock(m_breakpointsMutex);
					if (byteCode.m_numLine < m_listBreakpoint.size()) {
						for (const auto& breakpoint : m_listBreakpoint[byteCode.m_numLine]) {
							if (breakpoint.first == byteCode.m_strDocPath) {
								atBreakpoint = true;
								condition = breakpoint.second;
								break;
							}
						}
					}
				}
				if (atBreakpoint) {
					if (condition.IsEmpty()) {
						doLoop = true;
					}
					else {
						// ⭐ A CONDITION IS ASKED OF THE FRAME THAT REACHED THE LINE - the same evaluation the
						// watch window uses, on this very thread, with this run's locals. A condition that
						// cannot be answered (does not compile, fails on this value) STOPS, and says why: a
						// breakpoint that silently never fires is the one nobody can debug.
						ibValue answer;
						if (ibProcUnit::Evaluate(condition, runContext, answer, false))
							doLoop = answer.GetBoolean();
						else {
							doLoop = true;
							// Why, from the value — Evaluate answers a failure there (procUnit.cpp).
							SendErrorToClient(byteCode.m_strFileName, byteCode.m_strDocPath, byteCode.m_numLine + 1,
								ibString::Format(_("The breakpoint condition '%s' could not be evaluated: %s"),
									condition, answer.GetString()));
						}
					}
				}
			}

			if (doLoop)
				DoDebugLoop(byteCode.m_strFileName, byteCode.m_strDocPath, byteCode.m_numLine + 1, runContext);
		}

		numPrevLine = byteCode.m_numLine;
	}
}

void ibDebuggerServer::SendEvalMessage(const ibString& strMessage, MessageType type)
{
	// ⚠ NO LAZY CreateServer HERE. The error road below opens one when none is running, because an
	// error is worth reaching a developer for; an evaluation that nobody is watching simply has
	// nowhere to go, and opening a socket to say so would be worse than silence.
	if (m_socketConnectionThread == nullptr || !m_socketConnectionThread->IsConnected() || !m_bUseDebug)
		return;

	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_EvalMessage);
	commandChannel.w_stringZ(strMessage);

	// THE LEVEL, so a reader can tell "the document did not post" from "posted 12" without parsing
	// the sentence. Error here is the APPLICATION's word — a business rule declining — and not a
	// fault of the platform; those travel the other road, with a module and a line.
	commandChannel.w_u16((unsigned short)type);

	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerServer::SendErrorToClient(const ibString& strFileName,
	const ibString& strDocPath, unsigned int numLine, const ibString& strErrorMessage)
{
	// ⚠ NOT WAITING FOR A STUDIO. The error is said by the thread that failed — a session's worker, with a client's call
	// waiting on it — and no studio comes for a process run without debugging: it looks for one only when it starts
	// debugging. Waiting here froze the client's window (2026-12-01, "Go to studio"). The listener is opened, so a
	// studio that looks finds this process; the error goes to one that is already here.
	if (m_socketConnectionThread == nullptr)
		CreateServer(defaultHost, ibPort::Debugger.m_first, false);

	if (m_socketConnectionThread == nullptr || !m_socketConnectionThread->IsConnected() || !m_bUseDebug)
		return;

	ibWriterMemory commandChannel;

	commandChannel.w_u16(CommandId_MessageFromServer);
	commandChannel.w_stringZ(strFileName); // file name
	commandChannel.w_stringZ(strDocPath); // module name
	commandChannel.w_u32(numLine); // line code
	commandChannel.w_stringZ(strErrorMessage); // error message

	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerServer::SendExpressions(ibRunContext* runContext)
{
	if (m_listExpression.empty())
		return;

	// ⭐⭐ ONE FRAME PER ASKER — because that is the frame the far end reads: the command, WHO ASKED, how
	// many items, then the items (debugClient.cpp, CommandId_SetExpressions). Everything watched is
	// refreshed at every stop, and what is watched was asked for by different listeners — the IDE's watch
	// window, the assistant — each of which takes only what is addressed to it. So the expressions are
	// gathered by their asker first, and each group is answered in its own name.
	//
	// 🛑 THIS FRAME USED TO HAVE NO ASKER IN IT AT ALL: the item count stood where the reader expects the
	// name, so it read a string out of a number, walked off the end of the frame and closed the connection
	// — the "the debugger detaches by itself" of 2026-09-25, on the first step with anything in the watch
	// window. See the note on m_listExpression for why the name has to be kept per expression.
	using ibWatchedItem = decltype(m_listExpression)::value_type;   // the id it is known by -> what is watched

	std::map<ibString, std::vector<const ibWatchedItem*>> byAsker;
	for (const auto& watched : m_listExpression)
		byAsker[watched.second.m_asker].push_back(&watched);

	for (const auto& group : byAsker) {

		ibWriterMemory commandChannel;

		//header
		commandChannel.w_u16(CommandId_SetExpressions);
		commandChannel.w_stringZ(group.first);
		commandChannel.w_u32(group.second.size());

		for (const auto* watched : group.second) {
			//header
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
			commandChannel.w_u64(watched->first);
#else
			commandChannel.w_u32(watched->first);
#endif
			//variable
			commandChannel.w_stringZ(watched->second.m_expression);

			// A value of its own for each: Evaluate writes why it failed only into an empty one, and a value shared
			// with the item before showed that item's value beside "<error>" (2026-12-15: `hidden` read "9", the
			// constant's Value watched above it).
			ibValue vResult;
			if (ibProcUnit::Evaluate(watched->second.m_expression, runContext, vResult, false)) {
				commandChannel.w_stringZ(vResult.GetString());
				commandChannel.w_stringZ(vResult.GetClassName());
				//array
				commandChannel.w_u32(vResult.GetNProps());
			}
			else {
				// Why, from the value — Evaluate answers a failure there and takes it off the error chain
				// (procUnit.cpp), so the chain is empty by now.
				commandChannel.w_stringZ(vResult.GetString());
				commandChannel.w_stringZ(ibT("<error>"));
				//array
				commandChannel.w_u32(0);
			}
		}

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
}

void ibDebuggerServer::SendLocalVariables(ibRunContext* runContext)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_SetLocalVariables);

	// Pick the symbol table that matches the running frame:
	//   - inside a function (m_currentFunction != null) → that function's
	//     m_listLocals (slot indices index the function's frame).
	//   - module body (m_currentFunction == null) → bytecode-level m_listVar.
	// Mixing them would index out-of-bounds (module slots > function
	// frame size, or vice-versa) — exactly the AV trap we hit before.
	if (runContext == nullptr) {
		commandChannel.w_u32(0);
		SendCommand(commandChannel.pointer(), commandChannel.size());
		return;
	}

	const long frameVarCount = runContext->GetLocalCount();

	// Show only user-declared frame slots (Local + Export). Excluded:
	//   - ContextProp: m_slotIndex is a prop-index in the parent's
	//     helper, not a frame slot; would mis-render ambient data.
	//   - Context / External: top-level bindings (Manager / ThisForm /
	//     externs) live in a frame slot but they're ambient symbols,
	//     not user locals; keep them out of the locals window.
	auto isLocalsViewable = [](const ibByteCode::ibByteCodeVarInfo& info) {
		return info.IsUserLocal();
	};

	auto emitVar = [&](const ibByteCode::ibByteCodeVarInfo& info, const ibString& renderedName) {
		// Defensive bound check — don't deref past the current frame.
		// Should never fire for well-formed bytecode but if compile
		// stamping ever drifts we send a placeholder rather than crash.
		const bool inRange = info.m_slotIndex >= 0 && info.m_slotIndex < frameVarCount;
		ibValue* locRefValue = inRange
			? runContext->m_pRefLocVars[info.m_slotIndex]
			: nullptr;
		commandChannel.w_stringZ(renderedName);
		commandChannel.w_stringZ(locRefValue ? locRefValue->GetString()    : ibString());
		commandChannel.w_stringZ(locRefValue ? locRefValue->GetClassName() : ibString());
		commandChannel.w_u32(locRefValue ? locRefValue->GetNProps() : 0);
	};

	// Pick the symbol table that matches the running frame:
	//   - inside a function (m_currentFunction != null) → that function's
	//     m_listLocals (slot indices relative to the function frame).
	//   - module body (m_currentFunction == null) → bytecode-level
	//     m_listVar (slot indices relative to the module frame).
	// Both are vector<ibByteCodeVarInfo> after the unification — same
	// iteration shape, single emit loop.
	const std::vector<ibByteCode::ibByteCodeVarInfo>* table = nullptr;
	if (runContext->m_currentFunction != nullptr)
		table = &runContext->m_currentFunction->m_listLocals;
	else if (const ibByteCodeConstPtr& bc = runContext->GetByteCode())
		table = &bc->m_listVar;

	if (table == nullptr) {
		commandChannel.w_u32(0);
		SendCommand(commandChannel.pointer(), commandChannel.size());
		return;
	}

	// Scope-depth filter — block-locals carry compile-time
	// m_scopeDepth > 0; runtime tracks m_currentScopeDepth via
	// OPER_CTX_BEGIN (push, ++) / CTX_END (pop, --). Entry is visible
	// iff its declared depth ≤ current depth. Fn-frame / module-body
	// vars are stamped 0 → always visible.
	auto isInScope = [&](const ibByteCode::ibByteCodeVarInfo& info) -> bool {
		if (info.m_slotIndex < 0 || info.m_slotIndex >= frameVarCount)
			return false;
		return info.m_scopeDepth <= runContext->m_currentScopeDepth;
	};

	// Closure capture (Phase F) — show what the lambda took from its outer
	// frames as additional Locals entries with "<fn>.<var>" labels. Walks
	// m_parentRunContext chain (set in OPER_CALL_LAMBDA to the lexical
	// parent for lambdas); each ancestor of the CAPTURED kind
	// (ibRunCaptureContext = what a closure took from one frame) contributes
	// the UserLocal entries it took — a slot it did not take still points at
	// its own empty storage, and showing it empty would say the variable is.
	// Ordinary parents (regular call callers) are skipped — they belong to
	// the call stack view, not Locals.
	auto isTaken = [](const ibRunContext* ctx, const ibByteCode::ibByteCodeVarInfo& v) {
		return v.IsUserLocal() && v.m_slotIndex >= 0 && v.m_slotIndex < ctx->GetLocalCount()
			&& ctx->m_pRefLocVars[v.m_slotIndex] != &ctx->m_pLocVars[v.m_slotIndex];
	};
	auto emitFromCtx = [&](ibRunContext* ctx, const ibString& prefix) {
		const std::vector<ibByteCode::ibByteCodeVarInfo>* pTable = nullptr;
		if (ctx->m_currentFunction != nullptr)
			pTable = &ctx->m_currentFunction->m_listLocals;
		else if (const ibByteCodeConstPtr& bc = ctx->GetByteCode())
			pTable = &bc->m_listVar;
		if (pTable == nullptr) return;
		for (const auto& v : *pTable) {
			if (!isTaken(ctx, v)) continue;
			ibValue* const locRefValue = ctx->m_pRefLocVars[v.m_slotIndex];
			const ibString rendered = prefix.IsEmpty()
				? v.m_strRealName
				: (prefix + ibT(".") + v.m_strRealName);
			commandChannel.w_stringZ(rendered);
			commandChannel.w_stringZ(locRefValue ? locRefValue->GetString()    : ibString());
			commandChannel.w_stringZ(locRefValue ? locRefValue->GetClassName() : ibString());
			commandChannel.w_u32(locRefValue ? locRefValue->GetNProps() : 0);
		}
	};

	// Pass 1 — count own + captured user-locals.
	uint32_t emitCount = 0;
	for (const auto& v : *table)
		if (isLocalsViewable(v) && isInScope(v)) ++emitCount;
	for (ibRunContext* p = runContext->m_parentRunContext; p != nullptr; p = p->m_parentRunContext) {
		if (AsCaptureContext(p) == nullptr) continue;   // skip ordinary frames — only a captured one is a closure's
		const auto* pTable = (p->m_currentFunction != nullptr)
			? &p->m_currentFunction->m_listLocals
			: (p->GetByteCode() != nullptr ? &p->GetByteCode()->m_listVar : nullptr);
		if (pTable == nullptr) continue;
		for (const auto& v : *pTable) if (isTaken(p, v)) ++emitCount;
	}
	commandChannel.w_u32(emitCount);

	// Pass 2 — emit own.
	for (const auto& v : *table) {
		if (!isLocalsViewable(v)) continue;
		if (!isInScope(v)) continue;
		emitVar(v, v.m_strRealName);
	}

	// Pass 2b — emit captured frames in chain order. Label =
	// owning fn's m_strRealName (or "<module>" for module bodies).
	for (ibRunContext* p = runContext->m_parentRunContext; p != nullptr; p = p->m_parentRunContext) {
		if (AsCaptureContext(p) == nullptr) continue;
		const ibString fnName = p->m_currentFunction != nullptr
			? p->m_currentFunction->m_strRealName
			: ibString(ibT("<module>"));
		emitFromCtx(p, fnName);
	}

	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerServer::SendStack()
{
	ibWriterMemory commandChannel;

	auto* puState = ibSession::GetPUState();
	const unsigned int frameCount = puState ? puState->GetCountRunContext() : 0;

	commandChannel.w_u16(CommandId_SetStack);

	// 🛑 THE COUNT IS OF THE FRAMES WRITTEN (2026-12-15). It was the run's frame count, written before the walk that
	// skips some of them — an expression's, one with no bytecode, one past its code — so the client read the count's
	// worth of rows past the frame's end and closed the connection ("a frame of 106 bytes could not be read"): a step
	// into a lambda made by `Execute` passed through the expression's frame. The rows go to their own buffer, and the
	// count is what it holds.
	ibWriterMemory frames;
	unsigned int written = 0;

	for (unsigned int i = frameCount; i > 0; i--) { // walk call stack top-down

		ibRunContext* runContext = puState->GetRunContext(i - 1);
		const ibByteCodeConstPtr byteCode = runContext ? runContext->GetByteCode() : nullptr;
		if (runContext == nullptr || byteCode == nullptr)
			continue;

		// Skip eval/expression-only frames — bytecode-side flag, no
		// compile-context dependency.
		if (byteCode->m_bExpressionOnly)
			continue;

		const long lCurLine = runContext->m_lCurLine;
		if (lCurLine < 0 || lCurLine > (long)byteCode->m_listCode.size())
			continue;

		ibString strFullName = byteCode->m_listCode[lCurLine].m_strModuleName;
		strFullName += ibT(".");

		// Function name + parameters from bytecode-side m_currentFunction.
		// nullptr = module-body (initializer); otherwise render fn signature
		// using m_strRealName + m_listParam (name on each ibByteParam).
		const ibByteCode::ibByteFunction* fn = runContext->m_currentFunction;
		if (fn != nullptr) {
			strFullName += fn->m_strRealName.IsEmpty()
				? ibString(ibT("<fn>"))
				: fn->m_strRealName;
			strFullName += ibT("(");
			const size_t paramCount = fn->m_listParam.size();
			const long frameVarCount = runContext->GetLocalCount();
			for (size_t j = 0; j < paramCount; j++) {
				const ibString& paramName = (j < fn->m_listParam.size())
					? fn->m_listParam[j].m_strName
					: ibString::Format(ibT("p%zu"), j);
				// Params occupy slots [0, paramCount) — defended via
				// frameVarCount in case a half-initialised frame races
				// with debugger probe.
				ibString valStr;
				if ((long)j < frameVarCount) {
					ibValue* slot = runContext->m_pRefLocVars[j];
					if (slot != nullptr) valStr = slot->GetString();
				}
				strFullName += paramName + ibT(" = ") + valStr;
				if (j + 1 < paramCount)
					strFullName += ibT(", ");
			}
			strFullName += ibT(")");
		}
		else {
			strFullName += ibT("<initializer>");
		}
		frames.w_stringZ(byteCode->m_listCode[lCurLine].m_strDocPath);
		frames.w_stringZ(strFullName);
		frames.w_u32(byteCode->m_listCode[lCurLine].m_numLine + 1);
		written++;
	}

	commandChannel.w_u32(written);
	commandChannel.w(frames.pointer(), (std::uint32_t)frames.size());

	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerServer::RecvCommand(void* pointer, unsigned int length)
{
	if (m_socketConnectionThread != nullptr)
		m_socketConnectionThread->RecvCommand(pointer, length);
}

void ibDebuggerServer::SendCommand(void* pointer, unsigned int length)
{
	if (m_socketConnectionThread != nullptr)
		m_socketConnectionThread->SendCommand(pointer, length);
}

//////////////////////////////////////////////////////////////////////

namespace {

// THE STUDIO'S SOCKET — what it says goes to its queue, for the debug thread, and so does its going.
class ibCommandRelay : public ibWebSocketHandler {
public:

	ibCommandRelay(std::shared_ptr<ibWebSocket> socket, std::shared_ptr<ibDebugCommandQueue> commandQueue) :
		m_socket(std::move(socket)), m_commandQueue(std::move(commandQueue))
	{
	}

	virtual void OnMessage(const ibString&) override
	{
		m_socket->Close(ibWebSocketClose::Unsupported, "the debugger speaks binary");
	}

	virtual void OnBinary(std::string data) override
	{
		m_commandQueue->Push(std::move(data));
	}

	virtual void OnClose() override
	{
		m_commandQueue->Stop(std::string());
	}

private:
	std::shared_ptr<ibWebSocket>         m_socket;
	std::shared_ptr<ibDebugCommandQueue> m_commandQueue;
};

} // namespace

bool ibDebuggerServer::ibDebuggerServerConnection::IsConnected() const
{
	std::lock_guard<std::mutex> lock(m_socketMutex);
	return m_socket != nullptr;
}

std::shared_ptr<ibDebugCommandQueue> ibDebuggerServer::ibDebuggerServerConnection::AcceptConnection(const std::shared_ptr<ibWebSocket>& socket)
{
	// ONE STUDIO AT A TIME — a second one is refused while the first is on, as the listener used to leave it in
	// the backlog until the first had gone.
	std::lock_guard<std::mutex> lock(m_socketMutex);
	if (m_socket != nullptr)
		return nullptr;
	m_socket = socket;
	m_commandQueue = std::make_shared<ibDebugCommandQueue>();
	m_acceptConnection = true;
	return m_commandQueue;
}

bool ibDebuggerServer::ibDebuggerServerConnection::StartServer()
{
	m_socketServer = std::make_unique<ibHttpServer>();
	m_socketServer->WebSocket("/debugger", [this](const std::shared_ptr<ibWebSocket>& socket) -> std::shared_ptr<ibWebSocketHandler> {
		const std::shared_ptr<ibDebugCommandQueue> commandQueue = AcceptConnection(socket);
		if (commandQueue == nullptr)
			return nullptr;
		return std::make_shared<ibCommandRelay>(socket, commandQueue);
	});

	ibHttpServerOptions options;
	options.m_host = std::string(m_strHostName.utf8_str());
	// The debuggee need not be on the studio's machine (debugger-architecture.md § 1), and the studio speaks
	// ws:// only to it — the one exception left (the option says so).
	options.m_clearBeyondMachine = true;
	// The threads only move bytes and hand them over: one of each is plenty for a studio at a time and the
	// scanners knocking.
	options.m_threads = 1;
	options.m_workers = 1;
	options.m_maxConnections = 8;

	std::string error;
	for (unsigned int port = m_numHostPort; port < static_cast<unsigned int>(m_numHostPort) + ibPort::Debugger.m_count; ++port) {
		options.m_httpPort = static_cast<std::uint16_t>(port);
		if (m_socketServer->Start(options, error))
			return true;
	}

	ibJournalWarning(ibT("debugger"), ibT("debug server: no port from %u to %u on %s: %s"),
		static_cast<unsigned int>(m_numHostPort), static_cast<unsigned int>(m_numHostPort) + ibPort::Debugger.m_count - 1,
		m_strHostName, ibString::FromUTF8(error));
	m_socketServer.reset();
	return false;
}

void ibDebuggerServer::ibDebuggerServerConnection::WaitConnection()
{
	m_waitConnection = true;
}

void ibDebuggerServer::ibDebuggerServerConnection::Disconnect()
{
	// 🔎 THE DELIBERATE DETACH, from whichever of its three callers asked: the Detach command, the
	// Destroy command, or a connection type the studio no longer recognises. The wire line printed
	// a moment earlier says which — this one says the socket went with it, which is what separates
	// this road from a connection that was lost.
	std::shared_ptr<ibWebSocket> socket;
	{
		std::lock_guard<std::mutex> lock(m_socketMutex);
		socket.swap(m_socket);
		m_commandQueue.reset();
	}

	ibJournalInfo(ibT("debugger"),
		ibT("debug server: disconnecting on purpose - type=%d, socket %s"),
		static_cast<int>(m_connectionType), socket != nullptr ? ibT("held") : ibT("gone"));

	m_connectionType = m_waitConnection ?
		ConnectionType::ConnectionType_Waiter : ConnectionType::ConnectionType_Scanner;

	if (socket != nullptr)
		socket->Close(ibWebSocketClose::Normal, "detached");
}

ibDebuggerServer::ibDebuggerServerConnection::ibDebuggerServerConnection(const ibString& strHostName, unsigned short numHostPort) :
	m_waitConnection(false),
	m_connectionType(ConnectionType::ConnectionType_Unknown),
	m_strHostName(strHostName), m_numHostPort(numHostPort),
	m_acceptConnection(false)
{
}

ibDebuggerServer::ibDebuggerServerConnection::~ibDebuggerServerConnection()
{
	// The thread told to end and waited out: the connection object owns the port, and its own thread takes it down —
	// EntryClient waits in a bounded interval, so the stop is observed and the join returns after the port has stopped.
	m_stop = true;
	if (m_thread.joinable())
		m_thread.join();

	// The port is down before the thread ends (EntryClient); a thread that never ran has none.
	m_socketServer.reset();

	// (No pointer to it is left behind: the server let go of it before its end — ShutdownServer moves it out.)
}

void ibDebuggerServer::ibDebuggerServerConnection::Entry()
{
	// Mark this OS thread as a debug worker so ibSession::Current()
	// redirects to whichever script thread is currently parked at a
	// breakpoint instead of returning nullptr (we never bind an
	// ibSession to this thread directly). Symmetric Unregister at
	// every exit path below.
	//
	// The registry is its OWNER's — the base whose application made this debugger — and the registration
	// is what lets ibSession::Current() on this thread find that registry at all: the thread has no session
	// and names no base (ibSessionRegistry::ForDebugThread).
	const auto debugTid = std::this_thread::get_id();
	if (auto* reg = ms_debugServer != nullptr
			? ibApplicationInstance::GetSessionRegistry(ms_debugServer->GetApplicationInstance()) : nullptr)
		reg->RegisterDebugThread(debugTid);

	// An escape ends the connection, not the process — out of a std::thread it would terminate it.
	try {
		EntryClient();
	}
	catch (...) {
		ibJournalError(ibT("debugger"), ibT("debug server: the connection's thread left by an exception"));
	}

	// Symmetric unregister — tolerate a teardown that's already nulled
	// appData (debug listener thread can outlive ibApplicationInstance on the
	// crash path; we don't want to AV here on the way out).
	if (auto* reg = ms_debugServer != nullptr
			? ibApplicationInstance::GetSessionRegistry(ms_debugServer->GetApplicationInstance()) : nullptr)
		reg->UnregisterDebugThread(debugTid);

	if (ms_debugServer != nullptr)
		ms_debugServer->ResetDebugger();
}

void ibDebuggerServer::ibDebuggerServerConnection::EntryClient()
{
	// Signal the spawning thread that the port is up — or that it never will be: the wes manifest path uses this to
	// avoid writing the URL before the debug port is actually accepting connections.
	const bool listening = StartServer();
	m_bindReady.store(true, std::memory_order_release);

	// The studio this thread is serving: the queue in the slot, as this thread last saw it. The slot is the port's
	// to fill (AcceptConnection) and either side's to empty — the studio closing, or Disconnect.
	std::shared_ptr<ibDebugCommandQueue> held;

	// 🔎 WHY THIS END STOPPED READING — the same word the studio's loop keeps for itself (debugClient.cpp), so the
	// two journals can be read side by side: the end that printed its reason first is the end that ended the session.
	const ibChar* leftBy = ibT("the slot emptied - Disconnect let the studio go");

	while (listening && !m_stop) {

		std::shared_ptr<ibDebugCommandQueue> current;
		{
			std::lock_guard<std::mutex> lock(m_socketMutex);
			current = m_commandQueue;
		}

		if (held != nullptr && held != current) {

			// 🔎 …AND WHICH CONNECTION IT WAS.
			ibJournalInfo(ibT("debugger"), ibT("debug server: the read loop gave up on %s - type=%d"),
				leftBy, static_cast<int>(m_connectionType));

			// Connection lost (client disconnected, process killed, malformed packet, etc.) — release any bytecode
			// thread blocked in DoDebugLoop and disable further breakpoint traps. Without this the debuggee main
			// thread stays parked in the CV wait forever, preventing the debuggee from shutting down.
			if (ms_debugServer != nullptr)
				ms_debugServer->ResetDebugger();

			m_waitConnection = false;
			m_connectionType = ConnectionType::ConnectionType_Unknown;
			leftBy = ibT("the slot emptied - Disconnect let the studio go");
		}
		held = current;

		// Waiting in a short, bounded interval: the stop is asked as often as it used to be.
		if (current == nullptr) {
			std::this_thread::sleep_for(std::chrono::milliseconds(waitDebuggerTimeout));
			continue;
		}

		std::string command;
		if (!current->Pop(command, waitDebuggerTimeout)) {
			if (current->IsStopped()) {
				// The studio's socket went: out of the slot, if Disconnect has not taken it already.
				std::lock_guard<std::mutex> lock(m_socketMutex);
				if (m_commandQueue == current) {
					m_socket.reset();
					m_commandQueue.reset();
					leftBy = ibT("the studio's socket closing");
				}
			}
			continue;
		}

		// 🛑 A FRAME THIS END CANNOT READ ENDS THE CONNECTION, NOT THE PROCESS. The reader refuses a short block and a
		// string with no terminator (core/memory/memoryStream.cpp), and that refusal travels up here — on the connection thread,
		// where an escaping exception takes the debuggee down with it. The client's loop already stops the same way
		// (debugClient.cpp). A bad frame means the two ends no longer agree about the wire; the honest thing left is
		// to stop reading it.
		const unsigned int length = static_cast<unsigned int>(command.size());
		if (length == 0)
			continue;
		try {
			// ⭐ A FRAME IS WORK FOR THE BASE THIS SERVER DEBUGS, session or none. This thread answers through the session
			// of whoever is logged in, and with nobody logged in it worked for no base: `code_run` on a web server nobody
			// had opened raised "works for no base" and the raise read as a bad frame, closing the debugger's connection.
			const ibApplicationInstanceScope working(debugServer != nullptr ? debugServer->GetApplicationInstance() : nullptr);
#if _USE_NET_COMPRESSOR == 1
			BYTE* dest = nullptr; unsigned int dest_sz = 0;
			_decompressLZ(&dest, &dest_sz, command.data(), length);
			RecvCommand(dest, dest_sz); free(dest);
#else
			RecvCommand(command.data(), length);
#endif
		}
		catch (const ibCoreException& err) {
			ibJournalError(ibT("debugger"),
				ibT("debug server: a frame of %u bytes could not be read, closing the connection: %s"),
				length, err.GetErrorDescription());
			std::shared_ptr<ibWebSocket> socket;
			{
				std::lock_guard<std::mutex> lock(m_socketMutex);
				if (m_commandQueue == current) {
					socket.swap(m_socket);
					m_commandQueue.reset();
				}
			}
			if (socket != nullptr)
				socket->Close(ibWebSocketClose::ProtocolError, "a frame this end could not read");
			leftBy = ibT("a frame this end could not read");
		}
	}

	// The port first: nothing arrives once it is down, and every handler has been told.
	if (m_socketServer != nullptr) {
		m_socketServer->Stop();
		m_socketServer.reset();
	}
	{
		std::lock_guard<std::mutex> lock(m_socketMutex);
		m_socket.reset();
		m_commandQueue.reset();
	}

	m_waitConnection = false;
	m_acceptConnection = false;

	m_connectionType = ConnectionType::ConnectionType_Unknown;
}

void ibDebuggerServer::ibDebuggerServerConnection::RecvCommand(void* pointer, unsigned int length)
{
	ibReaderMemory commandReader(pointer, length);
	ibASSERT(ms_debugServer != nullptr);
	std::uint16_t commandFromClient = commandReader.r_u16();

	// 🔎 WHAT ARRIVED, IN ORDER. A command id this end does not know is the fingerprint of a frame
	// assembled from two writers' bytes, and it is otherwise invisible: every branch below is an
	// `if`, and a stranger falls off the end of the chain in silence.
	ibJournalInfo(ibT("debugger.wire"),
		ibT("debug server <- command %d of %u bytes, type=%d"),
		static_cast<int>(commandFromClient), length, static_cast<int>(m_connectionType));

	if (commandFromClient == CommandId_VerifyConnection) {

		m_connectionType = m_waitConnection ?
			ConnectionType::ConnectionType_Waiter : ConnectionType::ConnectionType_Scanner;

		ibWriterMemory commandChannel_SetConnectionType;
		commandChannel_SetConnectionType.w_u16(CommandId_SetConnectionType);
		commandChannel_SetConnectionType.w_u16(static_cast<std::uint16_t>(m_connectionType));
		SendCommand(commandChannel_SetConnectionType.pointer(), commandChannel_SetConnectionType.size());

		ibWriterMemory commandChannel_VerifyConnection;
		commandChannel_VerifyConnection.w_u16(CommandId_VerifyConnection);
		// The base's active application, and the base — down the chain, not "the current one": this is the debug
		// thread, which has no session of its own.
		const ibMetaDataApplicationBase* const active = debugServer->GetMetaData();
		commandChannel_VerifyConnection.w_stringZ(active != nullptr ? ibString(active->GetApplicationGuid()) : ibString());
		commandChannel_VerifyConnection.w_stringZ(active != nullptr ? active->GetApplicationMD5() : ibString());
		commandChannel_VerifyConnection.w_stringZ(debugServer->GetApplicationInstance()->GetUserName());
		commandChannel_VerifyConnection.w_stringZ(debugServer->GetApplicationInstance()->GetComputerName());
		SendCommand(commandChannel_VerifyConnection.pointer(), commandChannel_VerifyConnection.size());
	}
	else if (commandFromClient == CommandId_SetConnectionType) {
		m_connectionType = static_cast<ConnectionType>(commandReader.r_u16());
		if (m_connectionType == ConnectionType::ConnectionType_Unknown)
			ibDebuggerServerConnection::Disconnect();
	}
	else if (commandFromClient == CommandId_StartSession) {
		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_GetArrayBreakpoint);
		SendCommand(commandChannel.pointer(), commandChannel.size());
		m_connectionType = ConnectionType::ConnectionType_Debugger;
	}
	else if (commandFromClient == CommandId_SetArrayBreakpoint) {
		// full-replace semantics: the stale breakpoints go, so a reconnect cannot accumulate duplicates — read whole
		// first, and put in place of the old under the lock at once
		std::vector<std::vector<std::pair<ibString, ibString>>> listBreakpoint;
		unsigned int countBreakpoints = commandReader.r_u32();
		//parse breakpoints
		for (unsigned int i = 0; i < countBreakpoints; i++) {
			unsigned int countBreakPoints = commandReader.r_u32();
			ibString strModuleName; commandReader.r_stringZ(strModuleName);
			for (unsigned int j = 0; j < countBreakPoints; j++) {
				const unsigned int line = commandReader.r_u32();
				ibString condition; commandReader.r_stringZ(condition);
				SetBreakpoint(listBreakpoint, strModuleName, line, condition);
			}
		}
		{
			std::unique_lock<std::shared_mutex> lock(ms_debugServer->m_breakpointsMutex);
			ms_debugServer->m_listBreakpoint.swap(listBreakpoint);
		}
		ms_debugServer->m_bUseDebug = true;
	}
	else if (commandFromClient == CommandId_ToggleBreakpoint) {
		// Sets the line's breakpoint, or gives the one there a new condition - one per line, the last sent.
		ibString strModuleName; commandReader.r_stringZ(strModuleName);
		unsigned int line = commandReader.r_u32();
		commandReader.r_s32();   // the offset the studio's edits have moved it by - the runtime counts committed lines
		ibString condition; commandReader.r_stringZ(condition);
		std::unique_lock<std::shared_mutex> lock(ms_debugServer->m_breakpointsMutex);
		SetBreakpoint(ms_debugServer->m_listBreakpoint, strModuleName, line, condition);
	}
	else if (commandFromClient == CommandId_RemoveBreakpoint) {

		ibString strModuleName; commandReader.r_stringZ(strModuleName);
		unsigned int line = commandReader.r_u32();
		std::unique_lock<std::shared_mutex> lock(ms_debugServer->m_breakpointsMutex);
		if (line < ms_debugServer->m_listBreakpoint.size()) {
			auto& breakpoints = ms_debugServer->m_listBreakpoint[line];
			std::erase_if(breakpoints, [&strModuleName](const auto& breakpoint) { return breakpoint.first == strModuleName; });
		}
	}
	else if (commandFromClient == CommandId_AddExpression) {
		// ⭐ WHICH STOP this is about — read first, like every step reads it (see ParkedSession).
		ibString sid;           commandReader.r_stringZ(sid);
		// ⭐ WHO ASKED — carried through untouched. The server does not know what a listener is and
		// has no use for this; it exists so the ANSWER can find its way back to the one window that
		// wanted it, instead of reaching every window and being sorted out there by guesswork.
		ibString strAsker;      commandReader.r_stringZ(strAsker);
		ibString strExpression; commandReader.r_stringZ(strExpression);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
		unsigned long long id = commandReader.r_u64();
#else
		unsigned int id = commandReader.r_u32();
#endif
		ibWriterMemory commandChannel;

		commandChannel.w_u16(CommandId_SetExpressions);
		commandChannel.w_stringZ(strAsker);
		commandChannel.w_u32(1); // first elements

		if (IsSessionParked(sid)) {
			//header
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
			commandChannel.w_u64(id);
#else
			commandChannel.w_u32(id);
#endif
			//variable
			commandChannel.w_stringZ(strExpression);
			ibString strValue, strType = ibT("<error>");
			unsigned int propCount = 0;
			RunInParkedSession(sid, [&](ibRunContext* runContext) {
				ibValue vResult;
				if (ibProcUnit::Evaluate(strExpression, runContext, vResult, false)) {
					strValue = vResult.GetString();
					strType = vResult.GetClassName();
					propCount = vResult.GetNProps();
				}
				else {
					strValue = vResult.GetString();   // why, as SendExpressions sends it
				}
			});
			commandChannel.w_stringZ(strValue);
			commandChannel.w_stringZ(strType);
			//count of elemetns
			commandChannel.w_u32(propCount);
			//send expression
			SendCommand(commandChannel.pointer(), commandChannel.size());
			//set expression in map
			ms_debugServer->m_listExpression.insert_or_assign(id, ibWatchedExpression{ strAsker, strExpression });
		}
		else {
			//header 
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
			commandChannel.w_u64(id);
#else
			commandChannel.w_u32(id);
#endif 
			//variable
			commandChannel.w_stringZ(strExpression);
			commandChannel.w_stringZ(ibEmptyString);
			commandChannel.w_stringZ(ibEmptyString);
			//count of elemetns 
			commandChannel.w_u32(0);
			//send expression 
			SendCommand(commandChannel.pointer(), commandChannel.size());
			//set expression in map 
			ms_debugServer->m_listExpression.insert_or_assign(id, ibWatchedExpression{ strAsker, strExpression });
		}
	}
	else if (commandFromClient == CommandId_ExpandExpression) {
		ibString sid;        // which stop — see CommandId_AddExpression
		commandReader.r_stringZ(sid);
		ibString strAsker;   // carried through — see CommandId_AddExpression
		commandReader.r_stringZ(strAsker);
		ibString strExpression;
		commandReader.r_stringZ(strExpression);
		if (IsSessionParked(sid)) {
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
			unsigned long long id = commandReader.r_u64();
#else
			unsigned int id = commandReader.r_u32();
#endif
			// Worked out and read on the stopped thread — see RunInParkedSession.
			RunInParkedSession(sid, [&](ibRunContext* runContext) {
				ibValue vResult;
				if (!ibProcUnit::Evaluate(strExpression, runContext, vResult, false))
					return;
				ibWriterMemory commandChannel;
				commandChannel.w_u16(CommandId_ExpandExpression);
				commandChannel.w_stringZ(strAsker);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
				commandChannel.w_u64(id);
#else
				commandChannel.w_u32(id);
#endif
				// Filter out scope-local props (ThisObject / ThisForm /
				// similar). They're bc-internal — must not surface in
				// the watch's expanded view of an object the user
				// reached from outside.
				const long nPropsAll = vResult.GetNProps();
				long nPropsVisible = 0;
				for (long i = 0; i < nPropsAll; i++) {
					if (!vResult.IsPropScoped(i)) ++nPropsVisible;
				}
				//count of attribute
				commandChannel.w_u32((unsigned int)nPropsVisible);

				//send varables
				for (long i = 0; i < vResult.GetNProps(); i++) {
					if (vResult.IsPropScoped(i)) continue;
					const ibString& strPropName = vResult.GetPropName(i); const long lPropNum = vResult.FindProp(strPropName);
					if (lPropNum != ibNOT_FOUND) {

						ibString strPropValue;
						ibString strPropType;

						unsigned int propCount = 0;

						try {
							// ⭐⭐ "CANNOT BE READ" IS AN ANSWER HERE, NOT A FAILURE. This is the debugger SHOWING
							// what an object holds, field by field, and one it cannot read is a row that says so
							// in its VALUE and TYPE — the same shape a read that fails below already takes.
							//
							// 🛑 IT RAISED, and a raise outside the interpreter's eval mode is REPORTED: the
							// person got an error window, with a call stack, for a field they only hovered over
							// (Max, 2026-09-25: *"it should not be an exception, just that the value cannot be
							// read — there, where the value and the type are"*).
							//
							// Where the SCRIPT reaches for the member the exception is right and stays right
							// (procUnit.cpp, OPER_GET_A): code asking for what it may not read must be stopped.
							// Looking is not asking.
							if (!vResult.IsPropReadable(lPropNum)) {
								strPropValue = _("<the value cannot be read>");
								strPropType = ibT("<error>");
							}
							else {
								//send attribute body
								ibValue vAttribute;
								if (vResult.GetPropVal(lPropNum, vAttribute)) {

									strPropValue = vAttribute.GetString();
									strPropType = vAttribute.GetClassName();
								}
								else {
									strPropValue = ibBackendException::GetLastError();
									strPropType = ibT("<error>");
								}
								//count of attribute
								propCount = vAttribute.GetNProps();
							}
						}
						catch (const ibCoreException& err) {

							ibString strErrorMessage = err.GetErrorDescription();
							strErrorMessage.Replace(ibT("\n"), ibT(" "));

							//send attribute body
							strPropValue = strErrorMessage;
							strPropType = ibT("<error>");

							//count of attribute
							propCount = 0;
						}

						//send attribute body
						commandChannel.w_stringZ(strPropName);
						commandChannel.w_stringZ(strPropValue);
						commandChannel.w_stringZ(strPropType);

						//count of attribute   
						commandChannel.w_u32(propCount);
					}
					else {
						//send attribute body
						commandChannel.w_stringZ(strPropName);
						commandChannel.w_stringZ(ibT("<not found>"));
						commandChannel.w_stringZ(ibT("<error>"));
						//count of attribute
						commandChannel.w_u32(0);
					}
				}
				SendCommand(commandChannel.pointer(), commandChannel.size());
			});
		}
	}
	else if (commandFromClient == CommandId_RemoveExpression) {
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
		ms_debugServer->m_listExpression.erase(commandReader.r_u64());
#else 
		ms_debugServer->m_listExpression.erase(commandReader.r_u32());
#endif 
	}
	else if (commandFromClient == CommandId_EvalToolTip) {
		ibString sid;        // which stop — see CommandId_AddExpression
		commandReader.r_stringZ(sid);
		ibString strFileName, strModuleName, strExpression;
		commandReader.r_stringZ(strFileName);
		commandReader.r_stringZ(strModuleName);
		commandReader.r_stringZ(strExpression);
		{
			// 🛑⭐⭐ AND THE GATE ITSELF USED TO SWALLOW. "Always answer" was applied INSIDE
			// `if (IsDebugLooped())` and not to the gate around it, so a request arriving when the
			// runtime is not parked — or when the debug thread cannot resolve which session is
			// parked — produced nothing at all. Measured 2026-09-02: stopped in `BeforeStart`,
			// both `debug_evaluate` and the new sandbox timed out identically, and a timeout says
			// "the connection is broken" about a runtime that was answering `continue` perfectly.
			//
			// The same fix, one level up: work it out if it can be worked out, say so if it cannot,
			// and send either way. A gate that decides whether to REPLY is a gate that turns every
			// state it does not like into a broken link.
			//
			// 🛑 THE SEND USED TO SIT INSIDE `if (EvalInParkedSession(...))`, so an expression the
			// runtime could not evaluate produced NOTHING on the wire. For a person hovering in the
			// studio that is a tooltip that never appears — indistinguishable from hovering over
			// something that has no value. For a caller that WAITS for the reply it is a timeout,
			// and "could not be evaluated" arrives as "the runtime did not answer in time", which
			// points at the connection instead of at the expression (2026-09-01, stopped inside
			// Posting: `1 + 2 * 3` timed out exactly like a broken link).
			const bool parked = IsSessionParked(sid);
			bool evaluated = false;
			ibString strValue;
			if (parked) {
				RunInParkedSession(sid, [&](ibRunContext* runContext) {
					ibValue vResult;
					evaluated = ibProcUnit::Evaluate(strExpression, runContext, vResult, false);
					if (evaluated)
						strValue = vResult.GetString();
				});
			}

			ibWriterMemory commandChannel;
			commandChannel.w_u16(CommandId_EvalToolTip);
			commandChannel.w_stringZ(strFileName);
			commandChannel.w_stringZ(strModuleName);
			commandChannel.w_stringZ(strExpression);
			commandChannel.w_stringZ(evaluated
				? strValue
				: ibString(parked ? _("<cannot be evaluated here>")
				                  : _("<the runtime is not parked at a breakpoint>")));

			SendCommand(commandChannel.pointer(), commandChannel.size());
		}
	}
	// 🛑⭐⭐ THE SANDBOX. Arbitrary code, run in the stopped runtime, INSIDE A TRANSACTION THAT IS
	// ALWAYS ROLLED BACK — the point is to change nothing (Max, 2026-09-02: *"the most important
	// thing is not to change the data"*).
	//
	// ⭐ THE ROLLBACK IS NOT A PROMISE, IT IS THE ARITHMETIC OF THE TRANSACTION COUNTER. A script
	// that opens and commits its own transaction inside this one only moves the depth 1→2→1; the
	// real DoCommit fires at the outermost level and the outermost level here is a RollBack. So
	// even code that deliberately commits is undone — which is what makes this safe to point at a
	// base that belongs to somebody.
	//
	// ⚠ AND THE PERSON IS TOLD, in their own window, before it runs. Somebody watching an
	// application they are using is entitled to know that code they did not write is executing in
	// it; an assistant working silently inside somebody's session is the thing this must never be.
	else if (commandFromClient == CommandId_RunSandbox) {

		ibString sid;        // which stop — see CommandId_AddExpression
		commandReader.r_stringZ(sid);
		ibString code;
		commandReader.r_stringZ(code);

		// ⚠ ANSWERED EVEN WHEN IT CANNOT RUN — see the note on the evaluation above. A caller that
		// waits deserves a sentence, and "not parked" is a sentence it can act on; silence is one
		// it can only time out on.
		if (!IsSessionParked(sid)) {

			ibWriterMemory refused;
			refused.w_u16(CommandId_RunSandbox);
			refused.w_u8(0);
			refused.w_stringZ(ibString(_("The runtime is not parked at a breakpoint, so there is no session and "
				"no frame for the code to run in. Nothing was run and nothing was changed.")));
			refused.w_stringZ(ibEmptyString);   // …and no value, for the same reason
			refused.w_u64(0);                   // …and nothing ran, so nothing took any time

			SendCommand(refused.pointer(), refused.size());
		}
		else {

			// 🛑⭐ WRITTEN DOWN, IN THE JOURNAL AN AUDITOR READS — not told to a window. This runs on the debug
			// thread: no session is current here and no window is anybody's, so the record is where it is
			// kept, under the same source as the screen an assistant was shown (below) and every tool it
			// called (mcpServer.cpp).
			//
			// …AND WHAT IT WAS. "Code is running" without WHICH code is the alarming half and none of the
			// useful one, so the code stands in the same row.
			if (ibLogger* const logger = ibApplicationInstance::GetLogger(debugServer->GetApplicationInstance()))
				logger->Audit(ibT("assistant"), ibT("code.sandbox"), ibString::Format(ibT("%s\n%s"),
					_("An assistant is running code here in a sandbox - nothing it writes is kept."), code));

			ibString answer, json;
			bool ran = false;

			// ⭐⭐ HOW LONG IT TOOK, MEASURED WHERE IT RAN. The platform's own clock is a business
			// clock — a date, to the second, because that is what an accountant needs — so code
			// being tested cannot time itself, and timing it from the other end of a socket measures
			// the socket. Whoever EXECUTES is the only one holding both edges of the run.
			//
			// Monotonic on purpose: a wall clock can step (a correction, daylight saving) and a
			// measurement that can come back negative is worse than none.
			std::chrono::steady_clock::duration elapsed{};

			// 🛑⭐⭐ THE TRANSACTION BELONGS TO THE PARKED SESSION'S OWN CONNECTION, and taking it on
			// `db_query` was wrong twice over. A session owns ONE connection (session.h: *"session
			// has one conn"*), and that is the one the code about to run will write through;
			// `db_query` resolves to the CALLING THREAD's holder, which here is the debug thread —
			// a different connection entirely. So the rollback would have covered nothing the
			// script did, which is the failure mode this whole verb exists to prevent, and it is
			// SILENT: the experiment appears to work and the base keeps the writes.
			//
			// It also explains the hang that found it: asking the pool for a second connection to a
			// file base, while the parked worker holds the first, waits out the checkout timeout —
			// thirty seconds, exactly the length of the caller's wait (2026-09-02).
			//
			// All of it runs on the stopped thread (RunInParkedSession): `Current()` there is that session.
			RunInParkedSession(sid, [&](ibRunContext* runContext) {
				std::shared_ptr<ibDatabaseLayer> layer;

				try {
					ibSession* parked = ibSession::Current();
					if (parked != nullptr)
						layer = parked->EnsureConnection();
				}
				catch (...) {
					layer = nullptr;
				}

				if (layer == nullptr) {
					answer = _("The parked session has no open connection, so there is nothing to run the "
						"code against and no transaction to undo it with. Nothing was run.");
					return;
				}

				// ⚠ THE ROLLBACK IS OUTSIDE EVERY EXIT. A throw is the LIKELY end of a piece of code
				// somebody is testing, and a transaction left open by a failed experiment would hold
				// locks on a live base until the application closed.
				layer->BeginTransaction();

				const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();

				try {
					ibValue vResult;

					// (⛔ NOTHING IS COLLECTED HERE. What the code prints goes up the debug channel
					//  as it happens — Message hands every line to SendErrorToClient now — so it
					//  arrives at the caller BEFORE this reply does, in the order it was printed.
					//  Gathering it a second time into this answer would be the same fact on two
					//  roads, and two roads diverge.)
					ran = ibProcUnit::Evaluate(code, runContext, vResult, /*compileBlock*/ true, eval_sandbox);

					// 🛑 THE REASON IS IN THE VALUE, and it was being thrown away. A failed
					// evaluation writes the reason into the result slot rather than raising
					// (procUnit.cpp, so the watch row can show it) — so reading the result only on
					// success meant every refusal arrived as an empty answer, and "it did not
					// compile" was indistinguishable from "it ran and produced nothing"
					// (measured 2026-09-02, first live run: `2 + 2;` came back blank).
					// The compiler's own words are in it too: Evaluate writes them there and takes them off the
					// error chain (procUnit.cpp), so there is no second place to read them from (measured
					// 2026-09-02: `JSONString(42)` compiled in the studio and failed here, with nothing to say why).
					if (!ran)
						answer = vResult.GetString();

					if (ran) {
						answer = vResult.GetString();

						// ⭐⭐ AND THE VALUE ITSELF, NOT ONLY HOW IT PRINTS. A printed form is what a
						// person reads; a caller on the other end of this socket wants the thing it
						// is made of — a selection's columns, a structure's fields — and now the
						// language has a verb for exactly that (Max, 2026-09-02: *"instead of
						// Message you just output the JSON value and take it apart on your side"*).
						//
						// ⚠ FAILING TO SERIALIZE IS NOT FAILING TO RUN. Plenty of values cannot
						// travel (IsTransferable says so), and the run they came from was still a
						// success — so this is tried separately and its failure costs the JSON
						// field, nothing else.
						try {
							json = ibValueSystemFunction::JSONString(vResult);
						}
						catch (...) {
							json.Clear();
						}
					}
				}
				catch (const ibCoreException& err) {
					answer = err.GetErrorDescription();
				}
				catch (...) {
					answer = _("The code failed with something that carries no description.");
				}

				// ⚠ TAKEN BEFORE THE ROLLBACK AND AFTER EVERY EXIT FROM THE TRY, so code that FAILED
				// is timed too — how long something took before it gave up is exactly the question
				// when the thing being investigated is a timeout.
				elapsed = std::chrono::steady_clock::now() - began;

				try {
					layer->RollBack();
				}
				catch (...) {
					// A rollback that cannot run is not something the caller can act on, and saying
					// nothing about the RESULT because of it would be worse.
				}

				// (⛔ NO LOCALS ARE RE-SENT. The frame's variables travel with the stop and the
				//  watch window keeps them; the code's OWN variables live in the eval's shim frame
				//  and never appear there, so a second send would repeat what the caller has and
				//  still miss what it asked for — Max, 2026-09-02, weighing this exact addition.
				//  What the code wants seen, it prints, and that lands in the window as it runs.)
			});

			// ⭐⭐ AND HOW IT ENDED, in the same journal, not only that it started. A start recorded and then
			// silence is the worst of both: the record says something ran in their session and nothing of
			// what came of it (Max, 2026-09-02: *"show the user at least your intermediate results, so they
			// can see something is happening"*).
			if (ibLogger* const logger = ibApplicationInstance::GetLogger(debugServer->GetApplicationInstance())) {
				const ibString shown = answer.length() > 500
					? answer.Left(497) + ibT("...") : answer;

				logger->Audit(ibT("assistant"), ran ? ibT("code.sandbox.finished") : ibT("code.sandbox.stopped"), ran
					? ibString::Format(
						_("The sandbox finished and everything it wrote was rolled back. %s"), shown)
					: ibString::Format(_("The sandbox stopped: %s"), shown));
			}

			// ⚠ THE OUTCOME IS A NUMBER, NOT THE WORD "ok". A flag spelled as a string is compared as
			// a string at the other end, and a comparison by TEXT is one a rename, a translation or
			// a typo silently inverts — the wire says whether it ran, and one byte says it exactly.
			ibWriterMemory commandChannel;
			commandChannel.w_u16(CommandId_RunSandbox);
			commandChannel.w_u8(ran ? 1 : 0);
			commandChannel.w_stringZ(answer);
			commandChannel.w_stringZ(json);   // the value itself, when it could be written

			// MICROSECONDS, not milliseconds: the things worth measuring here are single queries and
			// single postings, and a millisecond field reports most of them as "0" or "1".
			commandChannel.w_u64((long long)
				std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());

			if (IsSessionParked(sid))
				SendCommand(commandChannel.pointer(), commandChannel.size());
		}
	}
	else if (commandFromClient == CommandId_SetStack) {
		ibString sid;        // which stop — see CommandId_AddExpression
		commandReader.r_stringZ(sid);
		unsigned int stackLevel = commandReader.r_u32();

		// THE FRAMES OF THE SESSION THIS IS ABOUT. Asked of the session by name rather than of whatever
		// Current() resolves to on this thread — picking a frame in one stop and evaluating in another is
		// the failure this whole road was put right for.
		auto sess = ParkedSession(sid);
		auto* puState = ibSession::PUStateOf(sess.get());
		ibRunContext* newRunContext =
			puState ? puState->GetRunContext(stackLevel) : nullptr;
		if (newRunContext) {
			// Repoint the parked session's debug run context to the
			// caller-selected stack frame, under the per-session debug mutex
			// and gated on m_debugLoop — same discipline as
			// RunInParkedSession and the DoDebugLoop leave block. Without
			// the gate a SetStack racing a force-exit / destroy resume would
			// publish a frame the worker is about to unwind, and the
			// SendExpressions eval below would dereference it (0xdd UAF).
			if (sess) {
				ibSession::ibDebugSession& dbg = sess->Debug();
				std::lock_guard<std::mutex> lock(dbg.m_mutex);
				if (dbg.m_debugLoop.load(std::memory_order_acquire))
					dbg.m_runContext = newRunContext;
			}
			// …and the watch and the locals worked out again in it, by the stopped thread.
			RunInParkedSession(sid, [](ibRunContext* runContext) {
				ms_debugServer->SendExpressions(runContext);
				ms_debugServer->SendLocalVariables(runContext);
			});
		}
	}
	else if (commandFromClient == CommandId_EvalAutocomplete) {

		ibString sid;        // which stop — see CommandId_AddExpression
		commandReader.r_stringZ(sid);

		ibString strFileName, strModuleName, strExpression, strKeyWord;

		commandReader.r_stringZ(strFileName);
		commandReader.r_stringZ(strModuleName);
		commandReader.r_stringZ(strExpression);
		commandReader.r_stringZ(strKeyWord);

		std::int32_t currPos = commandReader.r_s32();
		if (IsSessionParked(sid)) {
			// Worked out and read on the stopped thread — see RunInParkedSession.
			RunInParkedSession(sid, [&](ibRunContext* runContext) {
				ibValue vResult;
				if (!ibProcUnit::Evaluate(strExpression, runContext, vResult, false))
					return;

				ibWriterMemory commandChannel;
				commandChannel.w_u16(CommandId_EvalAutocomplete);
				commandChannel.w_stringZ(strFileName);
				commandChannel.w_stringZ(strModuleName);
				commandChannel.w_stringZ(strExpression);
				commandChannel.w_stringZ(strKeyWord);
				commandChannel.w_s32(currPos);

				commandChannel.w_u32(vResult.GetNProps());
				//send varables 
				for (long i = 0; i < vResult.GetNProps(); i++) {
					const ibString& strAttributeName = vResult.GetPropName(i);
					commandChannel.w_stringZ(strAttributeName);
				}

				long nMethodsVisible = 0;
				for (long i = 0; i < vResult.GetNMethods(); i++) {
					if (!vResult.IsMethodScoped(i)) ++nMethodsVisible;
				}
				commandChannel.w_u32((unsigned int)nMethodsVisible);
				//send functions
				for (long i = 0; i < vResult.GetNMethods(); i++) {
					if (vResult.IsMethodScoped(i)) continue;
					const ibString& strMethodName = vResult.GetMethodName(i);
					const ibString& strMethodDescription = vResult.GetMethodHelper(i);
					//send attribute body
					commandChannel.w_stringZ(strMethodName);
					commandChannel.w_stringZ(strMethodDescription);
					commandChannel.w_u8(vResult.HasRetVal(i));
				}

				SendCommand(commandChannel.pointer(), commandChannel.size());
			});
		}
	}
	else if (commandFromClient == CommandId_Continue) {
		ibString sid; commandReader.r_stringZ(sid);
		ms_debugServer->m_bDebugStopLine = false;
		ms_debugServer->WakeDebugSession(sid);
	}
	else if (commandFromClient == CommandId_StepInto) {
		ibString sid; commandReader.r_stringZ(sid);
		if (IsSessionParked(sid)) {
			ms_debugServer->m_bDebugStopLine = true;
			ms_debugServer->WakeDebugSession(sid);
		}
	}
	else if (commandFromClient == CommandId_StepOver) {
		ibString sid; commandReader.r_stringZ(sid);
		if (IsSessionParked(sid)) {
			// HOW DEEP THAT SESSION STANDS — the step runs until it is back at this depth, so the depth
			// has to be the named session's own. See ParkedSession.
			auto* puState = ibSession::PUStateOf(ParkedSession(sid).get());
			ms_debugServer->m_numCurrentNumberStopContext = puState ? puState->GetCountRunContext() : 0;
			ms_debugServer->WakeDebugSession(sid);
		}
	}
	// STEP OUT IS STEP OVER ONE FRAME UP. Step over stops at the first line whose frame is no deeper than
	// this one (EnterDebugger, "step through"); asking for one frame less stops at the first line back in
	// the caller. From the outermost frame there is no caller: 0 turns the step off and it runs on as
	// Continue does, to the next breakpoint.
	else if (commandFromClient == CommandId_StepOut) {
		ibString sid; commandReader.r_stringZ(sid);
		if (IsSessionParked(sid)) {
			auto* puState = ibSession::PUStateOf(ParkedSession(sid).get());   // that session's depth — see StepOver
			const unsigned int depth = puState ? puState->GetCountRunContext() : 0;
			ms_debugServer->m_numCurrentNumberStopContext = depth > 1 ? depth - 1 : 0;
			ms_debugServer->WakeDebugSession(sid);
		}
	}
	// ⭐⭐ "SHOW ME WHAT YOU ARE SEEING." The one command here that does not speak to a PARKED
	// runtime: it asks a window to draw itself, which a running application can do at any moment —
	// and that is the point, since the person is looking at the wrong list right now, not at a stop.
	//
	// 🛑 THE ANSWER IS THEIR DECISION. CaptureWindow asks the person, showing them the reason this
	// carries, and a refusal comes back as zero bytes — which the caller reports as a refusal, not
	// as a failure. Nothing on this side may photograph somebody's screen by deciding to.
	else if (commandFromClient == CommandId_Screenshot) {

		ibString reason, area, format;
		commandReader.r_stringZ(reason);
		commandReader.r_stringZ(area);
		commandReader.r_stringZ(format);

		ibMemoryBuffer png;
		ibString focus;
		bool asked = false;   // …and only a person who was asked has an answer to write down

		// 🛑⭐⭐ NOT WHILE THE RUNTIME IS PARKED, and this is the whole nature of the thing. Every other
		// command here NEEDS the stop: the stack, the locals and the sandbox exist only because
		// execution is standing still. A picture is the opposite — a window paints itself on the main
		// thread, and while that thread sits in the debug loop there is nobody to paint it. The
		// request would simply wait out its deadline and answer "no reply", which reads as a broken
		// connection rather than as the plain fact it is (measured 2026-09-04: sixty seconds of
		// nothing, with both processes alive and well).
		//
		// So it is refused HERE, immediately, with the reason and the way out. Continue the run and
		// ask again — the window will be drawing by then.
		if (ms_debugServer->IsDebugLooped()) {
			focus = _("The application is stopped at a breakpoint, so its window is not being drawn - "
				"nothing can be captured until it runs on. Continue it and ask again.");
		}
		// 🛑⭐⭐ ON THE APPLICATION'S OWN THREAD, NEVER ON THIS ONE. This runs on the debug socket
		// thread, and a window may only be drawn by the thread that owns it — touching it from here
		// HANGS WHERE IT DOES NOT CRASH, which is exactly what it did: both processes alive, both
		// answering, and the request sitting out its full minute (measured 2026-09-04, twice).
		//
		// The same rule the sandbox already keeps two branches up for its `tell`, and the same door:
		// the session's worker pool, which on the desktop IS wxTheApp::CallAfter and runs the task
		// inline when the caller is already on the main thread.
		else if (const std::shared_ptr<ibSession> session = DebuggedSession(focus)) {

			const ibSessionScope actingFor(session.get());
			const auto capture = [&]() {
				if (auto* frame = ibSession::CurrentFrame()) {
					asked = true;
					frame->CaptureWindow(reason, area, format, png, focus);
				}
			};

			if (ibWorkerPool* const pool = session->GetWorkerPool()) {
				try {
					// Waits for it: the answer has to be in hand before the reply is written, and the
					// far end is already waiting on us.
					pool->Execute(session.get(), capture);
				}
				catch (...) {
					focus = _("The window could not be captured.");
				}
			}
			else {
				capture();   // no pool — a host that runs everything on one thread anyway
			}
		}

		// 🛑⭐⭐ WRITTEN DOWN, ALWAYS, AND ON BOTH ANSWERS. A picture of somebody's screen is a picture
		// of their business — customers, sums, whoever they were paying — so consent alone is not
		// enough: there has to be a RECORD of what was permitted, why, and whether it happened. That
		// is what makes this auditable rather than merely polite (Max, 2026-09-04: *"my consent, an
		// entry in the journal, and only then you work with it — you cannot photograph business
		// processes uncontrollably"*).
		//
		// It goes to the ACCOUNTANT'S journal, not the engine's: this is not a technical event, it
		// is something that was done with a person's data, and that is exactly the surface an
		// auditor reads.
		//
		// ⚠ …OF A PERSON WHO WAS ASKED. A refusal made here — a stop, nobody to act for, no window — asked nobody, and
		// was written down as "DECLINED" all the same (2026-12-04).
		if (ibLogger* const logger = ibApplicationInstance::GetLogger(debugServer->GetApplicationInstance()); asked && logger != nullptr) {

			const bool taken = png.GetDataLen() > 0;

			// ⚠ TWO SENTENCES, NOT ONE WITH A HOLE IN IT. The two outcomes carry different facts —
			// a size only exists for one of them — and a single format string reused for both is
			// how an argument ends up read as the wrong type.
			const ibString said = taken
				? ibString::Format(
					_("The user allowed a picture of their window to be sent to the assistant "
					  "(%u bytes). Reason given: %s"), (unsigned)png.GetDataLen(), reason)
				: ibString::Format(
					_("The user was asked for a picture of their window and DECLINED. Nothing was "
					  "captured. Reason given: %s"), reason);

			logger->Audit(ibT("assistant"),
				taken ? ibT("screen.captured") : ibT("screen.refused"), said);
		}

		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_Screenshot);
		commandChannel.w_stringZ(focus);   // …and what they were pointing at, which is half the answer
		commandChannel.w_u32((unsigned int)png.GetDataLen());
		if (png.GetDataLen() > 0)
			commandChannel.w(png.GetData(), (std::uint32_t)png.GetDataLen());

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
	// ⭐⭐ PUTTING DATA IN — the second command here that does not need a stop, and for the same kind
	// of reason the picture does not: what is asked for is a BACKGROUND JOB, and a running
	// application can start one at any moment. It does not borrow the parked frame, so it does not
	// need one to exist.
	//
	// ⭐ WHY IT ARRIVES OVER THIS SOCKET AT ALL: the MCP server lives in the studio, and a studio
	// builds no runtime for any session (ibSession::EnsureRoot returns early on StudioMode). The
	// runtime is here. Everything the work itself needs is in ibJobRunByteCode; this marshals.
	//
	// ⚠ ONE REPLY SHAPE FOR ALL THREE, because all three answer with the state of one run — a caller
	// that has just started one and a caller checking on one an hour later are asking the same
	// question. The leading byte says whether the request was accepted; the rest is the state.
	else if (commandFromClient == CommandId_JobStart ||
	         commandFromClient == CommandId_JobStatus ||
	         commandFromClient == CommandId_JobCancel) {

		ibJobRunByteCodeState state;

		if (commandFromClient == CommandId_JobStart) {
			// ⭐⭐ THE CODE ARRIVES AS TEXT and is compiled HERE, against this application's own
			// application. It was built the other way first — compiled in the studio and sent
			// as bytecode, which worked — but that made four standing promises that two processes
			// agree (format version, dependency guids, parent, slot numbering), and the day the
			// compiler numbers something differently, sent bytecode points at the wrong thing
			// silently. Compiling where it runs retires all four.
			ibJobRunRequest request;
			request.Read(commandReader);
			// …AS THE PERSON IT IS SENT TO: the run takes the user of the session that starts it (DebuggedSession).
			ibString refusal;
			if (const std::shared_ptr<ibSession> session = DebuggedSession(refusal)) {
				const ibSessionScope actingFor(session.get());
				state.m_accepted = ibJobRunByteCode::Start(request, state);
			}
			else {
				state.m_refusal = refusal;
			}
		}
		else {
			ibString token;
			commandReader.r_stringZ(token);
			state.m_accepted = commandFromClient == CommandId_JobStatus
				? ibJobRunByteCode::Status(token, state)
				: ibJobRunByteCode::Cancel(token, state);
		}

		// ⚠ ANSWERED EVEN WHEN IT CANNOT RUN — the same rule the sandbox states one branch up. A
		// caller that waits deserves a sentence it can act on; silence is one it can only time out
		// on, and a timeout says nothing about why.
		ibWriterMemory commandChannel;
		commandChannel.w_u16(commandFromClient);
		state.Write(commandChannel);

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
	// ⭐⭐ READING A REPORT HERE, because this is where data may be touched. What arrives is a SCHEMA
	// — resolved in the studio, or assembled by the caller out of nothing — plus the settings
	// section and the parameters. Nothing is looked up on this side; ibComposeRunSchema builds a composer
	// out of what came and runs it, on a rented connection — and on the session's own thread (below), so the
	// session's other work waits for the read, as it waits for any work of its.
	else if (commandFromClient == CommandId_Compose) {

		const std::uint32_t given = commandReader.r_u32();

		ibDataNode request;
		if (given > 0) {
			// ⚠ THE NODE TRAVELS IN THE INTERNAL BINARY FORMAT, not as JSON. A report's whole point
			// here is EXACT figures, and a decimal that goes out through a double comes back as
			// nearly itself — which is the one failure this pair of tools must not have.
			ibMemoryBuffer blob;
			blob.SetBufSize(given);
			commandReader.r(blob.GetWriteBuf(given), given);
			blob.SetDataLen(given);

			ibReaderMemory nodeReader(blob);
			ibBinaryProvider().Read(nodeReader, request);
		}

		// …FOR THE SESSION IT IS READ FOR (DebuggedSession): its root works out a computed parameter, and the read
		// rents its policy.
		//
		// 🛑⭐⭐ ON THAT SESSION'S OWN THREAD, NEVER ON THIS ONE, and waited for: the answer has to be in hand before
		// the reply is written. A session is worked by one thread at a time, and what it holds has no lock of its
		// own: the read takes every reference the session has not read yet (ibReferenceRegistry::Unread), and acting
		// for it from here took them from under its own thread while that thread was still making them — a
		// reference freed in the middle of the read, 0xdddddde1 (2026-12-07: a report asked of an application
		// drawing its start page).
		//
		// Which door, the session's state says. STOPPED at a breakpoint, it takes the debugger's work between two
		// waits, as an evaluation is taken (RunInParkedSession); RUNNING, its pool runs it there, as the picture is
		// taken above (Execute).
		ibDataNode result;
		ibString   refusal;
		bool       answered = false;
		if (const std::shared_ptr<ibSession> session = DebuggedSession(refusal)) {

			const ibSessionScope actingFor(session.get());
			const auto compose = [&]() {
				answered = ibComposeRunSchema::Run(request, result, refusal);
			};

			try {
				if (IsSessionParked(session->GetId())) {
					if (!RunInParkedSession(session->GetId(), [&](ibRunContext*) { compose(); }))
						refusal = _("The application left its stop before the report was read. Ask again.");
				}
				else if (ibWorkerPool* const pool = session->GetWorkerPool()) {
					pool->Execute(session.get(), compose);
				}
				else {
					compose();   // no pool — a host that runs everything on one thread anyway
				}
			}
			catch (const ibCoreException& err) {
				refusal = err.GetErrorDescription();
			}
		}

		ibWriterMemory payload;
		if (answered)
			ibBinaryProvider().Write(result, payload);

		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_Compose);
		commandChannel.w_u8(answered ? 1 : 0);
		commandChannel.w_stringZ(refusal);
		commandChannel.w_u32((unsigned int)payload.size());
		if (payload.size() > 0)
			commandChannel.w(payload.pointer(), (std::uint32_t)payload.size());

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
	// THE PERSON'S MEASUREMENT, of every session: one at a time — a second start finds it running and leaves it be.
	else if (commandFromClient == CommandId_ProfileStart) {
		if (ms_debugServer->m_profile == nullptr)
			ms_debugServer->m_profile = ms_profileMaker != nullptr ? ms_profileMaker() : std::make_unique<ibRuntimeProfiler>();
	}
	else if (commandFromClient == CommandId_ProfileStop) {

		const bool measured = ms_debugServer->m_profile != nullptr;
		ibProfileData profile;
		if (measured) {
			profile = ms_debugServer->m_profile->GetProfile();
			ms_debugServer->m_profile.reset();
		}

		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_ProfileStop);
		commandChannel.w_u8(measured ? 1 : 0);
		profile.Write(commandChannel);

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
	else if (commandFromClient == CommandId_Pause) {
		ibString sid; commandReader.r_stringZ(sid);
		// Soft pause: m_bDebugStopLine fires DoDebugLoop at the next
		// opcode-with-line, letting the user inspect.
		ms_debugServer->m_bDebugStopLine = true;
		// Hard escape hatch: if the script is in a tight loop without
		// line markers or in a native blocking call, the soft path
		// never fires. ibSession::Cancel makes the interpreter throw
		// ibBackendInterruptException at the next opcode (any kind) and
		// the script unwinds. Trade-off: on a normally-running script
		// Cancel fires before EnterDebugger, so this turns Pause into
		// abort rather than pause-and-inspect. Acceptable for now — users
		// should set breakpoints for inspection; Pause is the "I gave up,
		// stop it" button.
		if (auto* reg = ibApplicationInstance::GetSessionRegistry(debugServer->GetApplicationInstance())) {
			// Find() now resolves via the live m_own map (see
			// WakeDebugSession). Fall back to the parked session (front of
			// the debug queue) so a sid drift still cancels the right
			// worker instead of silently dropping the hard-abort.
			ibSessionWatch target = reg->Find(sid);
			if (!target) target = reg->GetActiveDebugTarget();
			if (auto sess = target.Share())
				sess->Cancel();
		}
	}
	else if (commandFromClient == CommandId_Detach) {

		ms_debugServer->m_bUseDebug = false;
		ms_debugServer->m_profile.reset();   // nobody is left to take it
		ms_debugServer->WakeAllDebugSessions();

		ibDebuggerServerConnection::Disconnect();

		// …and a process that lives for the debugger goes when it is let go (CommandId_Destroy says why).
		ibStopProcess();
	}
	else if (commandFromClient == CommandId_Destroy) {

		// THE SESSION TO TAKE DOWN — the one the debugger's other commands act for (DebuggedSession), asked BEFORE the
		// stops are woken: out of its loop, a parked session is no longer the stopped one. Nothing stopped, this thread's
		// Current() answers nobody in a workspace since it stopped being the process's own (2026-10-31), and the program
		// ran on with only the debugger let go of (2026-12-08). Several people are not guessed between.
		ibString refusal;
		const std::shared_ptr<ibSession> target = DebuggedSession(refusal);

		// (A desktop's stopped in its start, whom the sweep below does not reach, leaves its loop on the flag — see
		// DoDebugLoop.)
		ms_debugServer->m_bUseDebug = false;
		ms_debugServer->WakeAllDebugSessions();

		ibDebuggerServerConnection::Disconnect();

		// Force-exit the parked session: the forced close breaks the parked
		// script out of its loop and takes the window down with it — desktop
		// closes its main frame, a web tab kicks itself, a thin client is
		// told to go (ibClientSession::OnClose → Exit).
		if (target != nullptr)
			target->Close(true);
		else
			ibJournalWarning(ibT("debugger"), ibT("stop the program: %s"), refusal);

		// ⭐ DESTROY IS THE SESSION'S — and a process that lives for the debugger goes with it (Max, 2026-10-30: "a web
		// server held from the studio goes; one started by itself, naturally, does not"). A studio's web server closed
		// the one session above and went on serving: `app_run restart` said it had ended it, and the process stood there
		// holding the base and the libraries, re-attached by the next debugger.
		ibStopProcess();
	}
	else if (commandFromClient == CommandId_DeleteAllBreakpoints) {
		ms_debugServer->ClearCollectionBreakpoint();
	}
}

void ibDebuggerServer::ibDebuggerServerConnection::SendCommand(void* pointer, unsigned int length)
{
	// Multiple web sessions can emit on the wire concurrently (e.g. parallel breakpoint hits or LeaveLoop emissions
	// when several tabs are F5'd at once). Each command is one message, queued whole — and the lock is held while it
	// is, so the commands leave in the order the journal prints them.
	std::lock_guard<std::mutex> lk(m_socketMutex);

	// 🔎 WHAT THIS END PUT ON THE WIRE. Printed under the mutex, so the lines come out in the order the
	// bytes did — which is the point: a step into a nested call makes several senders (the parked script's
	// frames, the stack, the locals, the watches) emit one after another, and until now nothing said how
	// many, how big, or in what order. Which thread each was is the journal's own column.
	ibJournalIf {
		const std::uint16_t command = length >= sizeof(std::uint16_t) ? *static_cast<const std::uint16_t*>(pointer) : 0;
		ibJournalInfo(ibT("debugger.wire"),
			ibT("debug server -> command %d of %u bytes (socket %s)"),
			static_cast<int>(command), length,
			m_socket != nullptr ? ibT("held") : ibT("gone - the command is dropped"));
	}

	if (m_socket == nullptr)
		return;

#if _USE_NET_COMPRESSOR == 1
	BYTE* dest = nullptr; unsigned int dest_sz = 0;
	_compressLZ(&dest, &dest_sz, pointer, length);
	m_socket->Send(dest, dest_sz);
	free(dest);
#else
	m_socket->Send(pointer, length);
#endif
}
