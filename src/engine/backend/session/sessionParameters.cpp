////////////////////////////////////////////////////////////////////////////
//	Description : ibSession — the session parameters half
////////////////////////////////////////////////////////////////////////////
//
// Kept apart from session.cpp on purpose: this is one small mechanism with its
// own rule — a value that lives for the length of a session, written in exactly
// one window and read everywhere — and it has nothing to do with the connection,
// the pool or the registry that fill the rest of that file.
//
// The rule, in three lines of code and one of prose: closed by default, opened
// around the session module's single call, and a write outside it raises rather
// than being ignored.
//
// The declaration side (the metatype, the manager and the unit) lives with the
// metadata: metaCollection/metaSessionParameterObject.h. See
// docs/private/session-parameters.md for why the pieces sit where they do.
//
////////////////////////////////////////////////////////////////////////////

#include "session.h"

#include "backend/appData.h"
#include "backend/session/sessionException.h"   // ibBackendSessionException — set outside the session module
#include "backend/metadataApplication.h"                   // the session's application (GetMetaData)
#include "backend/metaCollection/metaObjectMetadata.h"     // GetSessionModule
#include "backend/metaCollection/metaModuleObject.h"       // ibValueMetaObjectManagerModule
#include "backend/moduleManager/moduleManager.h"

ibValue ibSession::GetSessionParameter(const ibString& name) const
{
	const auto found = m_sessionParameters.find(name);
	// UNSET READS AS UNDEFINED here, and the caller decides what that means. The
	// unit above this (ibValueSessionParameter) turns it into the declared type's
	// own empty, because a comparison wants an empty reference of the right kind —
	// but that is a decision about types, not about storage, so it is not made here.
	return found != m_sessionParameters.end() ? found->second : ibValue();
}

void ibSession::SetSessionParameter(const ibString& name, const ibValue& value)
{
	if (!m_sessionParametersOpen) {
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::WrongPhase, ibBackendSessionException::Format(
			_("Session parameter '%s' can only be set from the session module"), name));
	}
	m_sessionParameters[name] = value;
}

// The session module runs once and fills the parameters.
//
// FAILURE IS NOT FATAL, and that is a decision rather than an omission. A broken
// SetSessionParameters must not lock everybody out of the base: the parameters
// stay empty, a policy written against an empty parameter narrows to nothing —
// the safe direction — and the reason is logged. A session that cannot start at
// all is a far worse outcome than one that shows no rows.
void ibSession::SetSessionParameters()
{
	if (appData->StudioMode())
		return;   // the studio runs no application code

	// THE APPLICATION THIS SESSION COMPILED, not only the one it was let in on.
	// CompileRoot builds the root against that application when the session has
	// not acquired one yet (a test, a root created first), and the policy reads it
	// the same way. The session module lives there. Looking only at GetMetaData()
	// skipped the module, so the parameters were never filled and a question in
	// the module was never asked.
	ibMetaDataApplicationBase* meta = GetMetaData();
	if (meta == nullptr && m_root && m_root->GetMetaManager() != nullptr)
		meta = dynamic_cast<ibMetaDataApplicationBase*>(m_root->GetMetaManager()->GetMetaData());
	ibValueMetaObjectApplication* const application = meta != nullptr
		? meta->GetRootMetaObject() : nullptr;
	if (application == nullptr)
		return;

	const ibValueMetaObjectManagerModule* const sessionModule = application->GetSessionModule();
	if (sessionModule == nullptr || !m_root)
		return;

	ibValueModuleManager::ibValueModuleUnit* const unit = m_root->FindSharedModule(sessionModule);
	if (unit == nullptr)
		return;   // nothing declared — an application need not have session parameters

	// TRUSTED: the module reads data to decide what to set, and what it sets is what
	// those reads would otherwise be filtered by. The same door the role modules use.
	ibAccessTrustScope trusted(this);

	// THE WRITE WINDOW, opened exactly around the one call that may write and closed
	// on every path out of it — including the exceptional ones.
	ibSessionParameterWriteWindow window(this);

	try {
		unit->ExecAsProc(ibT("SetSessionParameters"));
	}
	catch (const ibCoreException& err) {
		ibJournalWarning(ibT("session.params"),_("SetSessionParameters: %s"), err.GetErrorDescription());
	}
	catch (const std::exception& err) {
		ibJournalWarning(ibT("session.params"),ibT("SetSessionParameters: %s"), err.what());
	}
	catch (...) {
		ibJournalWarning(ibT("session.params"),ibT("SetSessionParameters: unknown exception"));
	}
}
