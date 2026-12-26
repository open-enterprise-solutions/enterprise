#ifndef _FRMCLIENT_APP_H_
#define _FRMCLIENT_APP_H_

// ibAppClient — the thin client's program: the workspace and the studio.
//
// Both open a base the same way — an application server by its address, a file base, a file base on a DBMS server —
// and log somebody in, so both read their command line here, into appData (frmclient/backend/appData.h): the options
// that name the base and who logs in, and the passwords handed on stdin (core/launchTicket.h) — the launcher's way of
// giving them, as every process of the machine can read a password on the command line (the journal says the flag
// was there). An option of one program only is that program's, added in its own override around this one (the
// workspace's --debug).
//
// Header-only, as ibWxApp under it is: every method body is inline, made in the program that derives from it.

#include <wx/cmdline.h>

#include "deskgui/app.h"                 // ibWxApp — the journal and the dumps, the machine's appearance, the refusals said
#include "core/launchTicket.h"           // ibApplyLaunchSecrets — the passwords handed on stdin
#include "frmclient/backend/appData.h"   // the base it opens — held there, as the engine's appData held it

class ibAppClient : public ibWxApp {
public:

#if wxUSE_CMDLINE_PARSER
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override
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

		found(wxT("srv"), appData->m_strServer);
		found(wxT("p"), appData->m_strPort);
		found(wxT("db"), appData->m_strDatabase);
		found(wxT("usr"), appData->m_strUser);
		found(wxT("pwd"), appData->m_strPassword);

		found(wxT("ib_usr"), appData->m_strIBUser);
		found(wxT("ib_pwd"), appData->m_strIBPassword);

		ibLaunchSecrets line;
		line.m_dbUser = appData->m_strUser;
		line.m_dbPassword = appData->m_strPassword;
		line.m_ibUser = appData->m_strIBUser;
		line.m_ibPassword = appData->m_strIBPassword;
		ibApplyLaunchSecrets(line, parser.Found(wxT("pwd")), parser.Found(wxT("ib_pwd")));
		appData->m_strUser = line.m_dbUser;
		appData->m_strPassword = line.m_dbPassword;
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
};

#endif
