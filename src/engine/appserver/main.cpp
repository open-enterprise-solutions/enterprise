// appserver — the application server: the process that serves one base of its server folder for the application
// cluster, without a window (core/server/serverConfig.h — the folder; appServer.h — the serving; appcluster — who
// starts it, --worker=<base>). It was called `daemon` until 2026-10-01. It narrates in its console — the technological
// journal mirrored onto standard error. By hand it only seals a password into the config (--set-password) and tries a base
// of it (--check) - which the cluster has it do too, before it keeps a base its console adds.

#include <wx/app.h>
#include <wx/cmdline.h>

#ifdef __WXMSW__
#include <windows.h>
#endif

#include <cstdio>

#include "appServer.h"
#include "backend/databaseLayer/databaseDriver.h"
#include "core/serialize/dataBuilder.h"
#include "core/server/clusterControl.h"
#include "core/system.h"   // ibReadPassword
#include "deskgui/console.h"

static const wxCmdLineEntryDesc s_cmdLineDesc[] = {
	{ wxCMD_LINE_OPTION, "d",  "dir",          "Server folder: server.conf, server.key and a folder per base (default: server beside the executable)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "lc", "locale",       "The platform's locale for a base that names none (default: backend.conf's Locale, else English)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "sp", "set-password", "Seal the DBMS user's password of this base into the config, typed at the keyboard", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "w",  "worker",       "Serve one base for the cluster that started this server (appcluster): its port said on standard output, stopped by 'stop' on standard input or by its closing", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "r",  "route",        "Which of the base's servers this one is (server.conf's Processes, from 1): its sessions' tokens end in it, and the cluster carries their clients back to it", wxCMD_LINE_VAL_NUMBER, 0 },
	{ wxCMD_LINE_OPTION, "c",  "check",        "Open this base of the config once and let it go: exit code 0 - it opens, 1 - not, and why", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_SWITCH, "cr", "create",       "--check: a base not made yet is made - its database, on a PostgreSQL server too, and its tables", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "k",  "kinds",        "Say the kinds of a base this server opens - its drivers - on standard output, in one line of JSON", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "a",  "again",        "Started again after a fall (by the cluster): the first error takes no dump - the first start took one", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "h",  "help",         "Show this help message.", wxCMD_LINE_VAL_NONE,   wxCMD_LINE_OPTION_HELP },
	{ wxCMD_LINE_NONE,   nullptr, nullptr,     nullptr,                   wxCMD_LINE_VAL_NONE,   0 }
};

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

namespace {

// `appserver --set-password=<base>` — the DBMS user's password typed at the keyboard, sealed into the
// config: it travels neither on a command line nor through a file.
int SetPassword(ibServerConfig& config, const ibString& base)
{
	ibString error;
	if (!config.LoadKey(error)) {
		ibAppServerSay(ibJournalMark::Error, ibT("%s"), error);
		return 1;
	}

	std::fprintf(stderr, "Password of the DBMS user for %s: ", base.utf8_str().c_str());
	if (!config.SealSecret(base, ibT("Password"), ibReadPassword(), error)) {
		ibAppServerSay(ibJournalMark::Error, ibT("%s"), error);
		return 1;
	}
	ibAppServerSay(ibJournalMark::Info, ibT("the password of %s sealed into %s"), base, config.GetConfPath());
	return 0;
}

// `appserver --kinds` — the kinds of a base this build opens, for the cluster: its console offers them.
int SayKinds()
{
	std::vector<ibClusterKind> kinds;
	for (const ibString& kind : ibDatabaseDriver::GetKinds()) {
		const ibDatabaseDriver& driver = ibDatabaseDriver::Get(kind);
		kinds.push_back({ kind, driver.GetName(), driver.IsFile() });
	}
	ibDataNode message;
	ibClusterControl::WriteKinds(message, kinds);
	std::printf("%s\n", ibClusterControl::WriteText(message).ToUtf8().c_str());
	return 0;
}

} // namespace

int main(int argc, char** argv)
{
	wxApp::CheckBuildOptions(WX_BUILD_OPTIONS_SIGNATURE, "appserver");

	// wxInitializer + ibCrashGuard::Install, in one line. Headless: no wxApp, faults
	// from worker / debug-listener threads write minidumps instead of a silent abort.
	ibOesConsoleBoot boot(ibT("appserver"), argc, argv);
	if (!boot.IsOk()) {
		std::fprintf(stderr, "Failed to initialize the wxWidgets library, aborting.");
		return -1;
	}

	// What the server says, and every warning and error, is what its console shows; the running commentary is the
	// journal file's.
	ibTechJournal::EchoToStderr();

	wxCmdLineParser parser(s_cmdLineDesc, argc, argv);
	if (parser.Parse() != 0)
		return 1;
	if (parser.Found(wxT("kinds")))
		return SayKinds();
	if (parser.Found(wxT("again")))
		ibTechJournal::SkipErrorDump();

	// The locale left out is the platform's own: a base's, then backend.conf's Locale, then English (InitLocale).
	// wxCmdLineParser's own: it writes what it found into wx strings.
	wxString folder = ibServerConfig::DefaultFolder(), locale, sealTarget, workerBase;
	parser.Found(wxT("dir"), &folder);
	parser.Found(wxT("locale"), &locale);
	parser.Found(wxT("worker"), &workerBase);
	long route = 0;
	parser.Found(wxT("route"), &route);
	ibServerConfig config(folder);

	if (parser.Found(wxT("set-password"), &sealTarget))
		return SetPassword(config, sealTarget);
	wxString checkedBase;
	if (parser.Found(wxT("check"), &checkedBase))
		return ibAppServer(config, locale, checkedBase, 0).Check(parser.Found(wxT("create")));

#ifdef __WXMSW__
	::DisableProcessWindowsGhosting();
	// THE CLUSTER'S CONSOLE IS THE CLUSTER'S. A program started from a console shares it, hidden or not, and Windows tells
	// each of them in turn that it closes: the servers heard it first, and the cluster, not told yet, took them for
	// fallen and started them again (2026-12-27). A server hears its cluster by its pipes, which this leaves as they are.
	::FreeConsole();
#endif

	return ibAppServer(config, locale, workerBase, route > 0 ? static_cast<unsigned>(route) : 0).Run();
}
