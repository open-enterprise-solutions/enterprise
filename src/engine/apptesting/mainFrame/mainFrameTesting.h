#ifndef _MAINFRAME_TESTING_H__
#define _MAINFRAME_TESTING_H__

#include "frmclient/mainFrame/mainFrame.h"

// THE TESTING APPLICATION'S MAIN WINDOW — the base draws what every program has; this one logs in to test, and its
// tabs are scenarios (docManager/docViewScenarioRun.h): those attached to the base in the first, and one from a file in each other.
class ibFrontendMainFrameTesting : public ibFrontendMainFrame {
public:

	ibFrontendMainFrameTesting(std::unique_ptr<ibCommunicator> communicator, const wxString& user, const wxString& password,
		const wxString& title = _("OES Application Testing"),
		const wxPoint& pos = wxDefaultPosition,
		const wxSize& size = wxDefaultSize);

	// That scenario alone — one of the list, by its guid, or a file's, in a tab of its own — run as that person, once the window is
	// there: what the program was started to do.
	void RunScenario(const wxString& scenario, const wxString& person);
};

#endif
