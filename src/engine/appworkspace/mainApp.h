#ifndef _MAIN_WORKSPACE_APP_H__
#define _MAIN_WORKSPACE_APP_H__

#include "deskgui/app.h"               // ibWxApp — the journal and the dumps, the machine's appearance, the refusals said

// THE WORKSPACE — the workspace as a thin client: it opens a connection — to an
// application server by its address, or to a file base it opens in its own process (fileserver, loaded for it) — and
// puts up the runtime's main window around it, which logs in and draws what it is answered. It holds no base of its
// own and runs no code: that is the server's, wherever it runs. The base it opens is held by appData
// (frmclient/backend/appData.h), which reads it from the command line; only the debug switch is its own.
class ibAppWorkspace : public ibWxApp {

	// DEBUG — a file base's engine brings its debug server up (the studio's Start debugging)
	bool m_debugEnable = false;

public:

	virtual wxString GetExeName() const override { return wxT("appworkspace"); }
	virtual bool DoOnInit() override;

#if wxUSE_CMDLINE_PARSER
	// this one is called from wxApp::OnInit() to add all supported options
	// to the given parser
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override;
	virtual bool OnCmdLineParsed(wxCmdLineParser& parser) override;
#endif // wxUSE_CMDLINE_PARSER

	virtual int FilterEvent(wxEvent& event) override;

protected:

	//global process events:
	void OnKeyEvent(wxKeyEvent& event);
	void OnSetFocus(wxFocusEvent& event);
};

wxDECLARE_APP(ibAppWorkspace);

#endif
