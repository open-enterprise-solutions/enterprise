#include "appData.h"

#include <wx/cmdline.h>
#include <wx/utils.h>   // wxLaunchDefaultBrowser, wxYieldIfNeeded

#include "core/diagnostics/journal.h"
#include "core/fileSystem.h"   // the binary next to this one — RunApplication
#include "core/launchTicket.h"   // the passwords handed on stdin — OnCmdLineParsed
#include "core/localization/dictionary.h"   // ibDictionary::GetProcessLanguage — the base's language, RunApplication
#include "core/diagnostics/crashGuard.h"   // CurrentPidPortable — whom a debug run goes with
#include "core/startProcess.h"   // ibStartWebServer

#include "frmclient/backend/mcp/mcpServer.h"
#include "frmclient/mainFrame/mainFrame.h"

bool ibApplicationData::StudioMode() const
{
	const ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	return frame != nullptr && frame->GetMode() == ibProtocol::ibLogin::ibMode::Studio;
}

long ibApplicationData::RunApplication(const ibString& strAppName, bool searchDebug, bool useManifest) const
{
	// Resolve the binary next to this one, as the engine's (ibExecutablePath): a bare name is looked up on PATH and in the
	// working directory, and it is in neither; on macOS it is inside its bundle. Quoted because a resolved path can
	// contain a space and wxExecute splits on those.
	ibString executeCmd = ibT('"') + ibExecutablePath(strAppName) + ibT('"');

	// THE LOCALE IT RUNS IN — the one asked for (--locale), else the base's: the desktop's passed its host's
	// (ibApplicationHost::GetLocaleName) whether or not it was asked for one; here the language the login answered
	// (ibLogin::Locale), the process's since. Neither — none passed, the program settles its own.
	const ibString locale = !m_strLocale.IsEmpty() ? m_strLocale : ibDictionary::GetProcessLanguage();

	// THE WEB SERVER publishes this base — the application server's, or the file base with its debugger — and the
	// browser opens its page once the server says where it is; a login is the browser's. A base on a DBMS server is no
	// publication of it (webserver/webServer.h).
	if (useManifest) {
		if (!m_strAddress.IsEmpty()) {
			executeCmd += ibString::Format(ibT(" --server=\"%s\""), m_strAddress);
			if (!m_strTrusted.IsEmpty())
				executeCmd += ibString::Format(ibT(" --trusted=\"%s\""), m_strTrusted);
		}
		else if (!m_strFile.IsEmpty()) {
			executeCmd += ibString::Format(ibT(" --file=\"%s\""), m_strFile);
			if (searchDebug)
				executeCmd += ibString::Format(ibT(" --debug --owner=%u"), ibCrashGuard::CurrentPidPortable());   // a debug run goes with whoever debugs it
		}
		else {
			ibJournalWarning(ibT("process"), ibT("%s publishes a file base or a base of an application server, not one on a DBMS server"),
				strAppName);
			return 0;
		}
		if (!locale.IsEmpty())
			executeCmd += ibString::Format(ibT(" --locale=%s"), locale);

		ibString url;
		const long pid = ibStartWebServer(executeCmd, url, []() { wxYieldIfNeeded(); });
		if (!url.IsEmpty())
			wxLaunchDefaultBrowser(url);
		return pid;
	}

	// THE BASE THIS ONE OPENED, as the engine's built it from the connection it held — the fields, not this process's
	// command line: a base the person picked (the folder dialog) is on none. Quoted, for the same reason the binary is.
	if (!m_strAddress.IsEmpty()) {
		executeCmd += ibString::Format(ibT(" --address=\"%s\""), m_strAddress);
		if (!m_strTrusted.IsEmpty())
			executeCmd += ibString::Format(ibT(" --trusted=\"%s\""), m_strTrusted);
	}
	else if (m_strFile.IsEmpty()) {
		if (!m_strServer.IsEmpty())
			executeCmd += ibString::Format(ibT(" --server=%s"), m_strServer);
		if (!m_strPort.IsEmpty())
			executeCmd += ibString::Format(ibT(" --dbport=%s"), m_strPort);
		if (!m_strDatabase.IsEmpty())
			executeCmd += ibString::Format(ibT(" --db=%s"), m_strDatabase);
		if (!m_strUser.IsEmpty())
			executeCmd += ibString::Format(ibT(" --user=%s"), m_strUser);
		if (!m_strPassword.IsEmpty())
			executeCmd += ibString::Format(ibT(" --password=%s"), m_strPassword);
	}
	else {
		executeCmd += ibString::Format(ibT(" --file=\"%s\""), m_strFile);
	}

	if (searchDebug)
		executeCmd += ibT(" --debug");

	if (!m_strIBUser.IsEmpty())
		executeCmd += ibString::Format(ibT(" --ibuser=%s"), m_strIBUser);
	if (!m_strIBPassword.IsEmpty())
		executeCmd += ibString::Format(ibT(" --ibpwd=%s"), m_strIBPassword);
	if (!locale.IsEmpty())
		executeCmd += ibString::Format(ibT(" --locale=%s"), locale);

	return wxExecute(executeCmd);
}

void ibApplicationData::OnInitCmdLine(wxCmdLineParser& parser)
{
	parser.AddOption(wxT("address"), wxT("address"), "Application server: oes://server[:port]/<base>, oess:// over TLS; or a web server's publication: http(s)://server[:port]/<base>/", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("trusted"), wxT("trusted"), "oess://: the authorities trusted, a PEM file (default: the system's store)", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("file"),   wxT("file"),     "Database file path",      wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("srv"),    wxT("server"),   "Database server address", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("p"),      wxT("dbport"),   "Database server port",    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("db"),     wxT("db"),       "Database name",           wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("usr"),    wxT("user"),     "Database user",           wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("pwd"),    wxT("password"), "Database password",       wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("ib_usr"), wxT("ibuser"),   "IB user",                 wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("ib_pwd"), wxT("ibpwd"),    "IB password",             wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("lc"),     wxT("locale"),   "UI locale",               wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
}

void ibApplicationData::OnCmdLineParsed(const wxCmdLineParser& parser)
{
	// wxCmdLineParser's own: it writes what it found into a wx string, handed on to the fields.
	const auto found = [&parser](const wxString& name, ibString& value) {
		wxString text;
		if (parser.Found(name, &text))
			value = text;
	};

	found(wxT("address"), m_strAddress);
	found(wxT("trusted"), m_strTrusted);

	found(wxT("file"), m_strFile);

	found(wxT("srv"), m_strServer);
	found(wxT("p"), m_strPort);
	found(wxT("db"), m_strDatabase);
	found(wxT("usr"), m_strUser);
	found(wxT("pwd"), m_strPassword);

	found(wxT("ib_usr"), m_strIBUser);
	found(wxT("ib_pwd"), m_strIBPassword);

	ibLaunchSecrets line;
	line.m_dbUser = m_strUser;
	line.m_dbPassword = m_strPassword;
	line.m_ibUser = m_strIBUser;
	line.m_ibPassword = m_strIBPassword;
	ibApplyLaunchSecrets(line, parser.Found(wxT("pwd")), parser.Found(wxT("ib_pwd")));
	m_strUser = line.m_dbUser;
	m_strPassword = line.m_dbPassword;
	m_strIBUser = line.m_ibUser;
	m_strIBPassword = line.m_ibPassword;

	found(wxT("lc"), m_strLocale);
}

namespace {

// THE PERSON'S ASSISTANT ACCESS, as its schema showed it last — a page open over it reads that, not the server again.
ibMcpServer s_mcpServer;

}

ibMcpServer* ibApplicationInstance::GetMcpServer()
{
	// The schema says whether the person may have it (Allowed): in the application their roles say — refused, and said
	// to nobody. Allowed already — what was received stands.
	if (!s_mcpServer.IsAllowed())
		s_mcpServer.Receive();
	return s_mcpServer.IsAllowed() ? &s_mcpServer : nullptr;
}

ibMcpServer* ibApplicationInstance::GetMcpServer(const ibProtocolNode& shown)
{
	s_mcpServer.Receive(shown);
	return s_mcpServer.IsAllowed() ? &s_mcpServer : nullptr;
}

void ibApplicationInstance::StopMcpServer()
{
	s_mcpServer.Stop();
}
