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
// It is the same door the studio's Debug menu takes —
// ibApplicationInstance::RunApplication — which is why the connection flags, the
// manifest handshake for the web server and the debug port offset all come for
// free. What the MENU does around that door is ask questions: it saves a
// modified application first, and it refuses to start a second debug session.
// Those become a refusal and an argument here, because a tool has nobody to ask.
//
// ⚠ IT DOES NOT SAVE FOR YOU. The menu offers; this refuses. A launch that
// silently applied pending changes to the database would be the one action in
// this whole surface capable of altering a live base as a SIDE EFFECT of
// something that reads as "start the app" — database_diff says what is pending
// and app_apply is the verb that writes it.
//

#include "frmserver/mcp/mcpTool.h"

#include "backend/appData.h"
#include "backend/debugger/debugClient.h"     // one debug session at a time — the menu's own guard
#include "backend/metadataApplication.h"      // …and the application must already be in the base
#include "backend/session/session.h"          // app_close — the session's Close, the person's [X]
#include "core/startProcess.h"                // ibStopProcess, ibKillProcess, ibProcessExists — asked to close, made to, gone

#include <chrono>
#include <thread>                             // the wait while it goes

namespace {

using ibArg = ibMcpTool::ibMcpArgument;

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
		ibMcpText("Which one. Default is the thin client."),
			/*required*/ false, { ibT("appworkspace"), ibT("webserver") });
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
const ibArg& ArgForce()
{
	static const ibArg s_a(ibT("force"), ibArg::Kind::Flag,
		ibMcpText("Close without asking: a changed application is not saved, an unsaved tab is lost. Default false - "
		  "the studio asks as when its window is closed, and the person at it answers."));
	return s_a;
}

// The last run STARTED FROM HERE is remembered in mcpTool.cpp (ibMcpStartedApplication) — so a
// restart can wait for the process to actually go before starting its replacement (two of them on one
// file base is a lock fight, and the loser is silent), and so every tool whose wait expires can ask
// whether the application is still there. Zero when this studio has started nothing, which is
// honest: a run somebody else started is one this cannot watch, and the wait falls back to a fixed one.

// THE RUN THAT IS GOING, ENDED - app_run's restart and app_stop alike. True when there was one to end.
bool StopStartedApplication()
{
	const long lastStarted = ibMcpStartedApplication();
	bool ended = false;

	// ⭐ THE PLATFORM'S OWN ENDING, asked of every connection rather than of a chosen one — the debugger's Stop:
	// DetachConnection is a no-op on a connection that is not attached, so the filtering that would otherwise be
	// written here is already inside it.
	if (debugClient != nullptr && debugClient->HasConnections()) {
		debugClient->Stop(/*kill=*/true);
		ended = true;
		if (lastStarted == 0)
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
	if (lastStarted != 0 && ibProcessExists(lastStarted)) {
		ibStopProcess(lastStarted);
		for (int waited = 0; waited < 100 && ibProcessExists(lastStarted); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		if (ibProcessExists(lastStarted))
			ibKillProcess(lastStarted);
		for (int waited = 0; waited < 100 && ibProcessExists(lastStarted); ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		ended = true;
	}
	return ended;
}

} // namespace

//---------------------------------------------------------------------------
// app_run
//---------------------------------------------------------------------------
class ibMcpToolAppRun : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("app_run"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString what = ArgProgram().Text(params);
		return ibString::Format(ibMcpText("starting %s"), what.IsEmpty() ? ibMcpText("the application") : what);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Start the application on this base - the thin client or the web server, with or "
			"without the debugger attached, as this studio's account or the one `user` names. The same launch the "
			"studio's Debug menu performs, so connection flags and the debug port are handled; the web server answers its "
			"page's address in `page` - no browser is opened. Refuses when the "
			"application has edits the base does not hold - a module written a moment ago as much as "
			"a change of structure: app_apply them first, because a launch must never write to a base "
			"as a side effect (database_diff lists only the structure).\n\n"
			"After changing a module: app_apply, then restart: true - a running application keeps the "
			"bytecode it came up with, so the new code is invisible until it is started again.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgProgram(), ArgDebug(), ArgRestart(), ArgUser(), ArgPassword() };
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

		// ⚠ THE APPLICATION MUST ALREADY BE IN THE BASE. The running application reads the database's
		// copy, so launching with unapplied changes runs the OLD application while the caller
		// believes it is testing the new one — a failure that looks like a bug in the code just
		// written.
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
			refusal = ibMcpText("The application has edits the base does not hold yet, so the application would "
				"run the old text - a module written a moment ago as much as a change of structure. "
				"app_apply puts them in the base (a module's text needs no single-user mode; database_diff "
				"lists only the structure, so it shows nothing for code), then app_run again.");
			return false;
		}

		const ibString useWeb = program.Lower();
		const bool manifest = useWeb.IsSameAs(ibT("webserver"));

		// 🛑 A LOGIN WINDOW IS A PERSON'S, AND THE LAUNCH WAS NOT THEIRS. An account the base does not let in — nobody,
		// from a studio opened before any account existed, or a name with the wrong password — came up as the login
		// window on the screen of whoever sits there, asking for a launch they did not make (2026-12-17, the demo base:
		// it stood on the person's screen while the reports ran under the debugger). Asked here, with the login's own
		// check (AuthenticateUser — it lets nobody in, it only answers), and BEFORE anything is ended.
		ibString user = ArgUser().Text(params);
		ibString password = ArgPassword().Text(params);
		if (user.IsEmpty()) {
			if (const ibSession* const session = ibSession::Current()) {
				user = session->GetUserInfo().m_strUserName;
				password = session->GetSessionRawPassword();
			}
		}
		ibUserInfo admitted;
		if (!manifest && !appData->AuthenticateUser(user, password, admitted)) {
			refusal = user.IsEmpty()
				? ibString(ibMcpText("This base has accounts, and this studio is logged in as nobody - it was opened "
					"before any existed. Name the account the application is to come up as: user, and password if it "
					"has one (user_list lists them). Launched as nobody, it would ask the person at this screen to log in."))
				: ibString::Format(ibMcpText("The account '%s' is not let in with that password, so the application would "
					"ask the person at this screen to log in. user_list lists the accounts and which have a password."), user);
			return false;
		}

		// ONE RUN AT A TIME, asked as StopStartedApplication asks it: the debugger's connection, and the process this
		// studio started, with the debugger or without it. A second debug launch attaches nothing and leaves the
		// caller waiting at a breakpoint that will never be hit; and the run remembered is the last one, so one
		// started beside a run without the debugger took its place, and a restart ended only the second (#362: that
		// run was out of code_run's reach, and app_run started another beside it, on the same base).
		const long lastStarted = ibMcpStartedApplication();
		const bool debugging = debugClient != nullptr && debugClient->HasConnections();
		if (!restart && (debugging || (lastStarted != 0 && ibProcessExists(lastStarted)))) {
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

		ibString page;
		const long pid = appData->RunApplication(useWeb, user, password, withDebug, manifest, &page);
		for (size_t i = 0; i < password.length(); ++i)   // the copy on this stack, as RunApplication's own
			password[i] = ibT('x');
		password.clear();

		if (pid == 0) {
			refusal = ibString::Format(ibMcpText("%s could not be started."), program);
			return false;
		}

		ibMcpRememberStartedApplication(pid);

		result.SetValue(ibT("started"), program);
		result.AddField(ibT("pid"), ibDataValue::Int((std::int64_t)pid));
		result.AddField(ibT("debug"), ibDataValue::Bool(withDebug));
		if (!page.IsEmpty())
			result.SetValue(ibT("page"), page);   // the web server's page, to open in a browser

		if (ended)
			result.AddField(ibT("endedPrevious"), ibDataValue::Bool(true));

		if (withDebug) {
			result.SetValue(ibT("note"),
				ibMcpText("The debugger attaches as the application comes up; debug_state says when it "
				  "has stopped somewhere."));
		}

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
