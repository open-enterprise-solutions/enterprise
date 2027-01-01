#ifndef _SCENARIO_RUN_VIEW_H__
#define _SCENARIO_RUN_VIEW_H__

#include "frmclient/docView/tabDocument.h"


// SCENARIOS TO RUN, a tab the server raised (Kind ScenarioList): the list attached to the base in the first, one from a file in a tab of
// its own — the same window (ibScenariosWindow), which asks what its tab holds.
class ibScenarioRunView : public ibMetaView {
public:

	ibScenarioRunView() : ibMetaView() {}

	virtual bool OnCreate(ibFrontendDocument* doc, long flags) override;
	virtual void OnDraw(wxDC* WXUNUSED(dc)) override {}

	class ibScenariosWindow* GetWindow() const { return m_window; }

private:

	class ibScenariosWindow* m_window = nullptr;
};

class ibScenarioRunDocument : public ibTabDocument {
public:

	explicit ibScenarioRunDocument(long long tabId) : ibTabDocument(tabId) {}

protected:

	virtual ibFrontendView* DoCreateView() override { return new ibScenarioRunView; }

	wxDECLARE_NO_COPY_CLASS(ibScenarioRunDocument);
};

#endif
