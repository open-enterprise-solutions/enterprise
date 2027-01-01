#ifndef _MAIN_TESTING_APP_H__
#define _MAIN_TESTING_APP_H__

#include "frmclient/app.h"             // ibAppClient — the thin client's program: its command line, the passwords on stdin
#include "unattendedRun.h"             // the scenarios run with no window

// THE TESTING APPLICATION — a thin client as the workspace and the studio are: it opens a base and logs somebody in, and
// what it shows is the scenarios attached to the base (mainFrame/mainFrameTesting.h). What a scenario writes is the server's to
// take back; this program only asks for the runs and shows how they came out.
class ibAppTesting : public ibAppClient {
public:

	virtual wxString GetExeName() const override { return wxT("apptesting"); }
	virtual bool DoOnInit() override;
	virtual int DoOnRun() override;

#if wxUSE_CMDLINE_PARSER
	// ibAppClient's, and --debug, --scenario, --person; --run with --folder, --at-once, --report
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override;
	virtual bool OnCmdLineParsed(wxCmdLineParser& parser) override;
#endif // wxUSE_CMDLINE_PARSER

private:

	bool m_debugEnable = false;   // a file base's engine brings its debug server up: a scenario stops at a breakpoint
	bool m_unattended = false;    // --run: no window, and out with how it came out
	// What is run: as the window comes up that one scenario, or nothing until it is asked; with no window, all of it.
	ibUnattendedRun                       m_run;
	std::unique_ptr<ibProtocolConnection> m_connection;   // …over this, opened by DoOnInit
};

wxDECLARE_APP(ibAppTesting);

#endif
