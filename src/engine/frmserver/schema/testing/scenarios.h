#ifndef __SCHEMA_SCENARIOS_H__
#define __SCHEMA_SCENARIOS_H__

// THE SCENARIOS ATTACHED TO THE BASE (backend/scenarioInfo.h) — the studio's Administration → Testing, where they are made, opened,
// taken in and handed out, and the testing application's window, where they are run and told how they came out (client/scenarioRuns.h).

#include "frmserver/schema/clientSchema.h"

class FRMSERVER_API ibSchemaScenarios : public ibClientSchema {
public:

	// The application's right to administer the data.
	virtual bool AccessRight(const ibSession& session) const override;

	// …{Id, Name, Changed}, the users and the roles, or how the run goes (ibProtocol::ibSchema::ibScenarios).
	virtual void Build(const ibSession& session, const ibDataNode& args, ibDataNode& result) const override;

	// Open of a scenario, Create, Set, Load, Save and Remove — the studio's; Start — whoever asks.
	virtual std::function<void()> Command(const ibSession& session, std::int32_t command,
		const ibDataNode& args, ibProtocol::ibRefusal& refusal, ibString& error) const override;
};

#endif
