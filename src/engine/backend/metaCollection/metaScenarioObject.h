#ifndef __META_SCENARIO_OBJECT_H__
#define __META_SCENARIO_OBJECT_H__

// A SCENARIO — the application's own tests, written as the platform's are: a module that says its tests, each a name and a
// function, and in each what it expects -
//
//     Test("A receipt fills the stock", function () {
//         doc.Write(DocumentWriteMode.Posting);
//         ExpectEqual(StockOf(item), 10, "on the shelf");
//     });
//
// The module is the whole of it: no form, no attribute, no table, no right of its own — nobody sits at it and nothing refers to
// it, it is run. And it is no part of the application it tests: a file of its own (metadataScenario.h), attached to the list the
// base keeps (scenarioInfo.h), taken out of it and handed on.
//
// ⭐ WHAT IT WRITES IS NEVER KEPT (its root module runs it: ibValueModuleRuntimeManagerExternalScenario, moduleManagerScenario.h). So it is
// a kind of its own: a data tool is written to change the data, and this one cannot.

#include "metaModuleObject.h"   // ibPropertyInnerModule

class BACKEND_API ibValueMetaObjectScenario : public ibValueMetaObject {
public:

	ibValueMetaObjectScenario() { m_metaId = 10; }   // the root of its file, as an external data tool's is

	// The procedures the run calls of itself.
	virtual void GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind kind) const override;

	// Hosts no children.
	virtual ibClassId ResolveChild(const ibClassId&) const override { return 0; }

	//support icons
	virtual ibPicture GetIcon() const override;

	// studio context menu — "Open module"
	virtual bool CollectContextMenu(std::vector<ibMetaMenuItem>& items) override;

	//lifecycle — forward to the module
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags) override;
	virtual bool OnLoadMetaObject(ibMetaData* metaData) override;
	virtual bool OnSaveMetaObject(int flags) override;
	virtual bool OnDeleteMetaObject() override;

	virtual bool OnBeforeRunMetaObject(int flags) override;
	virtual bool OnAfterRunMetaObject(int flags) override;
	virtual bool OnBeforeCloseMetaObject() override;
	virtual bool OnAfterCloseMetaObject() override;

	// An object's module, not a manager's: what is registered with the session is compiled as it starts, and an application would
	// not open for a scenario that does not compile.
	ibValueMetaObjectModule* GetScenarioModule() const { return m_propertyScenarioModule->GetMetaObject(); }

	// The kind's own picture, where no object of it stands.
	static ibPicture GetIconGroup();

protected:

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

private:

	enum {
		ID_METATREE_OPEN_MODULE = 19000,
	};

	ibPropertyInnerModule<ibValueMetaObjectModule>* m_propertyScenarioModule =
		ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectModule>>(
			m_categoryContext, ibT("ScenarioModule"), _("Scenario module"), _("The tests: each a name and a function, said one after another"));

	friend class ibMetaData;
};

#endif
