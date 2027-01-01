#ifndef __MODULE_MANAGER_SCENARIO_H__
#define __MODULE_MANAGER_SCENARIO_H__

#include "backend/moduleManager/moduleManager.h"
#include "backend/metaCollection/metaScenarioObject.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <vector>

enum class ibTestResult : int { Passed = 0, Failed = 1, Skipped = 2 };

// How one test came out.
struct BACKEND_API ibTestOutcome {
	ibString     m_name;
	ibTestResult m_result = ibTestResult::Passed;
	ibString     m_said;               // what did not come out as expected, a line each, with its place in the module; why it was skipped
	std::int64_t m_milliseconds = 0;
};

// ⭐ WHAT THE SCENARIOS OF ONE RUN HAVE IN COMMON — values under names, left by one and read by another while they run beside each
// other, each in a session of its own. A value is kept, and handed out, as a copy: nothing of one session is touched by another.
// It goes with the run. In the script it is `Environment`, a scenario's own word.
class BACKEND_API ibScenarioEnvironment {
public:

	void Insert(const ibString& name, const ibValue& value);
	void Delete(const ibString& name);
	bool Property(const ibString& name, ibValue& found) const;
	// …waited for, that long at most: False — it did not come. The calling session cancelled meanwhile is out of it at once.
	bool WaitFor(const ibString& name, std::chrono::milliseconds wait, ibValue& found) const;

	// Its names as a script's member table asks them: a place once given to a name stays its own, deleted or not.
	long FindName(const ibString& name) const;
	long GetNameCount() const;
	const ibString& GetName(long place) const;

private:

	struct ibNamed {
		ibString m_name;
		ibValue  m_value;
		bool     m_stands = true;   // not deleted
	};

	// Under the lock: the place of that name, and what stands under it.
	long Find(const ibString& name) const;
	const ibNamed* FindStanding(const ibString& name) const;

	mutable std::mutex              m_mutex;
	mutable std::condition_variable m_changed;
	std::deque<ibNamed>             m_values;   // appended to alone, so a name's reference holds
};

void ibValueScenarioEnvironment_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

// …AND AS THE SCRIPT HOLDS IT: `Environment.Insert("Sale", ref)`, `Environment.Sale`, `Environment.WaitFor("Sale", 10)`.
class BACKEND_API ibValueScenarioEnvironment : public ibValueStaticMembers<&ibValueScenarioEnvironment_BindNames> {
	enum Func { enInsert, enDelete, enProperty, enWaitFor };
public:

	ibValueScenarioEnvironment() : ibValueStaticMembers(ibValueTypes::TYPE_VALUE) {}

	// The run's, in place of the one it was made with — a scenario run by itself has its own.
	void Join(const std::shared_ptr<ibScenarioEnvironment>& environment) { m_environment = environment; }

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	// A name left in it is read, and written anew, as a structure's field is.
	virtual long FindProp(const ibString& strPropName) const override { return m_environment->FindName(strPropName); }
	virtual long GetNProps() const override { return m_environment->GetNameCount(); }
	virtual const ibString& GetPropName(const long lPropNum) const override { return m_environment->GetName(lPropNum); }
	virtual bool IsPropReadable(const long lPropNum) const override { return lPropNum >= 0; }
	virtual bool IsPropWritable(const long lPropNum) const override { return lPropNum >= 0; }
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

private:

	std::shared_ptr<ibScenarioEnvironment> m_environment = std::make_shared<ibScenarioEnvironment>();
};

// THE ROOT MODULE OF AN EXTERNAL SCENARIO — a scenario has no object behind it, so the module is the manager's own, and what the
// other two give their object it gives its module: `Test`, `Expect…`, said without a prefix and known to no other module.
class BACKEND_API ibValueModuleRuntimeManagerExternalScenario : public ibValueModuleRuntimeManager {
public:

	explicit ibValueModuleRuntimeManagerExternalScenario(ibValueMetaObjectScenario* metaObject);
	virtual ~ibValueModuleRuntimeManagerExternalScenario();

	// Compiled under the application's modules; in the studio its text is only asked about.
	virtual bool CreateMainModule() override;
	virtual bool DestroyMainModule() override;

	// THE RUN, in the calling session and under the rights of whoever is in it: the body says the tests, and each is called in the
	// order said, OnStart before it; OnFinish after them all, whatever came before it. Each is a sandbox of its own
	// (ibSandboxScope): it writes, reads what it wrote, and all of it is taken back. What OnStart refuses is raised.
	virtual bool StartMainModule(const ibRuntimeRequest& request = ibRuntimeRequest()) override;
	virtual bool ExitMainModule(const ibRuntimeRequest& request = ibRuntimeRequest()) override { return true; }

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;

	// The run it is one of: what it has in common with the others, and who is told of each test - as it begins, its name alone, and
	// as it came out. Told on the thread that runs it.
	using ibTold = std::function<void(const ibTestOutcome& test, bool finished)>;
	void Join(const std::shared_ptr<ibScenarioEnvironment>& environment, const ibTold& told);

private:

	struct ibTest {
		ibString m_name;
		ibValue  m_function;
		ibString m_roles;   // for whom: names, a comma between; whoever has none of them skips it. None — for everybody
	};

	void FillTestMembers(ibMemberTable& helper) const;

	void Test(const ibString& name, const ibValue& function, const ibString& roles);
	// Out of the test that runs: there is nothing to test here, and why.
	void SkipTest(const ibString& reason);
	// What is expected: a difference is said of the test that runs, with the line it was met at, and the test goes on.
	void ExpectEqual(const ibValue& actual, const ibValue& expected, const ibString& said);
	void ExpectTrue(bool condition, const ibString& said);
	// What a person does in a form, by the same door their client uses: a control pressed, or a command of its bar by its name; a
	// value given to a field as if typed. What the person would not be offered — a button disabled, a page hidden — is refused.
	void Press(const ibValue& control, const ibString& command);
	void Enter(const ibValue& control, const ibValue& value);
	// …a refusal, its words holding `word` where one is given. A write refused inside has ended the test's transaction, as it does
	// anywhere: nothing more is written in that test.
	void ExpectError(const ibValue& function, const ibString& word);
	// Requests to that host are let out of the sandbox from here on, in every test of the scenario (ibValueHttpConnection::AllowHost) —
	// and the registration journal says which.
	void AllowRequests(const ibString& host);

	void Fail(const ibString& failure);

	const ibValuePtr<ibValueScenarioEnvironment> m_environment{ new ibValueScenarioEnvironment };
	ibTold                     m_told;
	std::vector<ibTest>        m_tests;
	ibTestOutcome*             m_running = nullptr;   // the test being called; none — between them
};

#endif
