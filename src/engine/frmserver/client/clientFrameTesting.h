#ifndef __CLIENT_FRAME_TESTING_H__
#define __CLIENT_FRAME_TESTING_H__

#include "clientFrame.h"

// THE TESTING APPLICATION'S MAIN WINDOW — the scenarios attached to the base, in its first tab, and beside it those opened from
// files, each run there and told how it came out (schema/testing/scenarios.h). The application does not start in it — neither
// OnStart nor the start page — and nothing is kept (ibSessionKind::Testing).
class FRMSERVER_API ibClientFrameTesting : public ibClientFrame {
public:

	ibClientFrameTesting(ibSessionHolder&& holder, ibClientInstance* clientInstance);

	// The menu — the list, the active users, the registration journal, where every test is written, the assistant's access, and About.
	virtual void OnCreate() override;
	// The list, in the first tab.
	virtual void CreateStartupPage() override;

	// Refused to whoever may not administer the data: the scenarios are run as other people, without their passwords.
	virtual bool AllowRun() override;
};

#endif
