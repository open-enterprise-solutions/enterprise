#ifndef _SCENARIOS_LIST_H__
#define _SCENARIOS_LIST_H__

#include "docViewModuleEditor.h"

#include "deskgui/univ/aui/auibar.h"
#include "deskgui/univ/ctrl/listCtrl.h"

#include <vector>

// THE SCENARIOS ATTACHED TO THE BASE — Administration → Testing, a tab the server raised (Kind ScenarioList): the list, and what is
// done with it. A scenario opened is a tab beside this one, its module; one is taken in from a file and handed out into one, and a
// folder holds them all, a file each. What is asked is the schema's (ibProtocol::ibSchema::ibScenarios), the list read again after.
class ibScenarioListView : public ibMetaView {
public:

	ibScenarioListView() : ibMetaView() {}

	virtual bool OnCreate(ibFrontendDocument* doc, long flags) override;
	// Come back to: one was changed in its tab, or attached by somebody else.
	virtual void OnActivateView(bool activate, ibFrontendView* activeView, ibFrontendView* deactiveView) override;
	virtual void OnDraw(wxDC* WXUNUSED(dc)) override {}

private:

	struct ibRow {
		wxString m_id;
		wxString m_name;
	};

	void Reload();
	bool Command(ibProtocol::ibSchema::ibCommand command, const ibProtocolNode& args);

	// Files read into the list, each in place of the one of its name — asked about first; and one written out of it.
	void LoadFiles(const wxArrayString& paths);
	bool SaveToFile(const ibRow& row, const wxString& path);

	const ibRow* GetSelected() const;

	void OnCommand(wxCommandEvent& event);
	void OnUpdate(wxUpdateUIEvent& event);
	void OnItemActivated(wxListEvent& event);
	// The bar's commands for the line under the mouse, and that scenario alone run at once.
	void OnContextMenu(wxContextMenuEvent& event);

	ibAuiToolBar*      m_toolbar = nullptr;
	ibListCtrl*        m_list = nullptr;
	std::vector<ibRow> m_rows;   // line for line what the list shows
};

class ibScenarioListDocument : public ibTabDocument {
public:

	explicit ibScenarioListDocument(long long tabId) : ibTabDocument(tabId) {}

	virtual ibFrontendView* DoCreateView() override { return new ibScenarioListView; }
};

// ONE SCENARIO, ITS MODULE (Kind Scenario) — the editor every module has, and on its bar the scenario is run.
class ibScenarioEditView : public ibModuleEditView {
public:

	ibScenarioEditView() : ibModuleEditView() {}

	virtual void OnCreateToolbar(ibAuiToolBar* toolbar) override;

private:

	// Saved first — what is run is what the base or the file holds — and run alone in the testing application, under the debugger.
	void OnRun(wxCommandEvent& event);

	wxDECLARE_EVENT_TABLE();
};

class ibScenarioEditDocument : public ibModuleEditDocument {
public:

	explicit ibScenarioEditDocument(long long tabId) : ibModuleEditDocument(tabId) {}

	// Answered before it returns, and False when it was not saved after all: what comes next reads it.
	virtual bool Save() override;
	virtual void DrawView(const ibProtocolNode& view, const ibProtocolNode& patch) override;

	// What the testing application is told to run: which of the list, or the file.
	wxString GetRunName() const { return m_scenario.IsEmpty() ? GetFilename() : m_scenario; }

protected:

	virtual ibFrontendView* DoCreateView() override { return new ibScenarioEditView; }

private:

	wxString m_scenario;   // the State's Scenario
};

#endif
