#ifndef __SCENARIO_RUNS_H__
#define __SCENARIO_RUNS_H__

// SCENARIOS RUN, AND HOW IT GOES — each in a client of its own with nobody at it (clientFrameScenario.h), as a person or under roles.
//
// ⭐ SEVERAL AT ONCE: the run is a tenant of the session that asks (ibJobTenancy::Tenant), which begins as many as were asked for and
// the next as one ends; the session itself is free meanwhile, to be asked how it goes and to stop. Cancelled, it passes that on.
//
// ⭐ EVERY RUN IS A SESSION OF ITS OWN, with the rights of the person chosen: what a role or a policy does to that person it does
// here. It is let in as a job is, and the application's start is not run in it — a scenario says what it needs. It has a frame and no
// window: a form opens and its button is pressed in code, and a question finds nobody to answer it.
//
// ⭐ LET IN WITHOUT THE PERSON'S PASSWORD — so it is the administrator's alone, nothing it writes is kept
// (ibSandboxScope), and each entry is said in the registration journal: who, as whom, for which scenario.

#include "backend/scenarioInfo.h"
#include "backend/session/sessionHolder.h"   // ibSessionWatch
#include "backend/userInfo.h"
#include "frmserver/frmserver.h"
#include "protocol/protocolTesting.h"   // ibScenarios::ibResult

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

// One line of what came out: a test, what stopped its scenario, or what that said outside its tests.
struct FRMSERVER_API ibScenarioLine {
	using ibResult = ibProtocol::ibSchema::ibScenarios::ibResult;

	ibString     m_scenario, m_person;   // which, and as whom
	ibString     m_test;
	ibResult     m_result = ibResult::Passed;
	ibString     m_said;                 // what did not come out as expected; why it was skipped, or stopped
	ibString     m_output;               // what the code said to the person meanwhile (Message), a line each
	std::int64_t m_milliseconds = 0;

	// How it came out, as a person reads it.
	ibString GetResultText() const;
};

// WHOM A SCENARIO IS RUN AS — a person of the base, with their own roles; or whoever asks, with theirs or under those named in place of
// them: what a role allows by itself, or several given together, whoever has them or nobody.
struct FRMSERVER_API ibScenarioPerson {

	static ibScenarioPerson FromUser(const ibUserInfo& user);
	// …names, a comma between; none — whoever asks, as they are. Raises a name that is no role's.
	static ibScenarioPerson FromRoles(const ibString& roles = ibString());

	ibString                            m_name;    // in the outcomes, and in the journal
	ibGuid                              m_user;    // not valid — whoever asks
	std::vector<ibUserInfo::ibUserRole> m_roles;
};

// SCENARIOS RUN AS PEOPLE, so many at once — and how it goes, asked from any thread. What ran last stays to be read and put out until
// the next begins.
class FRMSERVER_API ibScenarioRuns : public std::enable_shared_from_this<ibScenarioRuns> {
public:

	// THE CURRENT SESSION'S, made as they are first asked for.
	static std::shared_ptr<ibScenarioRuns> Current();

	// One of them that runs now.
	struct ibRunning {
		ibString                              m_scenario, m_person, m_test;   // the test it is at; none - at what stands outside them
		std::chrono::steady_clock::time_point m_began;                          // …that test; the scenario itself, before its first

		std::int64_t GetMilliseconds() const {
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_began).count();
		}
	};

	// Each scenario as each person, that many times: what is to be run, in place of what ran before. False — one runs, and has to end or
	// be stopped first.
	bool Prepare(const std::vector<ibScenarioInfo>& scenarios, const std::vector<ibScenarioPerson>& people, int atOnce, int repeat);
	// …AND RUN, the session that asks free meanwhile; or waiting until all of it has ended, its other work done as it comes.
	void Start();
	void Wait();
	// Nothing more is begun, and what runs is stopped.
	void Stop();

	int                         GetNumber() const;   // which run it is, from 1; none ran — 0
	bool                        IsActive() const;
	size_t                      GetLeft() const;     // waiting their turn
	std::vector<ibRunning>      GetRunning() const;
	std::vector<ibScenarioLine> GetLines(size_t known = 0) const;   // past the first `known`

	// HOW THEY CAME OUT, A SHEET - each test a row under its scenario and whoever it was run as, how many of them passed above: a
	// composition over the rows, put out as a list is. In a tab of its own, or in a file of the client's (ibTempFile), by its extension.
	void ShowReport() const;
	bool SaveReport(const ibString& file) const;

	// …and how many tests each way, one that was stopped among the failed.
	struct ibCounts {
		int m_passed = 0, m_failed = 0, m_skipped = 0;
	};
	ibCounts GetCounts() const;

private:

	// The sheet, and what it is headed by.
	std::shared_ptr<class ibSpreadsheetObject> MakeReport(ibString& title) const;

	struct ibTurn {
		size_t m_scenario, m_person;
	};
	struct ibWorking;

	// In the tenant: to the end, and one of them. Cancelled, what runs is stopped and waited out - what it holds is here.
	void Run();
	std::shared_ptr<ibWorking> Begin(size_t turn, const std::shared_ptr<class ibScenarioEnvironment>& environment);

	std::vector<ibScenarioInfo>   m_scenarios;
	std::vector<ibScenarioPerson> m_people;
	std::vector<ibTurn>           m_turns;
	size_t                        m_atOnce = 1;

	mutable std::mutex           m_mutex;   // …and how it goes, under it
	std::vector<std::shared_ptr<ibWorking>> m_working;   // changed by Run alone
	ibSessionWatch               m_asking;               // who began it, and may be waiting for its end
	int                          m_number = 0;
	size_t                       m_next = 0;
	bool                         m_active = false, m_stopping = false;
	std::map<size_t, ibRunning>  m_running;   // by its turn
	std::vector<ibScenarioLine>  m_lines;
};

#endif
