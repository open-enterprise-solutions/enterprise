#ifndef _FRMCLIENT_APP_H_
#define _FRMCLIENT_APP_H_

// ibAppClient — the thin client's program: the workspace and the studio.
//
// Both open a base the same way — a base of an application server by its address, or a file base — and log somebody in,
// so both read their command line here, into appData (frmclient/backend/appData.h): the options that name the base and
// who logs in, and the password handed on stdin (core/launchTicket.h) — the launcher's way of giving it, as every
// process of the machine can read a password on the command line (the journal says the flag was there). An option of
// one program only is that program's, added in its own override around this one (the workspace's --debug).
//
// ⚠ A DBMS IS NEVER OPENED FROM HERE (Max, 2026-12-27: "it is not safe"). A base on one is an application server's: its
// address and its password are the server's alone, never a person's machine's.
//
// Header-only, as ibWxApp under it is: every method body is inline, made in the program that derives from it.

#include <wx/cmdline.h>

#include "deskgui/app.h"                 // ibWxApp — the journal and the dumps, the machine's appearance, the refusals said
#include "core/launchTicket.h"           // ibApplyLaunchSecrets — the passwords handed on stdin
#include "frmclient/backend/appData.h"   // the base it opens — held there, as the engine's appData held it
#include "protocol/connectionFile.h"
#include "protocol/connectionServer.h"
#include "protocol/protocolNode.h"

class ibAppClient : public ibWxApp {
public:

#if wxUSE_CMDLINE_PARSER
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override
	{
		parser.AddOption(wxT("address"), wxT("address"), "Application server: oes://server[:port]/<base>, oess:// over TLS; or a web server's publication: http(s)://server[:port]/<base>/", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
		parser.AddOption(wxT("trusted"), wxT("trusted"), "oess://: the authorities trusted, a PEM file (default: the system's store)", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
		parser.AddOption(wxT("file"),   wxT("file"),     "Database file path",      wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
		parser.AddOption(wxT("ib_usr"), wxT("ibuser"),   "IB user",                 wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
		parser.AddOption(wxT("ib_pwd"), wxT("ibpwd"),    "IB password",             wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
		parser.AddOption(wxT("lc"),     wxT("locale"),   "UI locale",               wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
		parser.AddOption(wxT("mcp"),    wxT("mcp-port"), "The assistant's access on at this port, for this run (default: as its settings say)", wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL);

		wxApp::OnInitCmdLine(parser);
	}

	virtual bool OnCmdLineParsed(wxCmdLineParser& parser) override
	{
		// wxCmdLineParser's own: it writes what it found into a wx string, handed on to the application's data.
		const auto found = [&parser](const wxString& name, ibString& value) {
			wxString text;
			if (parser.Found(name, &text))
				value = text;
		};

		found(wxT("address"), appData->m_strAddress);
		found(wxT("trusted"), appData->m_strTrusted);

		found(wxT("file"), appData->m_strFile);

		found(wxT("ib_usr"), appData->m_strIBUser);
		found(wxT("ib_pwd"), appData->m_strIBPassword);

		ibLaunchSecrets line;
		line.m_ibUser = appData->m_strIBUser;
		line.m_ibPassword = appData->m_strIBPassword;
		ibApplyLaunchSecrets(line, parser.Found(wxT("ib_pwd")));
		appData->m_strIBUser = line.m_ibUser;
		appData->m_strIBPassword = line.m_ibPassword;

		found(wxT("lc"), appData->m_strLocale);

		long mcpPort = 0;
		if (parser.Found(wxT("mcp"), &mcpPort)) {
			if (mcpPort <= 0 || mcpPort > 65535) {
				wxLogError(_("--mcp-port: %ld is not a port."), mcpPort);
				return false;
			}
			appData->m_mcpPort = static_cast<unsigned short>(mcpPort);
		}

		return wxApp::OnCmdLineParsed(parser);
	}
#endif // wxUSE_CMDLINE_PARSER

protected:

	// THE BASE NAMED, OPENED — an application server over its port, or a file base in this process, by the library that brings the
	// server in. `fileBase` — what the program asks of a file base (ibProtocol::ibFileBase); its folder and the locale are put
	// in here. Null — not opened, and `error` is what the person is told.
	std::unique_ptr<ibProtocolConnection> OpenConnection(ibProtocolNode fileBase, ibString& error) const
	{
		if (!appData->m_strAddress.IsEmpty()) {
			auto server = std::make_unique<ibProtocolConnectionServer>();
			if (!server->Open(appData->m_strAddress, appData->m_strTrusted, error))
				return nullptr;
			return server;
		}
		if (!appData->m_strFile.IsEmpty()) {
			fileBase.SetValue(ibProtocol::ibFileBase::Locale, appData->m_strLocale)
				.SetValue(ibProtocol::ibFileBase::Directory, appData->m_strFile);
			auto file = std::make_unique<ibProtocolConnectionFile>();
			if (!file->Open(fileBase.Write(), error)) {
				error << wxT("\n\n") << appData->m_strFile;
				return nullptr;
			}
			return file;
		}
		error = wxString::Format(_("Cannot start %s - no infobase specified.\n\n"
			"Provide one of:\n"
			"  --address=oes://<server>[:port]/<base>   (an application server; oess:// over TLS)\n"
			"  --address=http(s)://<server>[:port]/<base>/   (a web server's publication, its link)\n"
			"  --file=<folder>        (a file base)"), GetExeName());
		return nullptr;
	}
};

#endif
