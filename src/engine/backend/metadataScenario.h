#ifndef __META_DATA_SCENARIO_H__
#define __META_DATA_SCENARIO_H__

#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaScenarioObject.h"
#include "backend/moduleManager/moduleManagerScenario.h"

// A SCENARIO IN A FILE OF ITS OWN — written apart from the application and read into it when it is ready. Beside the external data
// tool and the external report, and the least of the three: one module, which is its root module's own.

#define sign_scenario 0x3465F6421261C

class BACKEND_API ibMetaDataScenario :
	public ibMetaData {
public:

	ibMetaDataScenario();
	virtual ~ibMetaDataScenario();

	virtual const ibValueMetaObject* GetRootMetaObject() const override; // out-of-line: m_rootObject is ibValuePtr
	virtual ibValueMetaObject* GetRootMetaObject() override;

	virtual void SetVersion(const ibVersionId& version) override { m_version = version; }
	virtual ibVersionId GetVersion() const override { return m_version; }

	virtual ibString GetFileName() const override { return m_fullPath; }

	//runtime support:
	virtual bool IsRegisterCtor(const ibString& className) const override;
	virtual bool IsRegisterCtor(const ibString& className, ibCtorObjectType objectType) const override;
	virtual bool IsRegisterCtor(const ibString& className, ibCtorObjectType objectType, enum ibCtorObjectMetaType refType) const override;

	virtual bool IsRegisterCtor(const ibClassId& clsid) const override;

	virtual ibClassId GetIdObjectFromString(const ibString& className) const override;
	virtual ibString GetNameObjectFromId(const ibClassId& clsid, bool upper = false) const override;

	virtual ibCtorMetaValueType* GetTypeCtor(const ibClassId& clsid) const override;
	virtual ibCtorMetaValueType* GetTypeCtor(const ibValueMetaObject* metaValue, enum ibCtorObjectMetaType refType) const override;

	virtual ibCtorAbstractType* GetAvailableCtor(const ibString& className) const override;
	virtual ibCtorAbstractType* GetAvailableCtor(const ibClassId& clsid) const override;

	virtual std::vector<ibCtorMetaValueType*> GetListCtorsByType() const override;
	virtual std::vector<ibCtorMetaValueType*> GetListCtorsByType(const ibClassId& clsid, enum ibCtorObjectMetaType refType) const override;
	virtual std::vector<ibCtorMetaValueType*> GetListCtorsByType(enum ibCtorObjectMetaType refType) const override;

	//Get owner metadata
	virtual bool GetOwner(ibMetaData*& metaData) const override;

	//factory version
	virtual unsigned int GetFactoryCountChanges() const override {
		return m_factoryCtorCountChanges +
			(activeMetaData != nullptr ? activeMetaData->GetFactoryCountChanges() : 0);
	}

	//get language code
	virtual ibString GetLangCode() const override;

	//run/close
	virtual bool RunDatabase(const ibRuntimeRequest& request = ibRuntimeRequest()) override;
	virtual bool CloseDatabase(const ibRuntimeRequest& request = ibRuntimeRequest()) override;

	// Studio infrastructure (cache + manager), in studio mode — built by the image ctor.
	virtual std::unique_ptr<ibCompileValueCache> CreateStudioCache() override;

	ibValueMetaObjectScenario* GetScenario() const; // out-of-line: m_rootObject is ibValuePtr
	ibValueModuleRuntimeManagerExternalScenario* GetManagerModule() const { return m_moduleManager; }

	// Its file's content, read and written whole — the same bytes in the base's list and on a disk. `name` is what its module is
	// known by to a debugger.
	bool LoadFromBuffer(const ibMemoryBuffer& buffer, const ibString& name);
	bool SaveToBuffer(ibMemoryBuffer& buffer);

	// …and a client's file, by its id in the session's temporary storage.
	bool LoadFromTempFile(const ibString& id);
	bool SaveToTempFile(const ibString& id);

	// THOSE ATTACHED TO THE BASE (ibScenarioInfo), each checked as the studio's Syntax checks a module, against the application as it is edited
	// now. A scenario is written apart from it, so one that names what the application has no more was found by nobody until it was run.
	// Only what does not compile, each under its scenario's name (ibDiagnostic::m_moduleName).
	static std::vector<struct ibDiagnostic> CheckAttached();

protected:

	//loader/saver/deleter: (header sign/version/guid read+written inside LoadRootTree/SaveRootTree)
	bool LoadRootTree(ibValueMetaObjectScenario* root, const ibClassId& clsid, ibReaderMemory& readerData);
	bool SaveRootTree(const ibClassId& clsid, ibWriterMemory& writerData, int flags = defaultFlag);

	// A root made in `root` — this container's own, or one a file is read into beside it (LoadFromBuffer).
	bool CreateRoot(ibValuePtr<ibValueMetaObjectScenario>& root);

private:

	ibString m_fullPath;

	ibValuePtr<ibValueModuleRuntimeManagerExternalScenario> m_moduleManager; // owning handle; dtor runs DestroyMainModule (RAII)
	ibValuePtr<ibValueMetaObjectScenario> m_rootObject; 	//root metaobject — owning handle (ibValuePtr)
	// open flag now lives in ibMetaData's open-image (IsOpen)
	ibVersionId m_version;
};

#endif
