#ifndef __CLIENT_FRAME_SCENARIO_H__
#define __CLIENT_FRAME_SCENARIO_H__

#include "clientFrameWorkspace.h"
#include "clientInstance.h"

// A FRAME WITH NOBODY AT IT — what a scenario runs in (schema/testing/scenarios.h): forms open in it and their buttons
// are pressed as in a person's, by the scenario's code. A question finds nobody and is answered as one closed without an
// answer; waited for, it would hold the run for good.
class FRMSERVER_API ibClientFrameScenario : public ibClientFrameWorkspace {
public:

	using ibClientFrameWorkspace::ibClientFrameWorkspace;

	// A failure is the outcome's to tell, with its place (ibTestOutcome): said here as well, it would stand among what the code said.
	virtual void BackendError(const ibString&, const ibString&, const long, const ibString&) override {}

	// WHAT IS SHOWN IS DRAWN HERE, no client being there to ask for it: a control is what a person acts on once it has been drawn -
	// a table hears its rows from then on.
	virtual void RefreshFrame() override;

protected:

	virtual bool DoRequest(const ibDataNode& request, ibDataNode& response) override;
};

// …and its instance: a client of the testing application's kind, that no connection made.
class FRMSERVER_API ibClientInstanceScenario : public ibClientInstance {
public:

	explicit ibClientInstanceScenario(ibApplicationInstance* applicationInstance)
		: ibClientInstance(applicationInstance, ibGuid(ibGuid::newGuid()).str(), ibString(), ibProtocol::ibLogin::ibMode::Testing) {}

protected:

	virtual std::unique_ptr<ibClientFrame> CreateFrame(ibSessionHolder&& holder) override;
};

#endif
