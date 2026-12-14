// webserver — the bases' transport for browsers: a site's files and the protocol of a base's clients, over HTTP and
// HTTPS (webServer.h — what it serves and web.conf; core/net/httpServer.h — the port). Started by hand it narrates in its
// console — the technological journal mirrored onto standard error — and stays until Ctrl+C; as a service of the
// system (core/server/systemService.h) the manager starts it with the system and stops it, and it has no console.
// What it publishes is web.conf's, and the command line's over it:
//
//   webserver --file=bases/trade                     the file base of that folder, at /trade/client
//   webserver --server=oes://appserver/trade         a base of an application server, at /trade/client
//   webserver --file=bases/trade --name=shop --port=0
//   webserver --install --dir=D:/web                 the service `webserver`, serving that folder's web.conf

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/filename.h>
#include "core/fileSystem.h"

#ifdef __WXMSW__
#include <windows.h>
#endif

#include <cstdio>

#include "webServer.h"
#include "core/server/systemService.h"
#include "deskgui/console.h"
#include "protocol/connectionServer.h"   // the base an address names — the publication's name left out

static const wxCmdLineEntryDesc s_cmdLineDesc[] = {
	{ wxCMD_LINE_OPTION, "d",  "dir",        "Web folder: web.conf and the site's files in www (default: web beside the executable)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "H",  "host",       "Where browsers reach it (default: web.conf's Host, else 127.0.0.1; empty - every interface)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "p",  "port",       "The HTTP port (default: web.conf's HttpPort, else 8080; 0 - the system chooses)", wxCMD_LINE_VAL_NUMBER, 0 },
	{ wxCMD_LINE_OPTION, "sp", "https-port", "The HTTPS port, over web.conf's Certificate and PrivateKey", wxCMD_LINE_VAL_NUMBER, 0 },
	{ wxCMD_LINE_OPTION, "f",  "file",       "Publish the file base of this folder", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "s",  "server",     "Publish this base of an application server: oes://server[:port]/<base>, oess:// over TLS", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "t",  "trusted",    "--server=oess://: the authorities trusted, a PEM file (default: the system's store)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "n",  "name",       "The publication's name in the address (default: the base's folder, or its name on the server)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "lc", "locale",     "The platform's locale for the file base (default: as the base says)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_SWITCH, "g",  "debug",      "The engine's debug server for the file base, as enterprise's --debug", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_OPTION, "m",  "manifest",   "Write the publication's page address to this file once the port is open (url=...)", wxCMD_LINE_VAL_STRING, 0 },
	{ wxCMD_LINE_OPTION, "o",  "owner",      "Stop when the process of this id ends: what a studio's debug run is started with", wxCMD_LINE_VAL_NUMBER, 0 },
	{ wxCMD_LINE_SWITCH, "sv", "service",    "Run under the system's service manager (Windows: installed by --install; elsewhere: a systemd unit's ExecStart)", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "i",  "install",    "Install the web server of the web folder as a service, started with the system (an administrator's)", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "u",  "uninstall",  "Remove the web server's service, stopped first (an administrator's)", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "h",  "help",       "Show this help message.", wxCMD_LINE_VAL_NONE, wxCMD_LINE_OPTION_HELP },
	{ wxCMD_LINE_NONE,   nullptr, nullptr,   nullptr,                   wxCMD_LINE_VAL_NONE, 0 }
};

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

namespace {

// THE WEB SERVER'S SERVICE OF THE SYSTEM — one to a machine, as the cluster's.
const wchar_t* const kServiceName  = L"webserver";
const wchar_t* const kServiceTitle = L"OES Web Server";

// Where a web server started without --dir keeps its web.conf and its site — `web` in the program folder.
ibString DefaultWebDir()
{
	wxFileName fn = wxFileName::DirName(ibProgramFolder());
	fn.AppendDir(wxT("web"));
	return fn.GetPath();
}

// A port from the command line — false, said, when it is not one.
bool ReadPort(const wxCmdLineParser& parser, const ibString& option, std::optional<std::uint16_t>& port)
{
	long number = 0;
	if (!parser.Found(option, &number))
		return true;
	if (number < 0 || number > 65535) {
		ibWebServerSay(ibJournalMark::Error, ibT("--%s=%ld is not a port"), option, number);
		return false;
	}
	port = static_cast<std::uint16_t>(number);
	return true;
}

// The publication the command line names — a file base's folder or a server's base; false, said, when it names both.
bool ReadPublication(const wxCmdLineParser& parser, ibWebConfig& config)
{
	ibWebPublication publication;
	// wxCmdLineParser's own: it writes what it found into wx strings.
	wxString file, server, value;
	const bool isFile = parser.Found(wxT("file"), &file);
	const bool isServer = parser.Found(wxT("server"), &server);
	if (isFile && isServer) {
		ibWebServerSay(ibJournalMark::Error, ibT("--file and --server name a publication each - web.conf holds more than one"));
		return false;
	}
	if (!isFile && !isServer)
		return true;

	if (isFile) {
		wxFileName folder = wxFileName::DirName(file);
		folder.MakeAbsolute();
		publication.m_kind = ibT("firebird");
		publication.m_directory = folder.GetPath();
		publication.m_name = folder.GetDirCount() > 0 ? ibString(folder.GetDirs().Last()) : ibString();
		if (parser.Found(wxT("locale"), &value))
			publication.m_locale = value;
		publication.m_debug = parser.Found(wxT("debug"));
	}
	else {
		ibString host, base;
		int port = 0;
		bool secure = false;
		publication.m_kind = ibT("server");
		publication.m_address = server;
		if (ibProtocolConnectionServer::ParseAddress(server, host, port, base, secure))
			publication.m_name = base;
		if (parser.Found(wxT("trusted"), &value)) {
			wxFileName file(value);
			file.MakeAbsolute();
			publication.m_trusted = file.GetFullPath();
		}
	}
	if (parser.Found(wxT("name"), &value))
		publication.m_name = value;
	config.m_publications.push_back(publication);
	return true;
}

// THE RUN — web.conf read, the command line over it, served until told to stop: its exit code.
int Serve(const wxCmdLineParser& parser, const wxString& folder)
{
	// wxCmdLineParser's own: it writes what it found into wx strings.
	wxString value;
	ibWebConfig config;
	ibString error;
	if (!config.Read(folder, error)) {
		ibWebServerSay(ibJournalMark::Error, ibT("%s"), error);
		return 1;
	}
	if (parser.Found(wxT("host"), &value))
		config.m_host = value;
	if (parser.Found(wxT("manifest"), &value))
		config.m_manifest = value;
	parser.Found(wxT("owner"), &config.m_owner);
	if (!ReadPort(parser, ibT("port"), config.m_httpPort) || !ReadPort(parser, ibT("https-port"), config.m_httpsPort)
		|| !ReadPublication(parser, config))
		return 1;

#ifdef __WXMSW__
	::DisableProcessWindowsGhosting();
#endif

	return ibWebServer(config).Run();
}

} // namespace

int main(int argc, char** argv)
{
	wxApp::CheckBuildOptions(WX_BUILD_OPTIONS_SIGNATURE, "webserver");

	// wxInitializer + ibCrashGuard::Install, in one line — a file base's engine runs in this process.
	ibOesConsoleBoot boot(ibT("webserver"), argc, argv);
	if (!boot.IsOk()) {
		std::fprintf(stderr, "Failed to initialize the wxWidgets library, aborting.");
		return -1;
	}

	wxCmdLineParser parser(s_cmdLineDesc, argc, argv);
	if (parser.Parse() != 0)
		return 1;

	// What the server says, and every warning and error, is what its console shows — a service has none; the running
	// commentary is the journal file's.
	const bool service = parser.Found(wxT("service"));
	if (!service)
		ibTechJournal::EchoToStderr();

	// wxCmdLineParser's own: it writes what it found into wx strings.
	wxString folder = DefaultWebDir();
	parser.Found(wxT("dir"), &folder);

	// INSTALLED OR REMOVED AS A SERVICE — an administrator's; nothing is served.
	ibString error;
	const bool install = parser.Found(wxT("install"));
	if (install || parser.Found(wxT("uninstall"))) {
		const bool done = install
			? ibSystemService::Install(kServiceName, kServiceTitle, ibT("Serves the bases of web.conf to browsers"),
				folder, error)
			: ibSystemService::Uninstall(kServiceName, error);
		if (!done)
			ibWebServerSay(ibJournalMark::Error, ibT("%s"), error);
		else if (install)
			ibWebServerSay(ibJournalMark::Info, ibT("installed as the service '%s', for %s"), kServiceName,
				ibString(folder));
		else
			ibWebServerSay(ibJournalMark::Info, ibT("the service '%s' removed"), kServiceName);
		return done ? 0 : 1;
	}

	// UNDER THE SERVICE MANAGER — its stop is the one Ctrl+C makes, and the run's exit code is said to it, however the
	// run ends.
	if (service && !ibSystemService::Connect(kServiceName, ibCrashGuard::MarkStopRequested, error)) {
		ibWebServerSay(ibJournalMark::Error, ibT("%s"), error);
		return 1;
	}
	const int code = Serve(parser, folder);
	ibSystemService::Disconnect(code);
	return code;
}
