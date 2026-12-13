////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the studio's application
////////////////////////////////////////////////////////////////////////////

#include "mainApp.h"

#include <memory>

#include <wx/cmdline.h>
#include <wx/dirdlg.h>
#include <wx/image.h>
#include "deskgui/univ/messageDialog.h"
#include <wx/stdpaths.h>

#include "frmclient/artProvider/splash/splashLogo.h"   // the splash's picture, the desktop's
#include "frmclient/backend/appData.h"                 // the base it opens — held there, as the engine's appData held it
#include "frmclient/backend/backend_picture.h"         // ibBackendPicture::GetImageFromSvg — the splash, a picture in the source
#include "protocol/connectionFile.h"
#include "protocol/connectionServer.h"

#include "mainFrame/mainFrameStudio.h"
#include "mainFrame/debugger/debugClientImpl.h"

#include "core/diagnostics/leakTracker.h"
#include "core/launchTicket.h"

IB_LEAK_TRACKER_ARM();

wxIMPLEMENT_APP(ibAppStudio);

#if wxUSE_CMDLINE_PARSER

void ibAppStudio::OnInitCmdLine(wxCmdLineParser& parser)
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

	wxApp::OnInitCmdLine(parser);
}

bool ibAppStudio::OnCmdLineParsed(wxCmdLineParser& parser)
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

	// The launcher hands the passwords over on stdin (core/launchTicket.h), to the studio as to the client.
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

	return wxApp::OnCmdLineParsed(parser);
}

#endif

bool ibAppStudio::DoOnInit()
{
	// The journal, the dumps and the machine's appearance are the base's (ibWxApp::OnInit, deskgui/app.h), set
	// before this runs — as every application of the platform has them.

	// THE COMMAND LINE FIRST, then the connection: wx calls OnExit only after an OnInit that succeeded, so nothing is
	// opened before a refusal here could leave it behind (the coderunner exit crash, 2026-10-07).
	if (!wxApp::OnInit())
		return false;

	wxInitAllImageHandlers();

	// NO BASE NAMED — the desktop designer's: the person picks the folder of a file base, which is made there when
	// there is none yet.
	if (appData->m_strAddress.IsEmpty() && appData->m_strFile.IsEmpty() && appData->m_strServer.IsEmpty()) {
		wxDirDialog dlg(nullptr, _("Select application database folder"),
			wxStandardPaths::Get().GetDocumentsDir(),
			wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST | wxDD_NEW_DIR_BUTTON);
		if (dlg.ShowModal() != wxID_OK)
			return false;
		appData->m_strFile = dlg.GetPath();
	}

	// THE SPLASH — the desktop's (designer/mainApp.cpp): up while the base opens and the client logs in, gone with the
	// main window shown — or before a refusal is said, which it would stand over.
	const auto splashDestroy = [](wxSplashScreen* shown) { shown->Destroy(); };
	std::unique_ptr<wxSplashScreen, decltype(splashDestroy)> splash(new ibProcessSplashScreen(wxBitmap(ibBackendPicture::GetImageFromSvg(s_splashLogo_svg, s_splashLogoSize)),
		wxSPLASH_CENTRE_ON_SCREEN, -1, nullptr, -1, wxDefaultPosition, wxDefaultSize, wxBORDER_SIMPLE), splashDestroy);

	std::unique_ptr<ibProtocolConnection> connection;
	ibString error;

	if (!appData->m_strAddress.IsEmpty()) {
		// An application server — over its port.
		auto server = std::make_unique<ibProtocolConnectionServer>();
		if (!server->Open(appData->m_strAddress, appData->m_strTrusted, error)) {
			splash.reset();
			ibMessageBox(error, _("OES Application Studio - startup error"), wxOK | wxICON_ERROR);
			return false;
		}
		connection = std::move(server);
	}
	else if (!appData->m_strFile.IsEmpty() || (!appData->m_strServer.IsEmpty() && !appData->m_strDatabase.IsEmpty())) {
		// A file base — opened in this process, by the library that brings the server in; the studio's is made
		// where there is none yet, as the desktop designer made it.
		ibProtocolNode request;
		request.SetValue(ibProtocol::ibFileBase::Locale, appData->m_strLocale)
			.SetValue(ibProtocol::ibFileBase::Create, true);
		if (!appData->m_strFile.IsEmpty()) {
			request.SetValue(ibProtocol::ibFileBase::Directory, appData->m_strFile);
		}
		else {
			request.SetValue(ibProtocol::ibFileBase::Server, appData->m_strServer)
				.SetValue(ibProtocol::ibFileBase::Port, appData->m_strPort)
				.SetValue(ibProtocol::ibFileBase::User, appData->m_strUser)
				.SetValue(ibProtocol::ibFileBase::Password, appData->m_strPassword)
				.SetValue(ibProtocol::ibFileBase::Database, appData->m_strDatabase);
		}
		auto file = std::make_unique<ibProtocolConnectionFile>();
		if (!file->Open(request.Write(), error)) {
			splash.reset();
			ibMessageBox(error + wxT("\n\n") + (appData->m_strFile.IsEmpty()
				? appData->m_strServer + wxT(" / ") + appData->m_strDatabase : appData->m_strFile),
				_("OES Application Studio - startup error"), wxOK | wxICON_ERROR);
			return false;
		}
		connection = std::move(file);
	}
	else {
		splash.reset();
		ibMessageBox(
			_("Cannot start appstudio.exe - no infobase specified.\n\n"
			  "Provide one of:\n"
			  "  --address=oes://<server>[:port]/<base>   (an application server; oess:// over TLS)\n"
			  "  --address=http(s)://<server>[:port]/<base>/   (a web server's publication, its link)\n"
			  "  --file=<path>          (Firebird embedded / SQLite file)\n"
			  "  --server=<host> --db=<name> [--dbport=...] [--user=...] [--password=...]"),
			_("OES Application Studio"),
			wxOK | wxICON_ERROR
		);
		return false;
	}

	// The window holds the client from here: it logs in as it is shown, and a refused start takes it down again —
	// the communicator with it, and a file base's connection closes the base.
	auto* frame = new ibFrontendMainFrameStudio(
		std::make_unique<ibCommunicator>(std::move(connection)), appData->m_strIBUser, appData->m_strIBPassword);
	if (!frame->Show()) {
		frame->Destroy();
		return false;
	}

	// The studio's bridge onto its debugger, as the desktop's wired it after its login — the frame made the debugger
	// as it logged in (Show).
	ibDebuggerClientBridge::SetDebuggerClientBridge(
		new ibDebuggerClientBridgeStudio);
	return true;
}
