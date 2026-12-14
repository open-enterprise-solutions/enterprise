////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the workspace's application
////////////////////////////////////////////////////////////////////////////

#include "mainApp.h"

#include <memory>

#include <wx/cmdline.h>
#include <wx/image.h>
#include "deskgui/univ/messageDialog.h"

#include "frmclient/artProvider/splash/splashLogo.h"   // the splash's picture, the desktop's
#include "frmclient/backend/appData.h"                 // the base it opens — read there from the command line, the studio's too
#include "frmclient/backend/backend_picture.h"         // ibBackendPicture::GetImageFromSvg — the splash, a picture in the source
#include "protocol/connectionFile.h"
#include "protocol/connectionServer.h"

#include "mainFrame/mainFrameWorkspace.h"

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

wxIMPLEMENT_APP(ibAppWorkspace);

#if wxUSE_CMDLINE_PARSER

void ibAppWorkspace::OnInitCmdLine(wxCmdLineParser& parser)
{
	appData->OnInitCmdLine(parser);
	parser.AddSwitch(wxT("debug"),  wxT("debug"),    "Enable debug attach.",    wxCMD_LINE_VAL_NONE);

	wxApp::OnInitCmdLine(parser);
}

bool ibAppWorkspace::OnCmdLineParsed(wxCmdLineParser& parser)
{
	appData->OnCmdLineParsed(parser);

	m_debugEnable = parser.FoundSwitch(wxT("debug")) == wxCMD_SWITCH_ON;

	return wxApp::OnCmdLineParsed(parser);
}

#endif

bool ibAppWorkspace::DoOnInit()
{
	// The journal, the dumps and the machine's appearance are the base's (ibWxApp::OnInit, deskgui/app.h), set
	// before this runs — as every application of the platform has them.

	// THE COMMAND LINE FIRST, then the connection: wx calls OnExit only after an OnInit that succeeded, so nothing is
	// opened before a refusal here could leave it behind (the coderunner exit crash, 2026-10-07).
	if (!wxApp::OnInit())
		return false;

	wxInitAllImageHandlers();

	// THE SPLASH — the desktop's (enterprise/mainApp.cpp): up while the base opens and the client logs in, gone with the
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
			ibMessageBox(error, _("OES Application Workspace - startup error"), wxOK | wxICON_ERROR);
			return false;
		}
		connection = std::move(server);
	}
	else if (!appData->m_strFile.IsEmpty() || (!appData->m_strServer.IsEmpty() && !appData->m_strDatabase.IsEmpty())) {
		// A file base — opened in this process, by the library that brings the server in.
		ibProtocolNode request;
		request.SetValue(ibProtocol::ibFileBase::Locale, appData->m_strLocale)
			.SetValue(ibProtocol::ibFileBase::Debug, m_debugEnable);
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
			ibMessageBox(error + wxT("\n\n") + (appData->m_strFile.IsEmpty() ? appData->m_strServer + wxT(" / ") + appData->m_strDatabase : appData->m_strFile),
				_("OES Application Workspace - startup error"), wxOK | wxICON_ERROR);
			return false;
		}
		connection = std::move(file);
	}
	else {
		splash.reset();
		ibMessageBox(
			_("Cannot start appworkspace.exe - no infobase specified.\n\n"
			  "Provide one of:\n"
			  "  --address=oes://<server>[:port]/<base>   (an application server; oess:// over TLS)\n"
			  "  --address=http(s)://<server>[:port]/<base>/   (a web server's publication, its link)\n"
			  "  --file=<path>          (Firebird embedded / SQLite file)\n"
			  "  --server=<host> --db=<name> [--dbport=...] [--user=...]"),
			_("OES Application Workspace"),
			wxOK | wxICON_ERROR
		);
		return false;
	}

	// The window holds the client from here: it logs in as it is shown, and a refused start takes it down again —
	// the communicator with it, and a file base's connection closes the base.
	auto* frame = new ibFrontendMainFrameWorkspace(
		std::make_unique<ibCommunicator>(std::move(connection)), appData->m_strIBUser, appData->m_strIBPassword);
	if (!frame->Show()) {
		frame->Destroy();
		return false;
	}
	return true;
}
