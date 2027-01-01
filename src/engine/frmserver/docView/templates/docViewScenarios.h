#ifndef _SCENARIOS_DOC_H__
#define _SCENARIOS_DOC_H__

// THE SCENARIOS, IN THEIR TABS — the list attached to the base (the studio's Administration → Testing, the testing application's
// first tab), one of them in the studio, its module in the editor every module has, and one from a file in the testing application.

#include "frmserver/docView/docView.h"
#include "frmserver/docView/templates/studio/docViewModuleEdit.h"
#include "backend/scenarioInfo.h"

#include <memory>

// The view of a list, or of one brought in a file: nothing of it is drawn here — the client's reads the schema by its tab
// (ibSchemaScenarios), as the registration journal's does.
class FRMSERVER_API ibScenariosView : public ibView {
public:
	virtual void OnDraw(ibDataNode& /*frame*/) override {}
	virtual ibProtocol::ibView::ibKind GetViewKind() const override { return ibProtocol::ibView::ibKind::ScenarioList; }
};

// THE LIST — a tab of no metaobject.
class FRMSERVER_API ibScenarioListDocument : public ibDocument {
public:

	ibScenarioListDocument() : ibDocument() {}

	virtual ibPictureDescription GetIcon() const override { return ibPictureDescription(g_metaScenarioCLSID); }

	// Nothing of its own to save: each scenario is written where it is changed.
	virtual bool IsModified() const override { return false; }
	virtual void Modify(bool) override {}

	// The tab of this client raised, or opened; null - it could not be.
	static ibScenarioListDocument* Show();
};

// ONE FROM A FILE, in the testing application — run there as those of the list are, and attached to nothing.
class FRMSERVER_API ibScenarioFileDocument : public ibDocument {
public:

	ibScenarioFileDocument() : ibDocument() {}

	virtual ibPictureDescription GetIcon() const override { return ibPictureDescription(g_metaScenarioCLSID); }

	virtual bool IsModified() const override { return false; }
	virtual void Modify(bool) override {}

protected:

	virtual bool DoOpenDocument(const ibString& filename) override;
	virtual bool DoSaveDocument(const ibString&) override { return false; }
};

// ONE SCENARIO IN THE STUDIO — its container held while it is open, its module what the tab shows (ibModuleTextView). One of the
// list goes back into it on Save; one from a file, into the file, as an external data tool does.
class FRMSERVER_API ibScenarioEditDocument : public ibMetaDataDocument {
public:

	ibScenarioEditDocument() : ibMetaDataDocument() { m_childDoc = false; }

	virtual ibMetaData* GetMetaData() const override;
	virtual ibPictureDescription GetIcon() const override { return ibPictureDescription(g_metaScenarioCLSID); }

	virtual bool OnCreate(const ibString& path, long flags) override;
	virtual bool OnNewDocument() override;
	virtual bool OnCloseDocument() override;

	virtual bool IsModified() const override;
	virtual void Modify(bool modified) override;
	// The module's check before a save and a close, as any module's.
	virtual bool CanSave() const override;
	virtual bool OnSaveModified() override;
	virtual bool Save() override;
	// The module it shows is its own: a metaobject's document has no file but its owner's, and the scenario is the owner.
	virtual bool OnSaveDocument(const ibString& filename) override { return ibDocument::OnSaveDocument(filename); }

	// Which of the list, by its guid; empty — of a file.
	virtual ibString GetUniqueIdentifier() const override { return m_scenario; }

	// That scenario of the list: its tab raised, or opened; and the one open now, if it is.
	static void Show(const ibScenarioInfo& info);
	static ibMetaDataDocument* Find(const ibString& scenarioGuid);

protected:

	// Its file is the session's temporary one (by its id): what the client uploaded, what it takes down.
	virtual bool DoOpenDocument(const ibString& filename) override;
	virtual bool DoSaveDocument(const ibString& filename) override;

private:

	// The module of the scenario read — what its tab shows from now on.
	void ShowModule();

	ibString                            m_scenario;
	std::shared_ptr<class ibMetaDataScenario> m_metaData;
};

// …ITS VIEW — the module's, and which scenario it is: the person runs it from there.
class FRMSERVER_API ibScenarioTextView : public ibModuleTextView {
public:
	virtual void OnDraw(ibDataNode& frame) override;
	virtual ibProtocol::ibView::ibKind GetViewKind() const override { return ibProtocol::ibView::ibKind::Scenario; }
};

#endif
