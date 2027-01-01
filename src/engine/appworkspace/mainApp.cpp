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
#include "frmclient/backend/appData.h"                 // the base it opens — read there from the command line (ibAppClient)
#include "frmclient/backend/backend_picture.h"         // ibBackendPicture::GetImageFromSvg — the splash, a picture in the source

#include "mainFrame/mainFrameWorkspace.h"

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

wxIMPLEMENT_APP(ibAppWorkspace);

#if wxUSE_CMDLINE_PARSER

void ibAppWorkspace::OnInitCmdLine(wxCmdLineParser& parser)
{
	parser.AddSwitch(wxT("debug"),  wxT("debug"),    "Enable debug attach.",    wxCMD_LINE_VAL_NONE);

	ibAppClient::OnInitCmdLine(parser);
}

bool ibAppWorkspace::OnCmdLineParsed(wxCmdLineParser& parser)
{
	m_debugEnable = parser.FoundSwitch(wxT("debug")) == wxCMD_SWITCH_ON;

	return ibAppClient::OnCmdLineParsed(parser);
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
	// main window shown — or before a refusal is said, which it would stand over. The platform's picture till the base is
	// reached, the application's own from then on, when it has one (the window's OnConnected).
	const auto splashDestroy = [](ibProcessSplashScreen* shown) { shown->Destroy(); };
	std::unique_ptr<ibProcessSplashScreen, decltype(splashDestroy)> splash(new ibProcessSplashScreen(wxBitmap(ibBackendPicture::GetImageFromSvg(s_splashLogo_svg, s_splashLogoSize)),
		wxSPLASH_CENTRE_ON_SCREEN, -1, nullptr, -1, wxDefaultPosition, wxDefaultSize, wxBORDER_SIMPLE), splashDestroy);

	ibProtocolNode fileBase;
	fileBase.SetValue(ibProtocol::ibFileBase::Debug, m_debugEnable);
	ibString error;
	std::unique_ptr<ibProtocolConnection> connection = OpenConnection(fileBase, error);
	if (connection == nullptr) {
		splash.reset();
		ibMessageBox(error, _("OES Application Workspace - startup error"), wxOK | wxICON_ERROR);
		return false;
	}

	// The window holds the client from here: it logs in as it is shown, and a refused start takes it down again —
	// the communicator with it, and a file base's connection closes the base.
	auto* frame = new ibFrontendMainFrameWorkspace(
		std::make_unique<ibCommunicator>(std::move(connection)), *splash, appData->m_strIBUser, appData->m_strIBPassword);
	if (!frame->Show()) {
		frame->Destroy();
		return false;
	}
	return true;
}
