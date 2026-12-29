////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : module manager - shared modules
////////////////////////////////////////////////////////////////////////////

#include "moduleManager.h"

#include "backend/system/systemManager.h"
#include "backend/appData.h"
#include "backend/session/session.h"


// A shared module sits directly under the manager that owns it, and it is the ctor
// that says so — for the runtime and the studio alike, because the chain does the
// same work in both. Downwards it carries the scope a module compiles against
// (the parent's bytecode, or its compiler in a chain); upwards it is what
// GetSession() walks from a nested script, with no ambient ibSessionScope needed.
//
// This used to be two ctors, one of them managerless, and the studio got that one:
// its units stood outside the chain, so the editor's syntax check resolved no global
// name in any shared module while the runtime compiled the same text without a word.
ibValueModuleManager::ibValueModuleUnit::ibValueModuleUnit(ibValueModuleManager *moduleManager, ibValueMetaObjectModuleBase *moduleObject, bool managerModule) :
	ibValueModuleDataObject(moduleObject, ibValueTypes::TYPE_VALUE, true),
	m_moduleObject(moduleObject)
{
	SetParent(moduleManager);
}

ibValueModuleRuntimeManager::ibValueRuntimeModuleUnit::ibValueRuntimeModuleUnit(ibValueModuleRuntimeManager *moduleManager, ibValueMetaObjectModuleBase *moduleObject, bool managerModule) :
	ibValueModuleUnit(moduleManager, moduleObject, managerModule),
	m_moduleManager(moduleManager)
{
}

ibValueModuleManager::ibValueModuleUnit::~ibValueModuleUnit()
{
}

#define objectManager ibT("Manager")

//shared module
bool ibValueModuleRuntimeManager::ibValueRuntimeModuleUnit::CreateSharedModule()
{
	ibASSERT(m_moduleManager != nullptr);

	// Parent already wired in ctor (SetParent(moduleManager)). Bind the
	// module-scope "Manager" singleton that scripts reach via Manager.<method>()
	// inside shared modules — transparent scope container (name not an editor
	// identifier, only its members surface).
	BindScopeVariable(objectManager, m_moduleManager->GetObjectManager());

	// Compile only — per-session ProcUnit comes from AttachRuntime.
	try {
		Compile();
	}
	catch (const ibCoreException& err) {
		ibJournalWarning(ibT("module"),_("Shared module init failed: %s"), err.GetErrorDescription());
		return false;
	};

	// Exports changed after Compile — mark the surface stale so the next access
	// rebuilds it (descriptor export tail).
	m_members.Invalidate();
	return true;
}

std::shared_ptr<ibProcUnit> ibValueModuleRuntimeManager::ibValueRuntimeModuleUnit::GetProcUnit() const
{
	if (m_procUnit == nullptr && m_byteCode != nullptr && !IsGlobalModule() && m_moduleManager->GetProcUnit() != nullptr) {
		InitializeRuntime();   // under the manager's unit
		try {
			Run(false);        // its functions registered, its frame laid out
		}
		catch (...) {
			m_procUnit.reset();   // a half-made one would be taken for one that runs
			throw;
		}
	}
	return m_procUnit;
}

bool ibValueModuleRuntimeManager::ibValueRuntimeModuleUnit::DestroySharedModule()
{
	ibASSERT(m_moduleManager != nullptr);

	UnbindVariable(objectManager);
	ResetByteCode();

	m_procUnit.reset();
	return true;
}
