////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the testing application
////////////////////////////////////////////////////////////////////////////

#include "mainApp.h"

#include <memory>

#include <wx/cmdline.h>
#include <wx/image.h>
#include "deskgui/univ/messageDialog.h"

#include "mainFrame/mainFrameTesting.h"

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

wxIMPLEMENT_APP(ibAppTesting);

#if wxUSE_CMDLINE_PARSER

void ibAppTesting::OnInitCmdLine(wxCmdLineParser& parser)
{
	parser.AddSwitch(wxT("debug"), wxT("debug"), "Enable debug attach.", wxCMD_LINE_VAL_NONE);
	parser.AddOption(wxT("scenario"), wxT("scenario"), "Run this scenario at once, by its guid, its name or its file", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("person"), wxT("person"), "…as this user, by the guid or the name", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddSwitch(wxT("run"), wxT("run"), "Run the scenarios with no window and leave: 0 - all passed, 1 - not all, 2 - not run", wxCMD_LINE_VAL_NONE);
	parser.AddOption(wxT("folder"), wxT("folder"), "--run: the scenarios of this folder's .osc files (default: those attached to the base)", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("atonce"), wxT("at-once"), "--run: how many beside each other (default: one after another)", wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("report"), wxT("report"), "--run: the file the outcomes are written into as a sheet, by its extension: .xlsx, .pdf, .html ...", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);

	ibAppClient::OnInitCmdLine(parser);
}

bool ibAppTesting::OnCmdLineParsed(wxCmdLineParser& parser)
{
	m_debugEnable = parser.FoundSwitch(wxT("debug")) == wxCMD_SWITCH_ON;
	m_unattended = parser.FoundSwitch(wxT("run")) == wxCMD_SWITCH_ON;
	parser.Found(wxT("scenario"), &m_run.m_scenario);
	parser.Found(wxT("person"), &m_run.m_person);
	parser.Found(wxT("folder"), &m_run.m_folder);
	parser.Found(wxT("atonce"), &m_run.m_atOnce);
	parser.Found(wxT("report"), &m_run.m_report);

	return ibAppClient::OnCmdLineParsed(parser);
}

#endif

bool ibAppTesting::DoOnInit()
{
	// THE COMMAND LINE FIRST, then the connection, as the workspace has them (appworkspace/mainApp.cpp).
	if (!wxApp::OnInit())
		return false;

	wxInitAllImageHandlers();

	ibProtocolNode fileBase;
	fileBase.SetValue(ibProtocol::ibFileBase::Debug, m_debugEnable);
	ibString error;
	std::unique_ptr<ibProtocolConnection> connection = OpenConnection(fileBase, error);
	if (m_unattended) {
		if (connection == nullptr)
			ibUnattendedRun::Say(error);
		m_connection = std::move(connection);
		return true;   // …and it is run where a window's loop would be: the exit code is its answer
	}
	if (connection == nullptr) {
		ibMessageBox(error, _("OES Application Testing - startup error"), wxOK | wxICON_ERROR);
		return false;
	}

	// The window holds the client from here: it logs in as it is shown, and a refused start takes it down again.
	auto* frame = new ibFrontendMainFrameTesting(
		std::make_unique<ibCommunicator>(std::move(connection)), appData->m_strIBUser, appData->m_strIBPassword);
	if (!frame->Show()) {
		frame->Destroy();
		return false;
	}
	if (!m_run.m_scenario.IsEmpty())
		frame->RunScenario(m_run.m_scenario, m_run.m_person);
	return true;
}

int ibAppTesting::DoOnRun()
{
	return m_unattended ? m_run.Run(std::move(m_connection), appData->m_strIBUser, appData->m_strIBPassword) : ibAppClient::DoOnRun();
}
