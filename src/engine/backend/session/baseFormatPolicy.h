#ifndef __IB_BASE_FORMAT_POLICY_H__
#define __IB_BASE_FORMAT_POLICY_H__

// A BASE A NEWER PLATFORM BROUGHT UP ADMITS NOBODY FROM THIS ONE (docs/private/format-freeze.md).
//
// Servers of two platforms may share a base (ibServiceExclusivePolicy), and an update through the newer one brings
// its format up (ibApplicationInstance::UpgradeFormat): rows laid out as this platform does not know, written back
// wrong. The number is the one the publication read (GetFormatVersion — the registry has every connecting session
// wait for it before the chain asks); the refusal is the stamp's own sentence, the one opening such a base says.
// A newer platform on an older base is admitted: it works the base in the base's own format.
//
// The first of the chain: when this platform cannot read the base, the other rules have nothing to decide.

#include "backend/backend.h"
#include "sessionPolicy.h"

class ibSessionRegistry;

class BACKEND_API ibBaseFormatPolicy : public ibSessionPolicy {
public:
	explicit ibBaseFormatPolicy(ibSessionRegistry* registry);

	virtual bool CanAdd(const ibSession& session, ibString& reason) override;

private:
	ibSessionRegistry* m_registry;
};

#endif
