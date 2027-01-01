////////////////////////////////////////////////////////////////////////////
//	Description : RUNNING SENT CODE - the application-side half. See
//	              jobRunByteCode.h for why it lives here and not in the tool.
////////////////////////////////////////////////////////////////////////////

#include "backend/job/jobRunByteCode.h"

#include "backend/appData.h"
#include "backend/job/jobManager.h"
#include "backend/session/session.h"
#include "backend/compiler/procUnit.h"
#include "backend/moduleManager/moduleManager.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/backend_exception.h"
#include "backend/session/sessionException.h"   // ibBackendSessionException — no connection to write through
#include "backend/logger/logger.h"          // the journal the warning is written to before the run moves
#include "backend/compiler/compileCode.h"   // the code is COMPILED here, against this application
#include "backend/compiler/compileModule.h" // ...parented to the root, which is what it must see
#include "backend/moduleInfo.h"             // GetByteCode - which is how the root is asked for
#include "core/stringUtils.h"            // IsSameAs - how this tree compares a NAME
#include "core/memory/memoryStream.h"          // ibWriterMemory / ibReaderMemory - the wire format below
#include "core/diagnostics/crashGuard.h"       // ibCrashGuard::CurrentPidPortable - the process doing the run
#include "backend/debugger/runtimeProfiler.h"  // ...measured when asked

#include <optional>

namespace {

// ⭐⭐ THE RUNS THIS PROCESS STARTED, KEYED BY THEIR SESSION. A background run is a handle and the
// caller is on the other side of a socket, so something has to cross the wire and name it — and that
// something is the id the run ALREADY HAS: sys_session.session, the row a person sees in Active
// Users and the column every journal line is stamped with.
//
// 🛑 IT USED TO MINT A TOKEN OF ITS OWN ("fill1", "fill2"), so one run had TWO names: ours and the
// platform's. Two names for one thing is two things to keep in step, and the second one bought
// nothing — the session id is what journal_read filters by and what a person can stop a run by, so
// a caller holding only a token had to be handed the session anyway (Max, 2026-09-06: *"it returns
// you the id of the background job that started, and you track it"* — one id).
//
// ⚠ THE NAME OUTLIVES THE SESSION: the run takes it when its session is made (ibBackgroundRun::Guid). A
// finished run has let its session go, so `SessionGuid()` would answer nothing and status-after-completion
// would break; the name stays as long as the run is held.
//
// ⚠ THE RUNS ARE THE MANAGER'S, not kept here and not at the tool: ibJobManager holds every run it started,
// the active ones and the last ones that ended (ibJobManager::GetBackgroundJobs). A studio that reconnects, or a second
// assistant on the same application, can still ask after a run somebody else started; one that dropped out
// of the manager's list answers as unknown, as one that never existed does.
//
// ⚠ WHICH MANAGER — the base's this thread works for (GetJobManager asks the calling thread's base). A command
// over the debugger's wire is handled for the base the debugger server belongs to (EntryClient's scope), so
// code_status / code_cancel ask the application's manager, the one that started the run.
std::shared_ptr<ibBackgroundRun> Recall(const ibString& session)
{
	ibGuid guid;
	ibJobManager* const jobs = ibApplicationInstance::GetJobManager();
	if (jobs == nullptr || !ibGuid::parse(session, guid))
		return nullptr;
	return jobs->FindBackgroundJob(guid);
}

// What a run has to say about itself, in one shape, so all three requests answer alike.
//
// ⚠ THE SESSION IS THE RUN'S NAME, not asked of its live session: a finished run has let its session
// go and would answer nothing, and "the run you asked about has no name" is not a true sentence.
void Describe(const ibBackgroundRun& run, const ibString& session, ibJobRunByteCodeState& state)
{
	state.m_session  = session;
	state.m_known    = true;
	state.m_complete = run.IsComplete();
	state.m_pid      = ibCrashGuard::CurrentPidPortable();
	state.m_milliseconds = (state.m_complete ? run.End() : ibDateTime::Now()) - run.Begin();
	// ⭐ THE SAME LINE THE PERSON READS. A run says where it has got to in ONE place - its activity,
	// which is also written to sys_session.currentActivity and shows in Active Users. So what a
	// caller reads and what they see cannot drift apart, because there is nothing to drift from.
	state.m_activity = run.Activity();
	for (const ibBackgroundRun::ibSaid& said : run.Said())
		state.m_output.push_back({ said.m_text, (int)said.m_status });
	if (run.IsComplete()) {
		state.m_error = run.Error();
		if (state.m_error.IsEmpty())
			state.m_result = run.Result().GetString();
		if (const std::shared_ptr<const ibProfileData> profile = run.Profile())
			state.m_profile = *profile;
	}
}

}   // namespace

// ⭐⭐ THE TWO SHAPES WRITE AND READ THEMSELVES, and the writer sits directly above its reader. What
// was here before was a sequence of `w_stringZ` calls in debugServer.cpp and a matching sequence of
// `r_stringZ` calls in debugClient.cpp, two thousand lines apart in different files, kept in step by
// nothing but whoever edited them last remembering to edit both. Adding one field meant four
// hand-matched edits, and getting the ORDER wrong there does not fail to compile: every field is a
// string, so the run's error would simply arrive in the activity line instead.
void ibJobRunRequest::Write(ibWriterMemory& to) const
{
	to.w_stringZ(m_text);
	to.w_stringZ(m_said);
	to.w_stringZ(m_understood);
	to.w_u8(m_commit ? 1 : 0);
	to.w_u8(m_profile ? 1 : 0);
}

void ibJobRunRequest::Read(const ibReaderMemory& from)
{
	from.r_stringZ(m_text);
	from.r_stringZ(m_said);
	from.r_stringZ(m_understood);
	m_commit  = from.r_u8() != 0;
	m_profile = from.r_u8() != 0;
}

void ibJobRunByteCodeState::Write(ibWriterMemory& to) const
{
	to.w_u8(m_accepted ? 1 : 0);
	to.w_stringZ(m_refusal);
	to.w_stringZ(m_session);
	to.w_stringZ(m_activity);
	to.w_stringZ(m_error);
	to.w_stringZ(m_result);
	to.w_u8(m_complete ? 1 : 0);
	to.w_u8(m_known ? 1 : 0);
	to.w_u32(m_pid);
	to.w_s64(m_milliseconds);
	to.w_u32((std::uint32_t)m_output.size());
	for (const ibLine& line : m_output) {
		to.w_stringZ(line.m_text);
		to.w_u8((std::uint8_t)line.m_status);
	}
	to.w_u8(m_profile ? 1 : 0);
	if (m_profile)
		m_profile->Write(to);
}

void ibJobRunByteCodeState::Read(const ibReaderMemory& from)
{
	m_accepted = from.r_u8() != 0;
	from.r_stringZ(m_refusal);
	from.r_stringZ(m_session);
	from.r_stringZ(m_activity);
	from.r_stringZ(m_error);
	from.r_stringZ(m_result);
	m_complete = from.r_u8() != 0;
	m_known    = from.r_u8() != 0;
	m_pid      = from.r_u32();
	m_milliseconds = from.r_s64();
	m_output.resize(from.r_u32());
	for (ibLine& line : m_output) {
		from.r_stringZ(line.m_text);
		line.m_status = from.r_u8();
	}
	m_profile.reset();
	if (from.r_u8() != 0)
		m_profile.emplace().Read(from);
}

bool ibJobRunByteCode::Start(const ibJobRunRequest& request, ibJobRunByteCodeState& state)
{
	state = ibJobRunByteCodeState();

	if (request.m_text.Strip(ibString::both).IsEmpty()) {
		state.m_refusal = _("Running code: nothing to run - no code came with the request");
		return false;
	}

	// ⚠ THE SAME WALL THE TOOL CHECKS FOR, CHECKED AGAIN WHERE IT IS TRUE. The tool refuses in a
	// studio because it knows it is one; this end refuses because a request may arrive over the
	// wire from anywhere, and a guard that only exists at the caller is a guard the next caller
	// misses.
	if (appData != nullptr && appData->StudioMode()) {
		state.m_refusal = _("Running code: a studio builds no runtime, so there is nothing here to "
			"run application code in");
		return false;
	}

	// The testing application keeps nothing, whoever asks.
	if (const ibSession* const asking = ibSession::Current(); request.m_commit && asking != nullptr
		&& asking->GetKind() == ibSessionKind::Testing) {
		state.m_refusal = _("Running code: this is the testing application, and nothing written in it is kept - send it as a trial");
		return false;
	}

	ibJobManager* const jobs = ibApplicationInstance::GetJobManager();
	if (jobs == nullptr) {
		state.m_refusal = _("Running code: the application is not running");
		return false;
	}

	// ⭐⭐ THE WHOLE RUN IN ONE TRANSACTION, undone unless it was meant to be kept. That is the two
	// stages, and the difference between them is this one branch - the code is the same, so the
	// first stage is a rehearsal of exactly the second rather than a model of it.
	//
	// ⚠ Batching belongs nowhere: a run that committed as it went could not be thrown away, which
	// is what stage one is for. The price is that a long run holds its locks for its length, so a
	// large load is split across CALLS.
	//
	// ⚠ COPIED OUT OF THE REQUEST, not captured by reference: the job outlives this call by
	// definition — Start answers as soon as the run is accepted, and the run is still going.
	const ibString text = request.m_text;
	const bool     commit = request.m_commit;
	const bool     profile = request.m_profile;

	auto body = [text, commit, profile](ibSession* session) -> ibValue
	{
		std::shared_ptr<ibDatabaseLayer> layer = session != nullptr ? session->EnsureConnection() : nullptr;
		if (!layer)
			ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection, _("Running code: the session has no connection to write through"));

		ibValueModuleManagerRuntimeApplication* const mm = session->GetManagerModule();
		std::shared_ptr<ibProcUnit> unit = mm != nullptr ? mm->GetProcUnit() : nullptr;
		if (!unit)
			ibBackendException::Error(_("Running code: the session has no runtime"));

		// ⭐⭐ COMPILED HERE, PARENTED ON THIS APPLICATION'S OWN ROOT. That parent is the whole of
		// what makes the code able to do anything: `Catalogs`, `Documents`, the metatype collections,
		// every shared module and the platform's own global functions are names on the root, and a
		// compile without it produces a program that resolves nothing. Same recipe as the syntax
		// check uses in the studio (`ibCheckScript`, compiler/scriptCheck.cpp).
		//
		// 🛑 AND THE CODE ARRIVES AS TEXT, not as bytecode, which is the whole reason this compile is
		// here. Sending compiled bytecode WORKS — it was built that way first and measured running,
		// 2026-09-06 — but it makes four separate promises that two processes agree: the AOT format
		// version, the dependency guids, the re-attached parent, the slot numbering. The day the
		// compiler numbers something differently, sent bytecode points at the wrong thing and says
		// nothing about it. Compiling where it will RUN retires all four (Max: *"bytecode can
		// diverge… this way it is guaranteed to pull exactly what is needed"*).
		const ibByteCodeConstPtr root = mm->GetByteCode();
		if (root == nullptr)
			ibBackendException::Error(
				_("Running code: this session has no root module to compile against"));

		// 🛑⭐⭐ THE ROOT UNIT HAS TO BE RUNNING THE ROOT BYTECODE, or the pair below cannot match.
		// A BACKGROUND SESSION DOES NOT RUN ITS MAIN MODULE — it gets a runtime, but nothing has
		// executed on the root ProcUnit, so its `m_pByteCode` is null. `Execute` then compares our
		// program's parent (the root bytecode) against the parent unit's (nothing), decides they
		// disagree, and — before this was fixed one file over — died dereferencing the null while
		// composing the complaint. MEASURED 2026-09-06 from a crash dump: the application went down
		// on `var x = 1 + 1;`, which is as far from the code's own fault as it gets.
		//
		// ⚠ delta FALSE — REGISTER, DO NOT RUN. The root's top level is declarations; running its
		// body here would execute the application's start-up code inside somebody's background
		// job. That is exactly what a shared module's unit does for the same reason
		// (moduleManager.cpp).
		if (unit->GetByteCode() != root) {
			if (!root->m_bCompile)
				ibBackendException::Error(
					_("Running code: this application's root module is not compiled, so there is "
					  "nothing for the code to resolve names against"));
			mm->Execute(/*delta*/ false);
		}

		// ⚠ PARENTED BEFORE THE COMPILE, because that is what resolves the names.
		ibCompileCode compiler(ibT("JobCode"), ibT("JobCode"));
		compiler.SetParent(root);
		if (!compiler.Compile(text))
			ibBackendCompileException::Error(
				_("Running code: it did not compile here. The running application is not the one it was "
				  "written against."));

		ibValue answer;
		// Not to be kept, it runs in a sandbox: it all happens, none of it is kept, and what would stay — a letter, a request — is refused.
		std::optional<ibSandboxScope> tried;
		if (!commit)
			tried.emplace(session);
		layer->BeginTransaction();
		try {
			// 🛑⭐⭐ THE FRAME HAS TO BE PARENTED THE SAME WAY THE CODE IS. `ibProcUnit::Execute`
			// checks the PAIR before it runs anything: a bytecode with a parent must run on a unit
			// with a parent, and the two parents must be each other's ("check the conformity of
			// modules (compiled and running)", procUnit.cpp). Running this on the session's ROOT unit
			// — which is what the first version did — fails that check as #2: the code has a parent,
			// the unit has none. MEASURED 2026-09-06, and it is the good kind of failure: the engine
			// refused a mismatched pair instead of running one.
			//
			// ⭐ SO THE RUN GETS A UNIT OF ITS OWN, parented on the root — exactly the shape a shared
			// module's unit has (`SetParent(moduleManager)` in its ctor, moduleManagerUnit.cpp). It
			// is a local: the program runs once and the frame goes with it.
			const std::shared_ptr<ibProcUnit> runner = std::make_shared<ibProcUnit>();
			runner->SetParent(unit.get());

			// ⚠ delta TRUE — the module BODY is what runs. A shared module's top level is only
			// declarations and is registered without running; this is the opposite kind of code, a
			// body written to be executed once.
			// ⭐ MEASURED WHEN ASKED (code_run {profile}): the run's own session, for as long as its code runs. What
			// was measured is kept on the run as it ends, finished or failed — where it failed is part of the time.
			std::optional<ibRuntimeProfiler> measured;
			if (profile)
				measured.emplace(ibSession::PUStateOf(session));
			const auto keep = [&measured]() {
				if (!measured)
					return;
				if (ibBackgroundRun* const run = ibBackgroundRun::Current())
					run->Profile(std::make_shared<const ibProfileData>(measured->GetProfile()));
			};
			try {
				runner->Execute(compiler.m_cByteCode, answer, /*delta*/ true);
			}
			catch (...) {
				keep();
				throw;
			}
			keep();

			// ⭐⭐ AND WHAT IT CAME OUT WITH — the variable called `Result`, which is the word the
			// sandbox already uses for exactly this ("the last value, or `Result`, comes back as the
			// answer", mcpToolDebug.cpp). Not a new convention: the same one, arriving at the other
			// road that runs somebody's statements.
			//
			// 🛑 A MODULE BODY YIELDS NOTHING, AND `Return` IS REFUSED IN ONE — "Operator Return
			// cannot be used outside the procedure or function", which is correct and is not a way
			// out. So the whole plumbing for a result stood built and always empty: `m_result` on the
			// state, a field on the wire, a `result` key in the answer, `run.Result()` behind them —
			// and nothing ever put a value in. Measured 2026-09-07: every question that needed CODE
			// rather than a query was asked by writing journal lines and reading them back, three
			// calls and a hand-parse, because a run had no answer to give.
			//
			// ⚠ ASKED OF THE FRAME THAT JUST RAN, by SLOT — and the slot is looked up here rather
			// than through `GetPropVal(name)`, because that one answers only for EXPORT variables
			// (`FindProp` skips every other kind, correctly: an export is a property of the module's
			// value and a local is not). `Result = 42;` declares a LOCAL, which is exactly what
			// somebody writing a few statements writes, so asking by name found nothing and the run
			// came back empty anyway (measured 2026-09-07, first try).
			//
			// ⚠ LOCAL AND EXPORT, AND NOTHING ELSE: an External / Context / ContextProp entry's
			// `m_slotIndex` is not a frame slot at all — reading the frame at that index would
			// answer with whatever happens to live there.
			//
			// Absent is not a failure: a run that writes documents has nothing to return and says
			// so by leaving the key out.
			for (const auto& declared : compiler.m_cByteCode->m_listVar) {

				if (!declared.IsLocal() && !declared.IsExport())
					continue;

				if (!stringUtils::IsSameAs(ibT("Result"), declared.m_strRealName))
					continue;

				ibValue produced;
				if (runner->GetPropVal((long)declared, produced))
					answer = produced;
				break;
			}

			// ⭐ THE END OF THE TRANSACTION IS INSIDE THE TRY. A Commit that cannot keep the work — a write
			// inside the run failed and its error was caught, or the driver refused — THROWS and leaves
			// the transaction open (ibDatabaseLayer::Commit), and the rollback below is ours to take.
			// Outside the try it was a rollback nobody took, and a run that had kept nothing came back
			// "complete" (2026-09-15).
			if (commit)
				layer->Commit();
			else
				layer->RollBack();   // stage one: it all happened, and none of it is kept
		}
		catch (...) {
			// ⚠ THE ROLLBACK IS OUTSIDE EVERY EXIT. A throw is a likely end for sent code, and a
			// transaction left open by a failed run would hold locks on a live base.
			//
			// ⚠ AND ONLY THE ROLLBACK. Recording the failure is NOT this job's business - EVERY
			// background run has to leave that trace, not the one that happens to be mine, so it
			// lives in the worker that runs them all (jobBackground.cpp).
			layer->RollBack();
			throw;
		}
		return answer;
	};

	// ⭐⭐ WRITTEN DOWN FIRST, IN THE JOURNAL AN AUDITOR READS, and BEFORE anything moves - not left to be
	// noticed in the activity line while it happens. This runs on the debug thread: no session is current
	// here and no window is anybody's, so the record is the one place the warning can be kept - the same
	// journal, under the same source, as the screen an assistant was shown (debugServer.cpp) and every
	// tool it called (mcpServer.cpp). The sandbox writes it for a run that keeps NOTHING; one that keeps
	// everything cannot say less. What it reads is the sentence the caller wrote in `understood`, so the
	// warning and the account of what is about to be done stand together and in the caller's own words -
	// which is what makes a wrong one catchable.
	if (ibLogger* const logger = ibApplicationInstance::GetLogger())
		logger->Audit(ibT("assistant"), commit ? ibT("code.write") : ibT("code.trial"), commit
			? ibString::Format(
				_("An assistant is about to WRITE DATA into this base. Existing data can be overwritten "
				  "or deleted and nothing undoes it. What it says it will do: %s"),
				request.m_understood.IsEmpty() ? _("(nothing said)") : request.m_understood)
			: _("An assistant is running code here as a TRIAL - everything it writes will be undone, "
			    "and the base is not changed."));

	// ⭐⭐ WHAT THE PERSON READS IS WHAT THE CALLER SAID IT WOULD DO. Ad-hoc code has no name to show
	// — there is no module and no method any more — and a line reading "running some code" tells
	// nobody anything. `said` is the caller's own one-line account, the same sentence they wrote in
	// `understood`, and it is the only honest label a nameless run has.
	//
	// 🛑 TWO WRONG WAYS WERE WRITTEN HERE FIRST, and both were the same mistake in different clothes:
	// reaching for `activeMetaData` to look a name up (a global that answers about whichever tree was
	// opened last), and then carrying a name along the wire purely as a caption (Max, 2026-09-06:
	// *"you pulled the active metadata somewhere it has no business being"*). The third answer was to
	// stop needing a name at all.
	const ibString shown = request.m_said.IsEmpty()
		? ibString(_("code sent by an assistant")) : request.m_said;

	const ibString activity = commit
		? ibString::Format(_("running code (writing): %s"), shown)
		: ibString::Format(_("running code (trial, will be undone): %s"), shown);

	// ⭐ STANDALONE, NOT TENANT, and the reasons stack. A tenant borrows its parent's policy and
	// builds NO runtime - right for reading on somebody's behalf, useless here, since this runs the
	// application's own code. And a tenant is UNLISTED: nobody could see this run or stop it,
	// which is acceptable for a read and is not acceptable for a write.
	std::shared_ptr<ibBackgroundRun> run;
	try {
		run = jobs->StartBackground(body, activity, ibJobTenancy::Standalone);
	}
	catch (const ibCoreException& thrown) {
		state.m_refusal = thrown.GetErrorDescription();
		return false;
	}
	if (!run) {
		state.m_refusal = _("Running code: the background run did not start. Nothing was written.");
		return false;
	}

	Describe(*run, run->Guid().str(), state);
	return true;
}

bool ibJobRunByteCode::Status(const ibString& session, ibJobRunByteCodeState& state)
{
	state = ibJobRunByteCodeState();

	const std::shared_ptr<ibBackgroundRun> run = Recall(session);
	if (!run) {
		state.m_refusal = ibString::Format(
			_("Running code: no run called '%s' - it was started by another application, or this one "
			  "has been restarted since"), session);
		return false;
	}

	Describe(*run, session, state);
	return true;
}

bool ibJobRunByteCode::Cancel(const ibString& session, ibJobRunByteCodeState& state)
{
	state = ibJobRunByteCodeState();

	const std::shared_ptr<ibBackgroundRun> run = Recall(session);
	if (!run) {
		state.m_refusal = ibString::Format(
			_("Running code: no run called '%s' - it was started by another application, or this one "
			  "has been restarted since"), session);
		return false;
	}

	// ⚠ ASKED EVEN WHEN IT HAS FINISHED, and answered rather than refused: "it had already ended" is
	// a fact the caller needs, and it is not an error to have been too late.
	if (!run->IsComplete())
		run->Cancel();

	Describe(*run, session, state);
	return true;
}
