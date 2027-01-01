#ifndef __MODULE_MANAGER_H__
#define __MODULE_MANAGER_H__

#include "backend/moduleInfo.h"

#include <mutex>

#include "backend/metaCollection/metaObjectMetadata.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/partial/commonObject.h"

class ibSession;

//*********************************************************************************************************
//*   ibValueModuleManager — LIGHTWEIGHT base                                                           *
//*                                                                                                     *
//*   Holds only what the Studio / code editor need to resolve names: the per-module unit type,       *
//*   the metadata unit, the "Manager" singleton, the global-constant map and the named context. NO     *
//*   runtime concerns (ProcUnit spin-up, shared-module ProcUnit registry, Create/Start/Exit, session  *
//*   Attach). Those live in ibValueModuleRuntimeManager. Splitting them keeps the fragile runtime      *
//*   unit lifetime out of the editor's read path (was the source of the UAF while typing).             *
//*********************************************************************************************************

class BACKEND_API ibValueModuleManager :
	public ibValueModuleDataObject<ibValueDynamicMembers> {
	public:

	class BACKEND_API ibValueModuleUnit :
		public ibValueModuleDataObject<ibValueDynamicMembers> {
	public:

		// No default ctor — the ibRuntimeModuleDataObject base requires the owning
		// value's helper + the module (no default descriptor ctor exists).
		//
		// The manager is not optional. A unit compiles against its parent's scope, so
		// one built without a manager can only fail to resolve every name outside
		// itself — which is what a managerless variant used to hand the studio.
		ibValueModuleUnit(ibValueModuleManager* moduleManager, ibValueMetaObjectModuleBase* moduleObject, bool managerModule = false);
		virtual ~ibValueModuleUnit();

		//get shared module
		ibValueMetaObjectModuleBase* GetObjectModule() const {
			return m_moduleObject;
		}

		//Is global module?
		ibString GetModuleFullName() const {
			return m_moduleObject ? m_moduleObject->GetFullName() : ibString(ibEmptyString);
		}

		ibString GetModuleDocPath() const {
			return m_moduleObject ? m_moduleObject->GetDocPath() : ibString(ibEmptyString);
		}

		ibString GetModuleName() const {
			return m_moduleObject ? m_moduleObject->GetName() : ibString(ibEmptyString);
		}

		ibString GetModuleText() const {
			return m_moduleObject ? m_moduleObject->GetModuleText() : ibString(ibEmptyString);
		}

		bool IsGlobalModule() const {
			return m_moduleObject ? m_moduleObject->IsGlobalModule() : false;
		}

		//WORK AS AN AGGREGATE OBJECT

		// Name surface = the module's names, bound by ibValueModuleDataObject, which also answers their
		// calls (DoGetPMethods + by-value m_members come from ibValueDynamicMembers). No FillMembers —
		// the module is the whole surface.

		// ⭐ IN THE STUDIO THOSE NAMES COME FROM THE TEXT, not from bytecode — there is none
		// (AddSharedModule below says why). Nothing extra is bound here for it: the template already
		// asks ExportMethodsToHelper, and that is where the second road lives, so every descriptor
		// gets it and not just this one — see moduleInfo.cpp.

		virtual ibString GetString() const override {
			return m_moduleObject->GetName();
		}

		//check is empty
		virtual bool IsEmpty() const override {
			return false;
		}

		//operator '=='
		virtual bool CompareValueEQ(const ibVariant& cParam) const override
		{
			ibValueModuleUnit* compareModule = dynamic_cast<ibValueModuleUnit*>(cParam.GetRef());
			if (compareModule) {
				return m_moduleObject == compareModule->GetObjectModule();
			}

			return false;
		}

		//operator '!='
		virtual bool CompareValueNE(const ibVariant& cParam) const override
		{
			ibValueModuleUnit* compareModule = dynamic_cast<ibValueModuleUnit*>(cParam.GetRef());
			if (compareModule) {
				return m_moduleObject != compareModule->GetObjectModule();
			}

			return false;
		}

	protected:
		ibValueMetaObjectModuleBase* m_moduleObject;
	};

	class BACKEND_API ibValueMetadataUnit :
		public ibValueDynamicMembers {
	public:

		ibValueMetadataUnit() {}
		ibValueMetadataUnit(ibMetaData* metaData);
		virtual ~ibValueMetadataUnit();

		//get shared module
		const ibMetaData* GetMetaData() const { return m_metaData; }
		ibMetaData* GetMetaData() { return m_metaData; }

		//check is empty
		virtual bool IsEmpty() const override { return false; }

		//operator '=='
		virtual bool CompareValueEQ(const ibVariant& cParam) const override
		{
			ibValueMetadataUnit* compareMetadata = dynamic_cast<ibValueMetadataUnit*>(cParam.GetRef());
			if (compareMetadata) {
				return m_metaData == compareMetadata->GetMetaData();
			}

			return false;
		}

		//operator '!='
		virtual bool CompareValueNE(const ibVariant& cParam) const override {
			ibValueMetadataUnit* compareMetadata = dynamic_cast<ibValueMetadataUnit*>(cParam.GetRef());
			if (compareMetadata) {
				return m_metaData != compareMetadata->GetMetaData();
			}

			return false;
		}

		// DoGetPMethods (protected) + by-value m_members come from ibValueDynamicMembers.
		void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)

		//****************************************************************************
		//*                              Override attribute                          *
		//****************************************************************************

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;        //setting attribute
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;                   //attribute value

		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	private:
		ibMetaData* m_metaData;
	};

	// "Data" global — the QUERYABLE-source mirror of "Metadata" (L4-2). The same
	// member shape (kind namespaces -> a by-name collection, metaObjectCollection.h), but the leaves are
	// ibValueQueryable values (the source the text query language reads through) —
	// the QUERYABLE kinds only (records with a data-reference, registers,
	// constants; no modules / forms / reports). Lazy by contract: vending a
	// Queryable reads NOTHING. (moduleManagerDataUnit.cpp;
	// docs/private/query-language-arc.md §23.5)
	class BACKEND_API ibValueDataUnit :
		public ibValueDynamicMembers {
	public:

		ibValueDataUnit() {}
		ibValueDataUnit(ibMetaData* metaData);
		virtual ~ibValueDataUnit();

		const ibMetaData* GetMetaData() const { return m_metaData; }
		ibMetaData* GetMetaData() { return m_metaData; }

		//check is empty
		virtual bool IsEmpty() const override { return false; }

		//operator '=='
		virtual bool CompareValueEQ(const ibVariant& cParam) const override
		{
			ibValueDataUnit* compareData = dynamic_cast<ibValueDataUnit*>(cParam.GetRef());
			if (compareData) {
				return m_metaData == compareData->GetMetaData();
			}
			return false;
		}

		//operator '!='
		virtual bool CompareValueNE(const ibVariant& cParam) const override {
			ibValueDataUnit* compareData = dynamic_cast<ibValueDataUnit*>(cParam.GetRef());
			if (compareData) {
				return m_metaData != compareData->GetMetaData();
			}
			return false;
		}

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

		// Data.From(valueTable) — wrap an in-memory value table as a Queryable
		// source (LINQ over RAM, joinable with DB sources through the composer).
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue,
		                        ibValue** paParams, const long lSizeArray) override;

	private:
		ibMetaData* m_metaData;
	};

	// "PictureLib" global — the engine's pictures a script names, `PictureLib.<Name>`: the set the engine ships, the
	// same for every application, so it holds nothing. Read only: a property is one picture
	// (moduleManagerPictureLibUnit.cpp). The application's own are "PictureApplicationLib".
	class BACKEND_API ibValuePictureLibUnit :
		public ibValueDynamicMembers {
	public:

		ibValuePictureLibUnit();
		virtual ~ibValuePictureLibUnit();

		//check is empty
		virtual bool IsEmpty() const override { return false; }

		// the engine's picture of that name
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor
	};

	// "PictureApplicationLib" global — the application's pictures a script names, `PictureApplicationLib.<Name>`:
	// its Picture objects, read off its metadata at every ask — there is no table of names to go stale, so a picture
	// added in the studio is a name at once, to the code and to the editor's completion. Read only: a property is one
	// picture (moduleManagerPictureApplicationLibUnit.cpp). The engine's are "PictureLib".
	class BACKEND_API ibValuePictureApplicationLibUnit :
		public ibValue {
	public:

		ibValuePictureApplicationLibUnit() : ibValue(ibValueTypes::TYPE_VALUE, true), m_metaData(nullptr) {}
		ibValuePictureApplicationLibUnit(ibMetaData* metaData);
		virtual ~ibValuePictureApplicationLibUnit();

		//check is empty
		virtual bool IsEmpty() const override { return false; }

		//operator '=='
		virtual bool CompareValueEQ(const ibVariant& cParam) const override
		{
			ibValuePictureApplicationLibUnit* comparePictures = dynamic_cast<ibValuePictureApplicationLibUnit*>(cParam.GetRef());
			if (comparePictures) {
				return m_metaData == comparePictures->GetMetaData();
			}
			return false;
		}

		//operator '!='
		virtual bool CompareValueNE(const ibVariant& cParam) const override {
			ibValuePictureApplicationLibUnit* comparePictures = dynamic_cast<ibValuePictureApplicationLibUnit*>(cParam.GetRef());
			if (comparePictures) {
				return m_metaData != comparePictures->GetMetaData();
			}
			return false;
		}

		// The names, straight off the Picture objects; a property is the picture at that place.
		virtual long FindProp(const ibString& strPropName) const override;
		virtual long GetNProps() const override;
		virtual const ibString& GetPropName(const long lPropNum) const override;
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
		virtual bool IsPropReadable(const long lPropNum) const override { return lPropNum >= 0 && lPropNum < GetNProps(); }
		virtual bool IsPropWritable(const long /*lPropNum*/) const override { return false; }

		const ibMetaData* GetMetaData() const { return m_metaData; }
		ibMetaData* GetMetaData() { return m_metaData; }

	private:
		ibMetaData* m_metaData;
	};

protected:

	//metaData and external variant
	ibValueModuleManager(ibMetaData* metaData, const ibValueMetaObjectModule* metaObject);

public:

	virtual ~ibValueModuleManager();

	// Name surface = the module's names, bound by ibValueModuleDataObject, which also answers their
	// calls and their reads (DoGetPMethods + by-value m_members come from ibValueDynamicMembers). No
	// FillMembers — the module is the whole surface.

	//check is empty
	virtual bool IsEmpty() const { return false; }

	//system object:
	ibValue* GetObjectManager() const { return m_objectManager; }
	ibValueMetadataUnit* GetMetaManager() const { return m_metaManager; }
	ibValueDataUnit* GetDataManager() const { return m_dataManager; }

	// Resolve a registered shared module's compiled unit. Pure virtual — the
	// runtime manager reads its per-session runtime registry, the studio holder
	// reads its own compiled-unit registry. Callers (e.g. catalog/document manager
	// objects via GetEditModuleManager) work through the base, studio-or-runtime
	// agnostic.
	virtual ibValueModuleUnit* FindSharedModule(const ibValueMetaObjectSharedModule* sharedModule) const = 0;

	//associated map — globals are the extern binds (single source;
	// m_listGlConstValue registry removed). Values are owned by
	// m_metaManager / m_listSharedModuleManager, the map only references them.
	virtual ibBindTable::ibValues& GetGlobalVariables() { return m_binds->m_listExternValue; }
	virtual ibBindTable::ibContextValues& GetContextVariables() { return m_binds->m_listContextValue; }

	//return external module
	virtual ibValue* GetObjectValue() const { return nullptr; }

	// Module lifecycle — same names across the hierarchy. ibValueModuleManagerStudio
	// overrides these to seed the "Manager" singleton + ctor-context (Catalogs /
	// Documents / Enums) + global consts for the code editor (NO runtime, NO common-
	// module registry); ibValueModuleManagerRuntimeApplication overrides them with
	// the full compile + runtime bring-up. Base default no-op.
	virtual bool CreateMainModule() { return true; }
	virtual bool DestroyMainModule() { return true; }

protected:

	//global manager
	ibValuePtr<ibValue> m_objectManager;

	// global metamanager
	ibValuePtr<ibValueMetadataUnit> m_metaManager;

	// global data manager — the "Data" queryable-source root (L4-2)
	ibValuePtr<ibValueDataUnit> m_dataManager;

	// global picture library — the "PictureLib" pictures, the engine's
	ibValuePtr<ibValuePictureLibUnit> m_pictureManager;

	// global application picture library — the "PictureApplicationLib" pictures, the application's own
	ibValuePtr<ibValuePictureApplicationLibUnit> m_pictureApplicationManager;

	// the context types' objects (EnumManager / SystemManager) — made for this manager as its main module comes up,
	// held while it is up: the compile module's context binds only reference them
	std::vector<ibValue> m_listContextManager;

	friend class ibMetaDataApplication;
	friend class ibMetaDataDataTool;

	friend class ibValueModuleUnit;
};

//*********************************************************************************************************
//*   ibValueModuleRuntimeManager — HEAVY runtime part                                                  *
//*                                                                                                     *
//*   Adds the runtime shared-module registry (ibValueRuntimeModuleUnit + ProcUnit spin-up), the        *
//*   per-session Attach/Detach, and the Create/Destroy/Start/Exit lifecycle. Per-session roots and     *
//*   the external data-tool / report managers derive from this, NOT from the lightweight base.         *
//*********************************************************************************************************

class BACKEND_API ibValueModuleRuntimeManager :
	public ibValueModuleManager {
	public:

	// Runtime variant — adds the owning module manager + per-runtime create/destroy.
	// The lightweight base unit above is what the studio reads for autocomplete (no
	// manager); this is what the runtime manager spawns for actual execution.
	class BACKEND_API ibValueRuntimeModuleUnit :
		public ibValueModuleManager::ibValueModuleUnit {
	public:
		ibValueRuntimeModuleUnit(ibValueModuleRuntimeManager* moduleManager, ibValueMetaObjectModuleBase* moduleObject, bool managerModule = false);

		//initalize shared module
		bool CreateSharedModule();
		bool DestroySharedModule();

		// ⭐ MADE BY THE FIRST CALL INTO THE MODULE. An application has hundreds of modules and a session calls a few of them,
		// and each had its unit and its frame laid out as the session came up: a login's time, and a seventh of what a session
		// holds (2026-12-29). A shared module's body is declarations alone, so there is nothing a later start could change.
		// None before the manager above it runs, and none for a global module: its text is the root's.
		virtual std::shared_ptr<ibProcUnit> GetProcUnit() const override;

	protected:
		ibValueModuleRuntimeManager* m_moduleManager;
	};

protected:

	//metaData and external variant
	ibValueModuleRuntimeManager(ibMetaData* metaData, const ibValueMetaObjectModule* metaObject);

public:

	virtual ~ibValueModuleRuntimeManager();

	//Create shared module — overridden with full compile + runtime bring-up
	virtual bool CreateMainModule() override = 0;

	//destroy shared module
	virtual bool DestroyMainModule() override = 0;

	//start shared module
	virtual bool StartMainModule(const ibRuntimeRequest& request = ibRuntimeRequest()) = 0;

	//exit shared module
	virtual bool ExitMainModule(const ibRuntimeRequest& request = ibRuntimeRequest()) = 0;

	// shared modules — runtime-side mutation API. Metadata's
	// AddSharedModule/RenameSharedModule/RemoveSharedModule forwards
	// here on each active runtime; mm's CreateMainModule also invokes
	// RuntimeRegisterSharedModule for every descriptor in metadata's
	// init-modules list. Not for direct caller use outside metadata
	// or CreateMainModule.
	bool RuntimeRegisterSharedModule(ibValueMetaObjectSharedModule* sharedModule, bool compileNow = false);
	bool RuntimeRenameSharedModule(ibValueMetaObjectSharedModule* sharedModule, const ibString& newName);
	bool RuntimeUnregisterSharedModule(ibValueMetaObjectSharedModule* sharedModule);

	ibValueModuleUnit* FindSharedModule(const ibValueMetaObjectSharedModule* sharedModule) const override;

	virtual std::vector<ibValuePtr<ibValueRuntimeModuleUnit>>& GetSharedModules() { return m_listSharedModuleManager; }

	// Per-session runtime — create ProcUnits for main + shared modules
	// under the given session's m_procUnitMap. Compile state untouched
	// on `this`. Overridden by subclasses with additional modules
	// (external data tool, report). Default impl handles the
	// common-case main module + m_listSharedModuleManager fanout.
	// Done, or THROWN: an application that does not start refuses the session (see the .cpp).
	virtual void AttachRuntime(class ibSession* session);

	// Symmetric teardown — drop this session's ProcUnit entries.
	virtual void DetachRuntime(class ibSession* session);

protected:

	void Clear();

	bool m_initialized;

	// Serializes Init/DetachRuntime across sessions — the
	// compile/shared-module state is process-shared so two concurrent
	// Init (rapid F5) or Init-racing-Exit (pagehide beacon for old
	// session while new one logs in) would corrupt m_listSharedModule*
	// iteration or the ProcUnit Execute of BeforeStart running on
	// bytecode whose parent PU ptrs are mid-reassignment.
	std::mutex m_runtimeMutex;

	//array of shared modules
	std::vector<ibValuePtr<ibValueRuntimeModuleUnit>> m_listSharedModuleManager;

	friend class ibValueRuntimeModuleUnit;
};

class BACKEND_API ibValueModuleManagerRuntimeApplication :
	public ibValueModuleRuntimeManager, public ibRuntimeRoot {
	public:
	//system events:
	bool BeforeStart();
	void OnStart();
	bool BeforeExit();
	void OnExit();
public:

	ibValueModuleManagerRuntimeApplication(
		ibMetaData* metaData,
		ibValueMetaObjectApplication* metaObject);

	// GetRoot override — we are the root, return ourselves as the
	// ibRuntimeRoot interface pointer.
	const ibRuntimeRoot* GetRoot() const override {
		return this;
	}

	//Create shared module
	virtual bool CreateMainModule();

	//destroy shared module
	virtual bool DestroyMainModule();

	//start shared module
	virtual bool StartMainModule(const ibRuntimeRequest& request = ibRuntimeRequest());

	//exit shared module
	virtual bool ExitMainModule(const ibRuntimeRequest& request = ibRuntimeRequest());

};

//*********************************************************************************************************
//*   ibValueModuleManagerStudio — LIGHTWEIGHT studio holder                                        *
//*                                                                                                     *
//*   Derives the lightweight base (NOT the runtime manager): no ProcUnit, no runtime shared-module     *
//*   units, no Attach. Lives inside ibCompileValueCache so the code editor reads the "Manager"         *
//*   singleton + ctor-context (Catalogs / Documents / Enums) + global consts from a holder that        *
//*   tracks the current studio state, decoupled from per-session runtime managers. Shared modules    *
//*   are surfaced by the editor from the metadata storage + live text parsing, NOT from here, so no    *
//*   fragile runtime unit ever enters the editor's read path. Created in RunDatabase / released in      *
//*   CloseDatabase (its object module is reset on reload — holding one in the ctor would dangle). Used   *
//*   by the application AND by external data tools / reports (same editor context). See          *
//*   project_module_manager_split.                                                                      *
//*********************************************************************************************************

class BACKEND_API ibValueModuleManagerStudio : public ibValueModuleManager {
	public:
	// Application variant — takes the application common object and forwards its
	// object module to the base (out-of-line: GetObjectModule needs the complete
	// metaobject type).
	ibValueModuleManagerStudio(ibMetaData* metaData, ibValueMetaObjectApplication* metaObject);
	// External data-tool / report variant — its metadata has no
	// application common object, only an object module. The ctor-context
	// (Catalogs / Documents / Manager) still comes from the active application via
	// metaData's GetListCtorsByType, so the editor sees the same names.
	ibValueModuleManagerStudio(ibMetaData* metaData, const ibValueMetaObjectModule* objectModule);

	// Compile-side context only (Manager + Catalogs/Documents/Enums + globals).
	// Lightweight bodies, no runtime. Exports helper names at the end of
	// CreateMainModule so autocomplete resolves on the first lookup after load.
	bool CreateMainModule() override;
	bool DestroyMainModule() override;

	// Independent shared-module registry — studio-only, NOT shared with the
	// runtime managers. Each registered shared module gets its OWN compiled
	// lightweight unit (ibValueModuleUnit: a compile module, NO ProcUnit), so the
	// editor reads exported names from a real compiled value with a predictable,
	// studio-owned lifetime. Driven from ibValueMetaObjectSharedModule's
	// OnBeforeRun / OnBeforeClose / OnRename hooks.
	// runModule=true compiles the unit immediately (a module added live in the
	// studio); false defers compilation to CreateMainModule (bulk load path).
	bool AddSharedModule(ibValueMetaObjectSharedModule* sharedModule, bool managerModule = false, bool runModule = false);
	bool RemoveSharedModule(ibValueMetaObjectSharedModule* sharedModule);
	bool RenameSharedModule(ibValueMetaObjectSharedModule* sharedModule, const ibString& newName);
	ibValueModuleUnit* FindSharedModule(const ibValueMetaObjectSharedModule* sharedModule) const override;

	std::vector<ibValuePtr<ibValueModuleUnit>>& GetSharedModules() { return m_listSharedModule; }

	// External DataTool/Report holder delegates its globals to the application root
	// so the external module's editor sees the root's globals (Metadata + shared
	// modules surfaced as names), which never enter this holder's own map. The
	// application-root holder (m_external == false) returns its own map. Mirrors the
	// Ext runtime managers' GetContextVariables/GetGlobalVariables delegation.
	ibBindTable::ibValues& GetGlobalVariables() override;

private:
	bool m_populated = false;

	// true when built from the external DataTool/Report ctor (object-module variant) —
	// drives GetGlobalVariables delegation to the application root.
	bool m_external = false;

	// Compiled lightweight units, one per registered shared module.
	std::vector<ibValuePtr<ibValueModuleUnit>> m_listSharedModule;
};

#endif
