#ifndef _SCENARIOS_WINDOW_H__
#define _SCENARIOS_WINDOW_H__

#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/checkBox.h"
#include "deskgui/univ/ctrl/checkListBox.h"
#include "deskgui/univ/ctrl/choice.h"
#include "deskgui/univ/ctrl/listCtrl.h"
#include "deskgui/univ/ctrl/spinCtrl.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/textCtrl.h"
#include "deskgui/univ/panel.h"
#include "protocol/protocolNode.h"

#include <wx/timer.h>

#include <optional>
#include <vector>

// THE SCENARIOS, THE PEOPLE AND THE ROLES — ticked on the left, run by the bar above, so many at once; on the right what runs now - which,
// as whom, the test it is at - and a line for every test as it comes: whose run it was, how it came out and why; under them, whole, what
// was said of the line picked and what its scenario put out. What the server answers it draws (ibProtocol::ibSchema::ibScenarios).
//
// ⭐ THE RUN IS THE SERVER'S, and the window asks how it goes, as the window of the active users does: one begun by the person's
// assistant is shown as it goes too.
class ibScenariosWindow : public ibPanel {
public:

	// `tab` — whose scenarios: the list's, or the one a file's tab holds.
	ibScenariosWindow(wxWindow* parent, long long tab);

	// The ticks left on that scenario and that person — none: on whoever is first — and Run pressed.
	void RunAlone(const wxString& scenario, const wxString& person);

private:

	// The bar's commands: run what is ticked, stop before the next pair, read the lists anew, put the outcomes out.
	void OnCommand(wxCommandEvent& event);
	void RunTicked();
	// How it goes, asked again and again while the window is there.
	void OnTimer(wxTimerEvent& event);
	void UpdateBar();
	// The server's list asked, or told a command of its own, for this tab; false — refused, and the person told.
	bool Ask(ibProtocolNode args, ibProtocolNode& answer, std::optional<int> command = std::nullopt) const;
	// Over a list of ticks: that line alone ticked - and, of the scenarios, run - all of them, none.
	void OnContextMenu(ibCheckListBox& list, const wxContextMenuEvent& event);

	// The lists as the base has them now, read as the window is shown; what was ticked stays ticked.
	void Reload();

	// Whom it is run as, a child each (ibScenarios::Runners): a user, or roles by themselves, their names with a comma between.
	ibProtocolNode GetRunners() const;

	// One outcome as its line says it, and whole (m_told).
	struct ibLine {
		wxString m_result, m_test, m_user, m_scenario, m_said, m_told;
		enum { Passed, Skipped, Failed, Message } m_kind;
		long long m_milliseconds;
	};
	void Append(const ibProtocolNode& said);
	void ShowRunning(const std::vector<ibProtocolNode>& running);
	void ShowTotal();
	// The lines wanted (m_show), shown anew; and one of them added.
	void ShowLines();
	bool IsWanted(const ibLine& line) const;
	void ShowLine(size_t line);
	// …the line picked, told whole.
	void ShowDetails(long line);

	const long long m_tab;
	std::vector<ibProtocolNode> m_scenarioRows, m_userRows, m_roleRows;   // what the lists show, line for line

	ibCheckListBox* m_scenarios;
	// Whom it is run as, two pages: a check that says whether that page is asked at all, a list, all of it ticked or none.
	ibCheckBox*     m_byUsers;
	ibCheckListBox* m_users;
	ibCheckBox*     m_byRoles;
	ibCheckListBox* m_roles;
	ibCheckBox*     m_together;   // the roles ticked, given to one person; else each by itself
	ibSpinCtrl*     m_atOnce;     // how many run beside each other, and how many times each: kept for the next time
	ibSpinCtrl*     m_repeat;
	ibListCtrl*     m_runningList;
	ibListCtrl*     m_outcomes;
	ibTextCtrl*     m_details;
	std::vector<ibLine> m_lines;    // every outcome of the run; a line of the list says which it is by its data
	ibChoice*       m_show;         // all of them, without the skipped, or what did not pass alone
	bool            m_slowestFirst = false;   // …by the time each took, its column pressed; else as they came
	ibStaticText*   m_total;
	ibAuiToolBar*   m_bar;

	wxTimer m_timer;
	int     m_run = 0;            // which run the lines are of (ibScenarios::Run)
	int     m_left = 0;           // how many wait their turn
	bool    m_running = false;
	bool    m_stopping = false;   // Stop was pressed, and it has not ended yet
};

#endif
