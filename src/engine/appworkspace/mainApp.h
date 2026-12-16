#ifndef _MAIN_WORKSPACE_APP_H__
#define _MAIN_WORKSPACE_APP_H__

#include "frmclient/app.h"             // ibAppClient — the thin client's program: its command line, the passwords on stdin

// THE WORKSPACE — the workspace as a thin client: it opens a connection — to an
// application server by its address, or to a file base it opens in its own process (fileserver, loaded for it) — and
// puts up the runtime's main window around it, which logs in and draws what it is answered. It holds no base of its
// own and runs no code: that is the server's, wherever it runs. The base it opens is held by appData
// (frmclient/backend/appData.h), read from the command line by ibAppClient; only the debug switch is its own.
class ibAppWorkspace : public ibAppClient {

	// DEBUG — a file base's engine brings its debug server up (the studio's Start debugging)
	bool m_debugEnable = false;

public:

	virtual wxString GetExeName() const override { return wxT("appworkspace"); }
	virtual bool DoOnInit() override;

#if wxUSE_CMDLINE_PARSER
	// ibAppClient's, and --debug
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
