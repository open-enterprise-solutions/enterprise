#include "baseFormatPolicy.h"
#include "sessionRegistry.h"

#include "backend/appData.h"
#include "backend/appHost.h"   // ibApplicationInstanceScope — the stamp is read in the registry's base
#include "core/build.h"        // kBaseFormatVersion, ibFormatStamp

ibBaseFormatPolicy::ibBaseFormatPolicy(ibSessionRegistry* registry)
	: m_registry(registry)
{
}

bool ibBaseFormatPolicy::CanAdd(const ibSession&, ibString& reason)
{
	ibApplicationInstance* const applicationInstance = m_registry != nullptr ? m_registry->GetApplicationInstance() : nullptr;
	if (applicationInstance == nullptr || applicationInstance->GetFormatVersion() <= kBaseFormatVersion)
		return true;

	// Read again to be said as the opening says it — and a base read back since (an older archive restored) is
	// admitted.
	try {
		const ibApplicationInstanceScope working(applicationInstance);
		ibApplicationInstance::ReadFormat().Check(kBaseFormatVersion);
	}
	catch (const ibCoreException& err) {
		reason = err.GetErrorDescription();
		return false;
	}
	return true;
}
