#include "appData.h"

#include <wx/utils.h>   // wxLaunchDefaultBrowser, wxYieldIfNeeded

#include "core/diagnostics/journal.h"
#include "core/fileSystem.h"   // the binary next to this one — RunApplication
#include "core/launchTicket.h"   // ibStartProcess — the passwords on the child's stdin, RunApplication
#include "core/localization/dictionary.h"   // ibDictionary::GetProcessLanguage — the base's language, RunApplication
#include "core/diagnostics/crashGuard.h"   // CurrentPidPortable — whom a debug run goes with
#include "core/startProcess.h"   // ibStartWebServer

#include "frmclient/backend/mcp/mcpServer.h"
#include "frmclient/mainFrame/mainFrame.h"

ibApplicationData s_appData;

bool ibApplicationData::StudioMode() const
{
	const ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	return frame != nullptr && frame->GetMode() == ibProtocol::ibLogin::ibMode::Studio;
}

long ibApplicationData::RunApplication(const ibString& strAppName, bool searchDebug, bool useManifest, ibString* page,
	const ibString& options) const
{
	return RunApplication(strAppName, m_strIBUser, m_strIBPassword, searchDebug, useManifest, page, options);
}

long ibApplicationData::RunApplication(const ibString& strAppName, const ibString& strUserName, const ibString& strUserPassword,
	bool searchDebug, bool useManifest, ibString* page, const ibString& options) const
{
	// Resolve the binary next to this one, as the engine's (ibExecutablePath): a bare name is looked up on PATH and in the
	// working directory, and it is in neither; on macOS it is inside its bundle. Quoted because a resolved path can
	// contain a space and the command line is split on those.
	ibString executeCmd = ibT('"') + ibExecutablePath(strAppName) + ibT('"');

	// THE LOCALE IT RUNS IN — the one asked for (--locale), else the base's: the desktop's passed its host's
	// (ibApplicationHost::GetLocaleName) whether or not it was asked for one; here the language the login answered
	// (ibLogin::Locale), the process's since. Neither — none passed, the program settles its own.
	const ibString locale = !m_strLocale.IsEmpty() ? m_strLocale : ibDictionary::GetProcessLanguage();

	// THE WEB SERVER publishes this base — the application server's, or the file base with its debugger — and says where
	// its page is; a login is the browser's (webserver/webServer.h).
	if (useManifest) {
		if (!m_strAddress.IsEmpty()) {
			executeCmd += ibString::Format(ibT(" --server=\"%s\""), m_strAddress);
			if (!m_strTrusted.IsEmpty())
				executeCmd += ibString::Format(ibT(" --trusted=\"%s\""), m_strTrusted);
		}
		else {
			executeCmd += ibString::Format(ibT(" --file=\"%s\""), m_strFile);
			if (searchDebug)
				executeCmd += ibString::Format(ibT(" --debug --owner=%u"), ibCrashGuard::CurrentPidPortable());   // a debug run goes with whoever debugs it
		}
		if (!locale.IsEmpty())
			executeCmd += ibString::Format(ibT(" --locale=%s"), locale);

		ibString url;
		const long pid = ibStartWebServer(executeCmd, url, []() { wxYieldIfNeeded(); });
		if (page != nullptr)
			*page = url;
		return pid;
	}

	// WHO COMES IN goes on the child's stdin, as the launcher hands a password (core/launchTicket.h): every process of the
	// machine can read a command line, and the child's journal would say a password flag was on it. The name with it: one
	// an assistant gave is a server's word here, and a quote in it would have begun an option of its own.
	ibLaunchSecrets secrets;
	secrets.m_ibUser = strUserName;
	secrets.m_ibPassword = strUserPassword;

	// THE BASE THIS ONE OPENED, as the engine's built it from the connection it held — the fields, not this process's
	// command line: a base the person picked (the folder dialog) is on none. Quoted, for the same reason the binary is.
	if (!m_strAddress.IsEmpty()) {
		executeCmd += ibString::Format(ibT(" --address=\"%s\""), m_strAddress);
		if (!m_strTrusted.IsEmpty())
			executeCmd += ibString::Format(ibT(" --trusted=\"%s\""), m_strTrusted);
	}
	else {
		executeCmd += ibString::Format(ibT(" --file=\"%s\""), m_strFile);
	}

	if (searchDebug)
		executeCmd += ibT(" --debug");

	if (!locale.IsEmpty())
		executeCmd += ibString::Format(ibT(" --locale=%s"), locale);

	if (!options.IsEmpty())
		executeCmd += ibT(' ') + options;

	return ibStartProcess(executeCmd, secrets);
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
