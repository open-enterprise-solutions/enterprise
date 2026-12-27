#include "appClusterConsole.h"

#include <wx/cmdline.h>

#include "core/fileConfig.h"            // ibFileConfig — backend.conf, read
#include "core/fileSystem.h"            // ibBackendConfPath — where it is
#include "core/localization/locale.h"   // ibSetProcessLocale — the process's language

#include "consoleFrame.h"

#include "core/diagnostics/leakTracker.h"

IB_LEAK_TRACKER_ARM();

wxIMPLEMENT_APP(ibAppClusterConsole);

#if wxUSE_CMDLINE_PARSER

void ibAppClusterConsole::OnInitCmdLine(wxCmdLineParser& parser)
{
	parser.AddOption(wxT("d"), wxT("dir"), "Server folder of this machine's cluster to open: added to the list when it is not there",
		wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	ibWxApp::OnInitCmdLine(parser);
}

bool ibAppClusterConsole::OnCmdLineParsed(wxCmdLineParser& parser)
{
	parser.Found(wxT("dir"), &m_folder);
	return ibWxApp::OnCmdLineParsed(parser);
}

#endif

bool ibAppClusterConsole::DoOnInit()
{
	if (!wxApp::OnInit())
		return false;
	wxInitAllImageHandlers();

	// Its language is the platform's own here, as the launcher's: it holds no base to take one from.
	ibSetProcessLocale(ibFileConfig(ibBackendConfPath()).Read(ibT("Locale")));

	m_io = std::make_unique<ibIoThreads>();
	(new ibConsoleFrame(*m_io, m_folder))->Show();
	return true;
}

int ibAppClusterConsole::OnExit()
{
	m_io.reset();   // after the frame: its connections are carried by it
	return ibWxApp::OnExit();
}
