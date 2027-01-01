////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the root module of a scenario - the tests it says, and how each is run
////////////////////////////////////////////////////////////////////////////

#include "moduleManagerScenario.h"

#include "backend/appData.h"
#include "backend/backend_mainFrame.h"               // RefreshFrame — what a person acts on is drawn first
#include "backend/logger/logger.h"                   // the registration journal: every test and how it came out
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/system/systemManager.h"            // IsInRole — whom a test is for
#include "backend/system/value/valueHttp.h"          // AllowHost — whom a scenario may ask over the network
#include "core/stringTokenizer.h"                    // ibSplit — the roles a test names

#include <algorithm>
#include <optional>

namespace {

enum ibScenarioProc { enTest = 1, enSkipTest, enExpectEqual, enExpectTrue, enExpectError, enPress, enEnter, enAllowRequests };

// THE PLACE IN THE MODULE THAT RUNS NOW, as an error names its own: `{Scenario.Stock.Module(12)}`.
ibString Place()
{
	const ibProcUnitState* const state = ibSession::GetPUState();
	const ibRunContext* const context = state != nullptr ? state->GetCurrentRunContext() : nullptr;
	const unsigned int line = context != nullptr ? context->GetLineNumber() : 0;
	return line != 0 ? ibString::Format(ibT("{%s(%u)}: "), context->GetByteCode()->m_strModuleName, line) : ibString();
}

ibValue Called(const ibValue& function)
{
	ibValue callable = function, answer;
	InvokeLambda(callable, nullptr, 0, answer);
	return answer;
}

} // namespace

long ibScenarioEnvironment::Find(const ibString& name) const
{
	for (size_t place = 0; place < m_values.size(); ++place)
		if (m_values[place].m_name.IsSameAs(name, false))
			return static_cast<long>(place);
	return ibNOT_FOUND;
}

const ibScenarioEnvironment::ibNamed* ibScenarioEnvironment::FindStanding(const ibString& name) const
{
	const long place = Find(name);
	return place != ibNOT_FOUND && m_values[place].m_stands ? &m_values[place] : nullptr;
}

void ibScenarioEnvironment::Insert(const ibString& name, const ibValue& value)
{
	const ibValue copy = value.CloneValue();
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const long place = Find(name);
		ibNamed& named = place != ibNOT_FOUND ? m_values[place] : m_values.emplace_back();
		if (place == ibNOT_FOUND)
			named.m_name = name;
		named.m_value = copy;
		named.m_stands = true;
	}
	m_changed.notify_all();
}

void ibScenarioEnvironment::Delete(const ibString& name)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (const long place = Find(name); place != ibNOT_FOUND) {
		m_values[place].m_value = ibValue();
		m_values[place].m_stands = false;
	}
}

bool ibScenarioEnvironment::Property(const ibString& name, ibValue& found) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const ibNamed* const named = FindStanding(name);
	if (named != nullptr)
		found = named->m_value.CloneValue();
	return named != nullptr;
}

bool ibScenarioEnvironment::WaitFor(const ibString& name, std::chrono::milliseconds wait, ibValue& found) const
{
	const std::atomic<ibRunState>* const run = ibSession::Current()->RunState();
	const auto end = std::chrono::steady_clock::now() + wait;
	std::unique_lock<std::mutex> lock(m_mutex);
	for (;;) {
		if (const ibNamed* const named = FindStanding(name)) {
			found = named->m_value.CloneValue();
			return true;
		}
		if (ibRunCancelled(run))
			ibBackendInterruptException::Error();
		const auto now = std::chrono::steady_clock::now();
		if (now >= end)
			return false;
		// …in short waits: a cancel does not come by this condition.
		m_changed.wait_until(lock, std::min(end, now + std::chrono::milliseconds(100)));
	}
}

long ibScenarioEnvironment::FindName(const ibString& name) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return FindStanding(name) != nullptr ? Find(name) : ibNOT_FOUND;
}

long ibScenarioEnvironment::GetNameCount() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return static_cast<long>(m_values.size());
}

const ibString& ibScenarioEnvironment::GetName(long place) const
{
	static const ibString s_absent;
	std::lock_guard<std::mutex> lock(m_mutex);
	return place >= 0 && static_cast<size_t>(place) < m_values.size() ? m_values[place].m_name : s_absent;
}

void ibValueScenarioEnvironment_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendProc(ibT("Insert"), 2, ibT("Insert(name : string, value : any)"));
	helper.AppendProc(ibT("Delete"), 1, ibT("Delete(name : string)"));
	helper.AppendFunc(ibT("Property"), 2, ibT("Property(name : string, value : any) : boolean"));
	helper.AppendFunc(ibT("WaitFor"), 2, ibT("WaitFor(name : string, seconds : number = 10) : any"));
}

bool ibValueScenarioEnvironment::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum) {
	case enInsert:
		m_environment->Insert(paParams[0]->GetString(), lSizeArray > 1 ? *paParams[1] : ibValue());
		return true;
	case enDelete:
		m_environment->Delete(paParams[0]->GetString());
		return true;
	}
	return false;
}

bool ibValueScenarioEnvironment::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum) {
	case enProperty:
		pvarRetValue = m_environment->Property(paParams[0]->GetString(), *paParams[1]);
		return true;
	case enWaitFor: {
		const int seconds = lSizeArray > 1 && !paParams[1]->IsEmpty() ? paParams[1]->GetInteger() : 10;
		if (!m_environment->WaitFor(paParams[0]->GetString(), std::chrono::seconds(seconds), pvarRetValue))
			ibBackendRuntimeException::Error(_("WaitFor: nobody left '%s' in %d s"), paParams[0]->GetString(), seconds);
		return true;
	}
	}
	return false;
}

bool ibValueScenarioEnvironment::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	m_environment->Insert(m_environment->GetName(lPropNum), varPropVal);
	return true;
}

bool ibValueScenarioEnvironment::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	return m_environment->Property(m_environment->GetName(lPropNum), pvarPropVal);
}

ibValueModuleRuntimeManagerExternalScenario::ibValueModuleRuntimeManagerExternalScenario(ibValueMetaObjectScenario* metaObject)
	: ibValueModuleRuntimeManager(appEnv::ActiveMetaData(), metaObject->GetScenarioModule())
{
	m_members.Bind(this, &ibValueModuleRuntimeManagerExternalScenario::FillTestMembers);
}

ibValueModuleRuntimeManagerExternalScenario::~ibValueModuleRuntimeManagerExternalScenario()
{
	DestroyMainModule();
}

void ibValueModuleRuntimeManagerExternalScenario::Join(const std::shared_ptr<ibScenarioEnvironment>& environment, const ibTold& told)
{
	m_environment->Join(environment);
	m_told = told;
}

void ibValueModuleRuntimeManagerExternalScenario::FillTestMembers(ibMemberTable& helper) const
{
	helper.AppendProc(ibT("Test"), 3, ibT("Test(name : string, function : function, roles : string = \"\")"), enTest);
	helper.AppendProc(ibT("SkipTest"), 1, ibT("SkipTest(reason : string)"), enSkipTest);
	helper.AppendProc(ibT("ExpectEqual"), 3, ibT("ExpectEqual(actual : any, expected : any, text : string = \"\")"), enExpectEqual);
	helper.AppendProc(ibT("ExpectTrue"), 2, ibT("ExpectTrue(condition : boolean, text : string = \"\")"), enExpectTrue);
	helper.AppendProc(ibT("ExpectError"), 2, ibT("ExpectError(function : function, word : string = \"\")"), enExpectError);
	helper.AppendProc(ibT("Press"), 2, ibT("Press(control : control, command : string = \"\")"), enPress);
	helper.AppendProc(ibT("Enter"), 2, ibT("Enter(control : control, value : any)"), enEnter);
	helper.AppendProc(ibT("AllowRequests"), 1, ibT("AllowRequests(host : string)"), enAllowRequests);
}

bool ibValueModuleRuntimeManagerExternalScenario::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	const auto text = [&](const long at) { return lSizeArray > at ? paParams[at]->GetString() : ibString(); };
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueModuleRuntimeManagerExternalScenario::FillTestMembers)) {
	case enTest:        Test(text(0), *paParams[1], text(2)); return true;
	case enSkipTest:    SkipTest(text(0)); return true;
	case enExpectEqual: ExpectEqual(*paParams[0], *paParams[1], text(2)); return true;
	case enExpectTrue:  ExpectTrue(paParams[0]->GetBoolean(), text(1)); return true;
	case enExpectError: ExpectError(*paParams[0], text(1)); return true;
	case enPress:       Press(*paParams[0], text(1)); return true;
	case enEnter:       Enter(*paParams[0], *paParams[1]); return true;
	case enAllowRequests: AllowRequests(text(0)); return true;
	}
	return ibValueModuleRuntimeManager::CallAsProc(lMethodNum, paParams, lSizeArray);
}

bool ibValueModuleRuntimeManagerExternalScenario::CreateMainModule()
{
	if (m_initialized)
		return true;

	ibRuntimeModuleDataObject::SetParent(ibSession::EditModuleManagerFor(appEnv::ActiveMetaData()));
	BindContextVariable(ibT("ThisObject"), this);
	BindContextVariable(ibT("Environment"), m_environment);
	if (!appData->StudioMode()) {
		InitializeRuntime();
		Compile();   // …refused in its own words
	}
	InvalidateNames();
	m_initialized = true;
	return true;
}

bool ibValueModuleRuntimeManagerExternalScenario::DestroyMainModule()
{
	if (!m_initialized)
		return true;
	m_tests.clear();   // …their functions are the module's, and go before it
	ResetByteCode();
	ResetRuntime();
	m_initialized = false;
	return true;
}

void ibValueModuleRuntimeManagerExternalScenario::Test(const ibString& name, const ibValue& function, const ibString& roles)
{
	for (const ibTest& test : m_tests)
		if (test.m_name.IsSameAs(name, false))
			ibBackendRuntimeException::Error(_("Test: '%s' is said twice, and an outcome is told by its test's name"), name);
	m_tests.push_back({ name, function, roles });
}

void ibValueModuleRuntimeManagerExternalScenario::SkipTest(const ibString& reason)
{
	if (m_running == nullptr)
		ibBackendRuntimeException::Error(_("SkipTest is said inside a test"));
	m_running->m_result = ibTestResult::Skipped;
	m_running->m_said = reason;
	ibBackendRuntimeException::Error(ibT("%s"), reason);   // out of the test's function
}

void ibValueModuleRuntimeManagerExternalScenario::Fail(const ibString& failure)
{
	if (m_running == nullptr)   // expected of no test: of the scenario itself, which it stops
		ibBackendRuntimeException::Error(ibT("%s"), failure);
	if (m_running->m_result == ibTestResult::Skipped)
		return;   // nothing is expected of it any more
	m_running->m_result = ibTestResult::Failed;
	m_running->m_said << (m_running->m_said.IsEmpty() ? ibT("") : ibT("\n")) << failure;
}

void ibValueModuleRuntimeManagerExternalScenario::ExpectEqual(const ibValue& actual, const ibValue& expected, const ibString& said)
{
	if (actual.CompareValueEQ(expected))
		return;
	const ibString what = said.IsEmpty() ? ibString() : said + ibT(": ");
	Fail(Place() + ibString::Format(_("%sexpected '%s', and it is '%s'"), what, expected.GetString(), actual.GetString()));
}

void ibValueModuleRuntimeManagerExternalScenario::ExpectTrue(bool condition, const ibString& said)
{
	if (!condition)
		Fail(Place() + (said.IsEmpty() ? ibString(_("expected True, and it is False")) : said));
}

void ibValueModuleRuntimeManagerExternalScenario::ExpectError(const ibValue& function, const ibString& word)
{
	const ibString place = Place();
	std::optional<ibString> refusal;
	try {
		Called(function);
	}
	catch (const ibBackendInterruptException&) {
		throw;   // the run is being stopped: no refusal of the code's
	}
	catch (const ibCoreException& error) {
		refusal = error.GetErrorDescription();
	}
	if (!refusal)
		Fail(place + (word.IsEmpty() ? ibString(_("expected a refusal, and there was none"))
			: ibString::Format(_("expected a refusal with '%s', and there was none"), word)));
	else if (!word.IsEmpty() && !refusal->Lower().Contains(word.Lower()))
		Fail(place + ibString::Format(_("expected a refusal with '%s', and it was: %s"), word, *refusal));
}

namespace {

// …as it stands on the screen now: a person acts on what they see.
ibBackendControlFrame& ControlOf(const ibValue& control)
{
	ibBackendControlFrame* found = nullptr;
	if (!control.ConvertToValue(found))
		ibBackendRuntimeException::Error(_("'%s' is no control of a form"), control.GetClassName());
	if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
		frame->RefreshFrame();
	return *found;
}

} // namespace

void ibValueModuleRuntimeManagerExternalScenario::Press(const ibValue& control, const ibString& command)
{
	if (!ControlOf(control).Press(command))
		ibBackendRuntimeException::Error(_("Press: a person is not offered '%s' now - its form is not open, or it is hidden, disabled or not there"),
			command.IsEmpty() ? control.GetString() : command);
}

void ibValueModuleRuntimeManagerExternalScenario::Enter(const ibValue& control, const ibValue& value)
{
	if (!ControlOf(control).Enter(value))
		ibBackendRuntimeException::Error(_("Enter: a person cannot change '%s' now - its form is not open, or it is hidden, disabled or read-only"),
			control.GetString());
}

void ibValueModuleRuntimeManagerExternalScenario::AllowRequests(const ibString& host)
{
	ibValueHttpConnection::AllowHost(host);
	// What reaches another system from a run that keeps nothing is known to whoever looks after the base.
	if (ibLogger* const journal = ibApplicationInstance::GetLogger())
		journal->Audit(ibT("testing"), ibT("scenario.requests"),
			ibString::Format(_("%s may ask %s: what is asked there stays there"), GetMetaForCompile()->GetParent()->GetName(), host));
}

bool ibValueModuleRuntimeManagerExternalScenario::StartMainModule(const ibRuntimeRequest& /*request*/)
{
	if (!m_initialized)
		return false;
	m_tests.clear();
	ibSession* const session = ibSession::Current();
	ibLogger* const journal = ibApplicationInstance::GetLogger();
	const ibString name = GetMetaForCompile()->GetParent()->GetName();

	std::exception_ptr stopped;
	try {
		// The body says the tests - a line of it beside them may write as well.
		{
			const ibSandboxScope tried(session);
			ibRuntimeModuleDataObject::Run();
		}
		for (const ibTest& test : m_tests) {
			ibTestOutcome outcome;
			outcome.m_name = test.m_name;
			m_running = &outcome;
			if (m_told)
				m_told(outcome, false);
			bool started = false;
			auto began = std::chrono::steady_clock::now();
			try {
				const ibSandboxScope tried(session);
				const std::vector<ibString> roles = ibSplit(test.m_roles, ibT(','));
				if (!test.m_roles.IsEmpty() && std::none_of(roles.begin(), roles.end(), [](const ibString& role) {
						return ibValueSystemFunction::IsInRole(ibValue(role.Strip(ibString::both))); })) {
					outcome.m_result = ibTestResult::Skipped;
					outcome.m_said = ibString::Format(_("it is for %s"), test.m_roles);
				}
				else {
					ExecAsProc(ibT("OnStart"));
					started = true;
					began = std::chrono::steady_clock::now();
					// A function that says how it came out — False is a test that did not pass.
					const ibValue answer = Called(test.m_function);
					if (answer.GetType() == ibValueTypes::TYPE_BOOLEAN && !answer.GetBoolean())
						Fail(_("the test answered False"));
				}
			}
			catch (const ibBackendInterruptException&) {
				m_running = nullptr;
				throw;
			}
			catch (const ibCoreException& error) {
				if (!started) {   // nothing to begin with: none of the tests has
					m_running = nullptr;
					throw;
				}
				Fail(error.GetErrorDescription());
			}
			outcome.m_milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
			m_running = nullptr;

			// ⭐ EVERY TEST IN THE REGISTRATION JOURNAL: it is written past the sandbox, and stays when that goes.
			if (journal != nullptr)
				journal->Audit(ibT("testing"), outcome.m_result == ibTestResult::Passed ? ibT("test.passed")
						: outcome.m_result == ibTestResult::Failed ? ibT("test.failed") : ibT("test.skipped"),
					outcome.m_result == ibTestResult::Passed
						? ibString::Format(_("%s: %s - passed, %d ms"), name, outcome.m_name, static_cast<int>(outcome.m_milliseconds))
					: outcome.m_result == ibTestResult::Failed
						? ibString::Format(_("%s: %s - FAILED. %s"), name, outcome.m_name, outcome.m_said)
						: ibString::Format(_("%s: %s - skipped: %s"), name, outcome.m_name, outcome.m_said));
			if (m_told)
				m_told(outcome, true);
		}
	}
	catch (...) {
		stopped = std::current_exception();
	}
	try {
		const ibSandboxScope tried(session);
		ExecAsProc(ibT("OnFinish"));
	}
	catch (const ibCoreException&) {
		if (!stopped)
			throw;   // …else what stopped the scenario is the reason, not what its end stumbled over
	}
	if (stopped)
		std::rethrow_exception(stopped);
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueModuleRuntimeManagerExternalScenario, "ExternalScenarioModuleManager", system_to_clsid("SO_ESCM"));
SYSTEM_TYPE_REGISTER(ibValueScenarioEnvironment, "ScenarioEnvironment", system_to_clsid("VL_SENV"));
