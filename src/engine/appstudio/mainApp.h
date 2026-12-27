#ifndef _MAIN_STUDIO_APP_H__
#define _MAIN_STUDIO_APP_H__

#include "frmclient/app.h"             // ibAppClient — the thin client's program: its command line, the passwords on stdin

// THE STUDIO — the studio as a thin client: it opens a connection — to an
// application server by its address, or to a file base it opens in its own process (fileserver, loaded for it) — and
// puts up the studio's main window around it, which logs in as the studio and draws what it is answered. The
// application it edits is the server's, held by its session there; this process holds none.
// The base it opens is held by appData (frmclient/backend/appData.h), as the desktop's engine held it: the command line
// fills it (ibAppClient), or the person picks it, and a child started beside it is given it (RunApplication).
class ibAppStudio : public ibAppClient {

	// --LOAD-DATABASE — the unload the base of --file is made from: made, and nothing shown (the nightly's bases)
	ibString m_loadDatabase;

	// The file base opened in this process (fileserver); made in its folder where there is none yet, as the desktop designer
	// made it.
	class ibProtocolNode CreateFileBaseRequest() const;

public:

	virtual wxString GetExeName() const override { return wxT("appstudio"); }
	virtual bool DoOnInit() override;
	virtual int DoOnRun() override;

#if wxUSE_CMDLINE_PARSER
	// ibAppClient's, and --load-database
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override;
	virtual bool OnCmdLineParsed(wxCmdLineParser& parser) override;
#endif // wxUSE_CMDLINE_PARSER

	virtual int FilterEvent(wxEvent& event) override;

protected:

	//global process events:
	void OnMouseEvent(wxMouseEvent& event);
	void OnSetFocus(wxFocusEvent& event);
};

wxDECLARE_APP(ibAppStudio);

#endif
