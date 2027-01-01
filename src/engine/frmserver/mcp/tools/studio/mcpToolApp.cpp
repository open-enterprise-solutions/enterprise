////////////////////////////////////////////////////////////////////////////
//	Description : starting the application — the launch button, as a verb
////////////////////////////////////////////////////////////////////////////
//
// A file of its own because it is a subject of its own. It sat among the SESSION verbs, which
// answer about people already logged in — a neighbour by accident of when it was written, not by
// what it is about. Starting a process and listing who is in one are different questions.
//
//
// ⭐ THE LAST STEP OF THE LOOP. Everything else here builds an application and
// reads what came of it; this is what makes it RUN, so "update the database and
// start debugging" becomes one sequence instead of a sentence handed to a
// person to carry out.
//
// It is the same door the studio's Debug menu takes, and it is the STUDIO's: this tool runs where the engine
// is, which is another machine when an application server serves the base, so the studio is asked
// (ibProtocol::ibRequest::ibLaunch) and starts it beside itself, over the base as it reaches it. Started from
// here it went past the server, straight to its DBMS, and was refused there (2026-12-27). What the MENU does
// around that door is ask questions: it saves a modified application first, and it refuses to start a second
// debug session. Those become a refusal and an argument here, because a tool has nobody to ask.
//
// ⚠ IT DOES NOT SAVE FOR YOU. The menu offers; this refuses. A launch that
// silently applied pending changes to the database would be the one action in
// this whole surface capable of altering a live base as a SIDE EFFECT of
// something that reads as "start the app" — database_diff says what is pending
// and app_apply is the verb that writes it.
//

#include "frmserver/mcp/mcpTool.h"
#include "frmserver/mcp/mcpDebugBridge.h"     // is an application attached — as code_run asks it

#include "backend/appData.h"
#include "backend/debugger/debugClient.h"     // one debug session at a time — the menu's own guard
#include "backend/metadataApplication.h"      // …and the application must already be in the base
#include "backend/session/session.h"          // app_close — the session's Close, the person's [X]
#include "backend/session/sessionRegistry.h"  // who is in the base — a started application is ready when somebody is
#include "backend/session/sessionSnapshot.h"
#include "backend/scenarioInfo.h"             // …the scenario it runs, and whom as
#include "backend/userInfo.h"
#include "protocol/protocolStudio.h"          // ibRequest::ibLaunch — what the studio is asked

#include <chrono>
#include <memory>
#include <mutex>
#include <set>
#include <thread>                             // the wait while it goes

namespace {

using ibArg = ibMcpTool::ibMcpArgument;
namespace ibLaunch = ibProtocol::ibRequest::ibLaunch;

const ibArg& ArgDebug()
{
	static const ibArg s_a(ibT("debug"), ibArg::Kind::Flag,
		ibMcpText("Start it with the debugger attached, so breakpoints set through debug_breakpoint "
		  "are honoured. Default true - the reason a tool starts an application is usually "
		  "to watch it. code_run, code_status, code_cancel and debug_sandbox reach an application "
		  "only over this connection: one started with debug: false is out of their reach."));
	return s_a;
}

const ibArg& ArgProgram()
{
	static const ibArg s_a(ibT("program"), ibArg::Kind::Text,
		ibMcpText("Which one. Default is the thin client. `apptesting` runs the scenarios attached to the base: with `scenario` it "
		  "runs that one as it comes up, so a breakpoint in the scenario, or in what it calls, is stopped at."),
			/*required*/ false, { ibT("appworkspace"), ibT("webserver"), ibT("apptesting") });
	return s_a;
}

const ibArg& ArgScenario()
{
	static const ibArg s_a(ibT("scenario"), ibArg::Kind::Text,
		ibMcpText("`apptesting` only: the scenario it runs at once, by its name. Everything it writes is taken back, and how each "
		  "test came out is in the registration journal (journal_read, source `testing`). To run without a debugger use "
		  "scenario_run, which answers the outcomes itself."));
	return s_a;
}
const ibArg& ArgPerson()
{
	static const ibArg s_a(ibT("run_as"), ibArg::Kind::Text,
		ibMcpText("Whose roles that scenario is run under, a name of user_list; default - whoever the application comes up as."));
	return s_a;
}

// ⭐⭐ THE VERB THE LOOP WAS MISSING, AND IT IS NOT A NEW MECHANISM. Ending a run has been possible
// all along — `debug_attach {host, port, stop: true}` — but a caller who has just rewritten a module
// is not asking to end anything: they are asking for the NEW code to run, and the ending is a step
// on the way. Measured 2026-09-04: the refusal below named the state and not the door, so a whole
// session's worth of restarts went out to the operating system, and twice the answer that came back
// was produced by the PREVIOUS version of the module — a running application holds the bytecode it
// started with.
const ibArg& ArgRestart()
{
	static const ibArg s_a(ibT("restart"), ibArg::Kind::Flag,
		ibMcpText("End the run that is already going, then start a fresh one. This is what to pass "
		  "after changing a module: a running application keeps the bytecode it started with, so "
		  "the change is invisible until it comes up again. A run started from here WITHOUT the "
		  "debugger is ended too - it has no debug connection, but this studio knows its process."));
	return s_a;
}

// ⭐ WHO THE APPLICATION COMES UP AS — the launcher's two fields (core/launchTicket.h), the password on the child's
// input, never on its command line. Without them, this studio's own account, as its Debug menu launches.
const ibArg& ArgUser()
{
	static const ibArg s_a(ibT("user"), ibArg::Kind::Text,
		ibMcpText("The account the application comes up as, by its name in user_list - to see a base as one of its "
		  "people: their roles, their rows, their home page. Default: this studio's own account. Needed when this "
		  "studio is logged in as nobody on a base that has accounts (it was opened before any existed). The web "
		  "server takes no account: its login is the browser's."));
	return s_a;
}
const ibArg& ArgPassword()
{
	static const ibArg s_a(ibT("password"), ibArg::Kind::Text,
		ibMcpText("That account's password, handed to the application on its input and never on its command line. "
		  "Omit for an account with none."));
	return s_a;
}
const ibArg& ArgProfile()
{
	static const ibArg s_a(ibT("profile"), ibArg::Kind::Flag,
		ibMcpText("Measure it from the start: a performance measurement is begun as the debugger is attached, before the "
		  "application's start - or the scenario - has run a line, and profile_stop answers which lines, procedures and "
		  "queries took the time. Needs the debugger."));
	return s_a;
}
const ibArg& ArgForce()
{
	static const ibArg s_a(ibT("force"), ibArg::Kind::Flag,
		ibMcpText("Close without asking: a changed application is not saved, an unsaved tab is lost. Default false - "
		  "the studio asks as when its window is closed, and the person at it answers."));
	return s_a;
}

// The last run STARTED FROM HERE is the studio's to know (ibMcpGetStartedApplication) — so a
// restart can wait for the process to actually go before starting its replacement (two of them on one
// file base is a lock fight, and the loser is silent), and so every tool whose wait expires can ask
// whether the application is still there. A run somebody else started is one this cannot watch, and
// the wait falls back to a fixed one.

// One start or one end at a time: each waits on its own connection's thread, and nothing else stands between two of them.
std::mutex s_launching;

// The studio's launch asked for one act over the run started last.
void AskLaunch(ibLaunch::ibAct act)
{
	ibDataNode request, response;
	request.SetValue(ibLaunch::Act, static_cast<std::int32_t>(act));
	ibString refusal;   // a studio that does not answer has nothing running that this could end
	ibMcpRequestLaunch(request, response, refusal);
}

// Five seconds for that run to go. True — it has.
bool WaitApplicationGone()
{
	for (int waited = 0; waited < 20; ++waited) {
		if (!ibMcpGetStartedApplication().m_running)
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(250));
	}
	return false;
}

// THE RUN THAT IS GOING, ENDED - app_run's restart and app_stop alike. True when there was one to end.
bool StopStartedApplication()
{
	const ibMcpStartedApplication started = ibMcpGetStartedApplication();
	bool ended = false;

	// ⭐ THE PLATFORM'S OWN ENDING, asked of every connection rather than of a chosen one — the debugger's Stop:
	// DetachConnection is a no-op on a connection that is not attached, so the filtering that would otherwise be
	// written here is already inside it.
	if (debugClient != nullptr && debugClient->HasConnections()) {
		debugClient->Stop(/*kill=*/true);
		ended = true;
		if (started.m_pid == 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(1000));   // started by somebody else - there is no pid to watch
	}

	// ⚠ …AND THE PROCESS IS ASKED AS WELL, whatever the debugger was told: a run started without it has no
	// connection to end (`restart` then started a SECOND application beside the first, 2026-09-10), and one with
	// it may not have heard or may not go (`endedPrevious` was answered with the old web server alive, and the next
	// run's commands went to both, 2026-10-30). A run THIS studio started has its pid, so it is asked to close,
	// and then made to.
	//
	// ⚠ AND WAIT FOR IT TO ACTUALLY GO. It unwinds, closes its session and lets go of the base; starting the
	// replacement before that is two processes on one file base — Firebird gives the second one a lock error
	// that reads like a corrupt installation.
	if (started.m_running) {
		AskLaunch(ibLaunch::ibAct::Stop);
		if (!WaitApplicationGone()) {
			AskLaunch(ibLaunch::ibAct::Kill);
			WaitApplicationGone();
		}
		ended = true;
	}
	return ended;
}

// The people's sessions in this base, of every process - the rows the application itself is found by when code is sent
// to it (debugServer.cpp, DebuggedSession).
std::set<ibString> GetWorkspaceSessions()
{
	std::set<ibString> found;
	if (const ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(appData)) {
		const ibSessionSnapshot sessions = registry->GetClusterSnapshot();
		for (unsigned int idx = 0; idx < sessions.GetSessionCount(); ++idx) {
			if (IsWorkspaceSessionKind(static_cast<ibSessionKind>(sessions.GetSessionKind(idx))))
				found.insert(sessions.GetSession(idx));
		}
	}
	return found;
}

// WHAT THE STUDIO IS ASKED BEFORE A LAUNCH — its open application, and the base whether it lets the account in: why not,
// or nothing. As the session's work (ibMcpExecuteInSession). `user` empty — the studio's own account.
ibString GetLaunchRefusal(bool webServer, const ibString& user, const ibString& password)
{
	// ⚠ THE APPLICATION MUST ALREADY BE IN THE BASE. The running application reads the database's
	// copy, so launching with unapplied changes runs the OLD application while the caller
	// believes it is testing the new one — a failure that looks like a bug in the code just
	// written.
	//
	// ⭐ ASKED OF THE BASE, with nothing to recognise first. IsApplicationSave is virtual on
	// ibMetaDataApplicationBase and the active metadata is an application by definition, so
	// the cast to the storage class was a conversion to reach a question already in hand.
	//
	// 🛑 AND AN EDIT NOT YET SAVED IS ONE TOO. IsApplicationSave compares what was SAVED with the base, so a
	// module written a moment ago (module_write marks the application modified and saves nothing)
	// passed, and the restarted application ran the old text with nothing said (measured 2026-09-11).
	// The studio's own Debug menu asks the same question of IsModified before it launches.
	//
	// ⚠ ASKED BEFORE ANYTHING IS ENDED: a refusal that arrives after `restart` has closed the running
	// application has cost the caller that application for nothing.
	if (activeMetaData->IsModified() || !activeMetaData->IsApplicationSave()) {
		return ibMcpText("The application has edits the base does not hold yet, so the application would "
			"run the old text - a module written a moment ago as much as a change of structure. "
			"app_apply puts them in the base (a module's text needs no single-user mode; database_diff "
			"lists only the structure, so it shows nothing for code), then app_run again.");
	}

	// 🛑 A LOGIN WINDOW IS A PERSON'S, AND THE LAUNCH WAS NOT THEIRS. An account the base does not let in — nobody,
	// from a studio opened before any account existed, or a name with the wrong password — came up as the login
	// window on the screen of whoever sits there, asking for a launch they did not make (2026-12-17, the demo base:
	// it stood on the person's screen while the reports ran under the debugger). Asked here, with the login's own
	// check (AuthenticateUser — it lets nobody in, it only answers), and BEFORE anything is ended.
	// The studio's own account needs no asking: it was let in as the studio was.
	const ibSession* const session = ibSession::Current();
	if (webServer || (user.IsEmpty() && session != nullptr && session->GetUserInfo().IsOk()))
		return ibEmptyString;
	ibUserInfo admitted;
	if (!appData->AuthenticateUser(user, password, admitted)) {
		return user.IsEmpty()
			? ibString(ibMcpText("This base has accounts, and this studio is logged in as nobody - it was opened "
				"before any existed. Name the account the application is to come up as: user, and password if it "
				"has one (user_list lists them). Launched as nobody, it would ask the person at this screen to log in."))
			: ibString::Format(ibMcpText("The account '%s' is not let in with that password, so the application would "
				"ask the person at this screen to log in. user_list lists the accounts and which have a password."), user);
	}
	return ibEmptyString;
}

// THE DEBUGGER SENT AFTER WHAT WAS STARTED, in rounds: one sweep races a program that brings its debug server up near the
// end of its start, once its base is open. Fifteen seconds of them, till it is attached.
//
// Attached is what the tools that send code ask (ibMcpDebugBridge::GetStop). A connection made and verified may be a
// scanning one - another application's, on a port beside - and a restart that ended at it was answered "run without the
// debugger" by the code_run after it (2026-12-30).
void AttachDebugger(bool webServer)
{
	ibMcpDebugBridge* const bridge = ibMcpDebug();
	for (int round = 0; round < 60 && debugClient != nullptr && bridge != nullptr; ++round) {
		debugClient->SearchServer(true);
		std::this_thread::sleep_for(std::chrono::milliseconds(250));
		// The web server does not wait for a debugger, so a connection to it stays a scanning one till it is told.
		if (webServer && debugClient->GetConnectionSuccess())
			debugClient->AttachAllVerified();
		if (bridge->GetStop().m_connected)
			break;
	}
}

} // namespace

//---------------------------------------------------------------------------
// app_run
//---------------------------------------------------------------------------
class ibMcpToolAppRun : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_run"); }

	// 🛑 NOT AS THE SESSION'S TASK - it WAITS: for the run before it to go, for the debugger to find the new one, for
	// somebody to be in it, half a minute in all. On the session's worker the studio's window stood through every second
	// of it (2026-12-25). What is the session's in it is asked of the session (GetLaunchRefusal).
	bool IsSessionTask() const override { return false; }

	ibString GetActivity(const ibDataNode& params) const override
	{
		// A scenario is said by its name, and by whom it is run as: the person sees what of their base is about to be tried.
		if (const ibString scenario = ArgScenario().Text(params); !scenario.IsEmpty()) {
			const ibString person = ArgPerson().Text(params);
			return person.IsEmpty() ? ibString::Format(ibMcpText("testing: the scenario %s"), scenario)
				: ibString::Format(ibMcpText("testing: the scenario %s, as %s"), scenario, person);
		}
		const ibString what = ArgProgram().Text(params);
		return ibString::Format(ibMcpText("starting %s"), what.IsEmpty() ? ibMcpText("the application") : what);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Start the application on this base - the thin client, the web server or the testing application, with or "
			"without the debugger attached, as this studio's account or the one `user` names. With program: apptesting and `scenario` "
			"the person watches that scenario run, and a breakpoint set before it (debug_breakpoint, in the scenario or in what it calls) "
			"stops it there; with nobody to watch, scenario_run. The same launch the "
			"studio's Debug menu performs, so connection flags and the debug port are handled. Answers once somebody is in "
			"it (`ready`), so code_run may follow at once; the web server answers its "
			"page's address in `page` - no browser is opened. Refuses when the "
			"application has edits the base does not hold - a module written a moment ago as much as "
			"a change of structure: app_apply them first, because a launch must never write to a base "
			"as a side effect (database_diff lists only the structure).\n\n"
			"After changing a module: app_apply, then restart: true - a running application keeps the "
			"bytecode it came up with, so the new code is invisible until it is started again.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgProgram(), ArgDebug(), ArgRestart(), ArgUser(), ArgPassword(),
			ArgScenario(), ArgPerson(), ArgProfile() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (appData == nullptr) {
			refusal = ibMcpText("The application is not up.");
			return false;
		}

		// Any of the argument's words — one it does not take was refused before Call (ibMcpArgument's list).
		ibString program = ArgProgram().Text(params);
		if (program.IsEmpty())
			program = ibT("appworkspace");

		// DEFAULTS TO TRUE, and asked of the field rather than of the value: `debug: false` has
		// to be distinguishable from "not said", or the default silently wins over an explicit no.
		bool withDebug = true;
		if (params.Has(ArgDebug().Name()))
			withDebug = ArgDebug().Flag(params);

		const bool restart = ArgRestart().Flag(params);

		const ibString useWeb = program.Lower();
		const bool manifest = useWeb.IsSameAs(ibT("webserver"));

		const bool testing = useWeb.IsSameAs(ibT("apptesting"));
		if (!testing && (params.Has(ArgScenario().Name()) || params.Has(ArgPerson().Name()))) {
			refusal = ibMcpText("`scenario` and `run_as` are for program: apptesting.");
			return false;
		}

		struct ibAccount {
			ibString m_user, m_password, m_refusal;
			ibString m_scenario, m_person;   // what the testing application runs as it comes up, and as whom - by their guids
		};
		const std::shared_ptr<ibAccount> account = std::make_shared<ibAccount>();   // …let in, or why not
		account->m_user = ArgUser().Text(params);
		account->m_password = ArgPassword().Text(params);
		const ibString scenario = ArgScenario().Text(params), person = ArgPerson().Text(params);
		if (!ibMcpExecuteInSession([account, manifest, scenario, person]() {
				account->m_refusal = GetLaunchRefusal(manifest, account->m_user, account->m_password);
				if (account->m_refusal.IsEmpty() && !scenario.IsEmpty()) {
					account->m_scenario = ibScenarioInfo::Read(scenario).m_strScenarioGuid;
					if (account->m_scenario.IsEmpty())
						account->m_refusal = ibString::Format(ibMcpText("There is no scenario '%s'."), scenario);
				}
				if (account->m_refusal.IsEmpty() && !person.IsEmpty()) {
					account->m_person = ibUserInfo::Read(person).m_strUserGuid;
					if (account->m_person.IsEmpty())
						account->m_refusal = ibString::Format(ibMcpText("There is no user '%s'."), person);
				} }, refusal))
			return false;
		if (!account->m_refusal.IsEmpty()) {
			refusal = account->m_refusal;
			return false;
		}

		const std::lock_guard<std::mutex> one(s_launching);

		// ONE RUN AT A TIME, asked as StopStartedApplication asks it: the debugger's connection, and the process this
		// studio started, with the debugger or without it. A second debug launch attaches nothing and leaves the
		// caller waiting at a breakpoint that will never be hit; and the run remembered is the last one, so one
		// started beside a run without the debugger took its place, and a restart ended only the second (#362: that
		// run was out of code_run's reach, and app_run started another beside it, on the same base).
		const bool debugging = debugClient != nullptr && debugClient->HasConnections();
		if (!restart && (debugging || ibMcpGetStartedApplication().m_running)) {
			// ⭐ A REFUSAL THAT NAMES THE DOOR. "Let it finish" is advice a tool cannot act on,
			// and it is not even what the caller wants — they want the new code running.
			refusal = debugging
				? ibMcpText("A debug session is already running. Pass restart: true to end it "
					"and come up again with the current application - that is what to do after "
					"changing a module, because a running application keeps the bytecode it "
					"started with. (debug_sessions reports the address, and app_stop ends it "
					"without starting anything.)")
				: ibMcpText("The application started from here is still running, without the debugger. Pass "
					"restart: true to end it and come up again - with the debugger unless debug: false is "
					"passed, and code_run needs it. (app_stop ends it without starting anything.)");
			return false;
		}

		const bool ended = restart && StopStartedApplication();
		const std::set<ibString> before = GetWorkspaceSessions();   // what is not its own

		ibDataNode request, response;
		request.SetValue(ibLaunch::Act, static_cast<std::int32_t>(ibLaunch::ibAct::Start));
		request.SetValue(ibLaunch::Program, static_cast<std::int32_t>(manifest ? ibLaunch::ibProgram::WebServer
			: testing ? ibLaunch::ibProgram::Testing : ibLaunch::ibProgram::Workspace));
		if (!account->m_scenario.IsEmpty()) {
			request.SetValue(ibLaunch::Scenario, account->m_scenario);
			request.SetValue(ibLaunch::Person, account->m_person);
		}
		request.SetValue(ibLaunch::User, account->m_user);
		request.SetValue(ibLaunch::Password, account->m_password);
		request.SetValue(ibLaunch::Debug, withDebug);
		if (!ibMcpRequestLaunch(request, response, refusal))
			return false;
		const long pid = static_cast<long>(response.GetValue<std::int64_t>(ibLaunch::Pid));
		if (pid == 0) {
			refusal = ibString::Format(ibMcpText("%s could not be started."), program);
			return false;
		}
		const ibString page = response.GetValue<ibString>(ibLaunch::Page);
		// Asked to be debugged, and out of a debugger's reach: the base is an application server's.
		const bool debugged = response.GetValue<bool>(ibLaunch::Debug);
		if (debugged)
			AttachDebugger(manifest);
		bool measured = false;
		if (ibMcpDebugBridge* const bridge = ibMcpDebug(); debugged && bridge != nullptr && ArgProfile().Flag(params))
			measured = bridge->GetStop().m_connected && bridge->StartProfile();

		result.SetValue(ibT("started"), program);
		result.AddField(ibT("pid"), ibDataValue::Int((std::int64_t)pid));
		result.AddField(ibT("debug"), ibDataValue::Bool(debugged));
		if (ArgProfile().Flag(params))
			result.AddField(ibT("profile"), ibDataValue::Bool(measured));
		if (ended)
			result.AddField(ibT("endedPrevious"), ibDataValue::Bool(true));

		if (manifest) {
			if (!page.IsEmpty())
				result.SetValue(ibT("page"), page);   // the web server's page, to open in a browser
			else
				result.SetValue(ibT("note"), ibMcpGetStartedApplication().m_running
					? ibMcpText("The server is up and has not said its page's address in half a minute - the base may still be "
						"opening. app_run with restart: true asks again.")
					: ibMcpText("The server came up and went at once. trace_read says what it met."));
			return true;
		}

		// 🛑 ANSWERED WHEN SOMEBODY IS IN IT, not when the process is there: its session comes seconds later, and code sent
		// before it was refused - "nobody is working in this application" - so what a caller ran right after the start was
		// not run (2026-12-25, a base's options left off). Stopped at a breakpoint in its start is as far as it goes.
		bool ready = false, stopped = false, running = true;
		for (int waited = 0; waited < 150 && !ready && !stopped && running; ++waited) {
			if (waited % 10 == 9)   // asked of the studio, so not at every look
				running = ibMcpGetStartedApplication().m_running;
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			for (const ibString& session : GetWorkspaceSessions())
				ready = ready || !before.contains(session);
			stopped = debugClient != nullptr && debugClient->IsEnterLoop();
		}
		result.AddField(ibT("ready"), ibDataValue::Bool(ready));
		result.SetValue(ibT("note"), ready
			? (debugged ? ibMcpText("Somebody is in it: code_run, compose_run and client_frame reach it now.")
				: withDebug ? ibMcpText("Somebody is in it. The base is an application server's: the application's code runs in "
					"that server, which brings no debug server up, so code_run, compose_run and client_frame do not reach it. "
					"session_list shows who is in it, journal_read what they did.")
				: ibMcpText("Somebody is in it. It runs without the debugger, so nothing here reaches it."))
			: stopped ? ibMcpText("It is stopped at a breakpoint in its start - debug_state says where; debug_run lets it go on.")
			: !running ? ibMcpText("It came up and went at once. trace_read and journal_read say what it met.")
			: ibMcpText("It is up, and nobody is in it yet: a login window, or a start that takes long. session_list says when "
				"somebody is; code sent before that is refused."));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppRun);

//---------------------------------------------------------------------------
// app_stop
//---------------------------------------------------------------------------

// ⭐ app_run's PAIR (#646). Ending a run was a step of a restart and nothing on its own, so an application stopped at a
// breakpoint held the base until `debug_run continue` let it go - and app_apply, which needs the base to itself,
// waited behind it.
class ibMcpToolAppStop : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_stop"); }

	// …nor this one: it waits for the application to go (see app_run).
	bool IsSessionTask() const override { return false; }

	ibString GetActivity(const ibDataNode&) const override
	{
		return ibMcpText("ending the application");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("End the application started from here - the thin client or the web server, with the "
			"debugger or without it, stopped at a breakpoint or running: what app_run's restart ends before it "
			"starts again, with nothing started after. Use it before app_apply, which needs the base to itself.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments;
		return s_arguments;
	}

	bool Call(const ibDataNode&, ibDataNode& result, ibString& refusal) const override
	{
		const std::lock_guard<std::mutex> one(s_launching);
		if (!StopStartedApplication()) {
			refusal = ibMcpText("Nothing started from here is running, and no debug session is attached. An "
				"application somebody else started is theirs to close; session_list shows its session.");
			return false;
		}
		result.AddField(ibT("ended"), ibDataValue::Bool(true));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppStop);

//---------------------------------------------------------------------------
// app_close
//---------------------------------------------------------------------------

// THIS STUDIO CLOSED — the window the call came from, not the application it started (app_stop). The session's door,
// as a script's EndJob: the person's [X] arriving from the engine, so its questions are asked and answered by the
// person; forced, nothing is asked. An assistant's way out of a window a person would otherwise have to close for it.
class ibMcpToolAppClose : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_close"); }

	ibString GetActivity(const ibDataNode&) const override
	{
		return ibMcpText("closing the studio");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Close this studio - the window this connection comes from, not the application app_run "
			"started (that is app_stop). As when its window is closed: it asks whether to save a changed application "
			"and each unsaved tab, the person at it answers, and a refusal keeps it open. With force: true nothing is "
			"asked and nothing unsaved is kept. This connection ends with the studio.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForce() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const bool force = ArgForce().Flag(params);
		ibSession* const session = ibSession::Current();
		if (session == nullptr || !session->Close(force)) {
			refusal = ibMcpText("The studio did not close.");
			return false;
		}
		result.AddField(ibT("force"), ibDataValue::Bool(force));
		if (!force)
			result.SetValue(ibT("note"), ibMcpText("Its questions are the person's to answer; a refusal keeps it open."));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolAppClose);
