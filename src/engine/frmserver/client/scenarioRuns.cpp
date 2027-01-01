////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : scenarios run, several beside each other, and how it goes
////////////////////////////////////////////////////////////////////////////

#include "scenarioRuns.h"

#include <algorithm>
#include <atomic>
#include <future>
#include <optional>

#include "backend/appData.h"
#include "backend/job/jobManager.h"   // StartBackground - the run, a tenant of the session that asked
#include "backend/logger/logger.h"
#include "backend/metaCollection/metaRoleObject.h"   // the roles a run is named
#include "backend/metadataApplication.h"
#include "backend/metadataScenario.h"
#include "backend/moduleManager/moduleManagerScenario.h"
#include "backend/session/session.h"
#include "backend/sheetFormat/sheetFormat.h"   // ibSheetFormatWriteTempFile — the outcomes, in a file of the client's
#include "backend/session/sessionRegistry.h"   // Attach — a person let in as a job lets one
#include "backend/session/workerPool.h"
#include "backend/system/value/valueDataComposition.h"   // the runs put out as a sheet
#include "backend/system/value/valueTable.h"
#include "core/fileKind.h"
#include "core/stringTokenizer.h"   // ibSplit
#include "frmserver/client/clientFrameScenario.h"

ibString ibScenarioLine::GetResultText() const
{
	switch (m_result) {
	case ibResult::Passed:  return _("Passed");
	case ibResult::Failed:  return _("Not passed");
	case ibResult::Skipped: return _("Skipped");
	case ibResult::Stopped: return _("Stopped");
	case ibResult::Message: return _("Message");
	}
	return ibString();
}

ibScenarioPerson ibScenarioPerson::FromUser(const ibUserInfo& user)
{
	return { user.m_strUserName, ibGuid(user.m_strUserGuid), {} };
}

ibScenarioPerson ibScenarioPerson::FromRoles(const ibString& roles)
{
	const ibUserInfo& asking = appData->GetUserInfo();
	ibScenarioPerson person;
	// A base nobody is registered in is worked in by nobody in particular, and so is its scenario.
	person.m_name = asking.IsOk() ? asking.m_strUserName : ibString(_("nobody in particular"));
	if (roles.IsEmpty())
		return person;
	ibString names;
	for (const ibString& said : ibSplit(roles, ibT(','))) {
		const ibString name = said.TrimAll();
		const ibValueMetaObjectRole* const role = activeMetaData->FindAnyObjectByFilter<ibValueMetaObjectRole>(name, g_metaRoleCLSID);
		if (role == nullptr)
			ibBackendException::Error(_("The application has no role '%s'"), name);
		person.m_roles.emplace_back(role->GetDocPath(), role->GetName(), role->GetAppMetaId(), role->GetRoleCompositionMode());
		names << (names.IsEmpty() ? ibT("") : ibT(", ")) << role->GetName();
	}
	person.m_name << ibT(" (") << names << ibT(")");
	return person;
}

// ONE THAT RUNS NOW — its client, and the work of its session; gone when both are.
struct ibScenarioRuns::ibWorking {
	size_t                                    m_turn = 0;
	std::unique_ptr<ibClientInstanceScenario> m_instance;
	std::future<void>                         m_work;
	std::atomic<bool>                         m_done{ false };
};

int ibScenarioRuns::GetNumber() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_number;
}

bool ibScenarioRuns::IsActive() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_active;
}

size_t ibScenarioRuns::GetLeft() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_active && !m_stopping ? m_turns.size() - m_next : 0;
}

std::vector<ibScenarioRuns::ibRunning> ibScenarioRuns::GetRunning() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	std::vector<ibRunning> running;
	for (const auto& [turn, one] : m_running)
		running.push_back(one);
	return running;
}

std::vector<ibScenarioLine> ibScenarioRuns::GetLines(size_t known) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return { m_lines.begin() + std::min(known, m_lines.size()), m_lines.end() };
}

bool ibScenarioRuns::Prepare(const std::vector<ibScenarioInfo>& scenarios, const std::vector<ibScenarioPerson>& people, int atOnce, int repeat)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_active)
		return false;
	m_scenarios = scenarios;
	m_people = people;
	m_atOnce = static_cast<size_t>(std::max(1, atOnce));
	m_turns.clear();
	for (int time = 0; time < std::max(1, repeat); ++time)
		for (size_t scenario = 0; scenario < m_scenarios.size(); ++scenario)
			for (size_t person = 0; person < m_people.size(); ++person)
				m_turns.push_back({ scenario, person });
	m_next = 0;
	m_running.clear();
	m_lines.clear();
	m_stopping = false;
	m_active = true;
	++m_number;
	return true;
}

void ibScenarioRuns::Stop()
{
	std::vector<std::shared_ptr<ibWorking>> working;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_stopping = true;
		working = m_working;
	}
	for (const std::shared_ptr<ibWorking>& one : working)
		if (const std::shared_ptr<ibSession> session = one->m_instance->ShareSession())
			session->Cancel();
}

std::shared_ptr<ibScenarioRuns::ibWorking> ibScenarioRuns::Begin(size_t turn, const std::shared_ptr<ibScenarioEnvironment>& environment)
{
	ibSession& asking = *ibSession::Current();
	const ibScenarioInfo& scenario = m_scenarios[m_turns[turn].m_scenario];
	const ibScenarioPerson& person = m_people[m_turns[turn].m_person];
	if (ibLogger* const journal = ibApplicationInstance::GetLogger())
		journal->Audit(ibT("testing"), ibT("scenario.run"),
			ibString::Format(_("%s is run as '%s', without the password; nothing it writes is kept"), scenario.m_strName, person.m_name));

	const auto working = std::make_shared<ibWorking>();
	working->m_turn = turn;
	working->m_instance = std::make_unique<ibClientInstanceScenario>(asking.GetApplicationInstance());
	if (!working->m_instance->CreateSession())
		ibBackendException::Error(_("The session of the run could not be made"));
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_running[turn] = { scenario.m_strName, person.m_name, ibString(), std::chrono::steady_clock::now() };
	}

	// One line of what came out, with what the code said to the person since the last.
	ibClientInstanceScenario* const instance = working->m_instance.get();
	const auto tell = [this, instance, &scenario, &person](ibScenarioLine line) {
		if (ibClientFrame* const frame = instance->GetFrame())
			for (const ibClientFrame::PendingMessage& message : frame->DrainPendingMessages())
				line.m_output << (line.m_output.IsEmpty() ? ibT("") : ibT("\n")) << message.text;
		if (line.m_result == ibScenarioLine::ibResult::Message && line.m_output.IsEmpty())
			return;
		line.m_scenario = scenario.m_strName;
		line.m_person = person.m_name;
		std::lock_guard<std::mutex> lock(m_mutex);
		m_lines.push_back(std::move(line));
	};
	const auto stopped = [tell](const ibString& why) {
		ibScenarioLine line;
		line.m_result = ibScenarioLine::ibResult::Stopped;
		line.m_said = why;
		tell(line);
	};
	// The work is waited out before any of it goes, the session that asks among the rest (Run).
	working->m_work = working->m_instance->ShareSession()->Submit([this, &scenario, &person, turn, environment, tell, stopped, &own = *working, &asking]() {
		try {
			// Its rights and its session module, which the policies read — in a sandbox, as everything of its kind (ibSessionKind::Testing).
			ibSession* const session = ibSession::Current();
			ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
			if (!(person.m_user.isValid() ? registry->Attach(session, person.m_user) : registry->Attach(session, asking, person.m_roles)))
				stopped(_("The person was not let in"));
			else {
				const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
				// Called by its guid while it runs: a stop in it is found in the list by that. One from a file is called as the file.
				if (opened->LoadFromBuffer(scenario.m_data, scenario.IsOk() ? scenario.m_strScenarioGuid : ibFileName(ibFileKind::Scenario, scenario.m_strName))) {
					opened->GetManagerModule()->Join(environment, [this, turn, tell](const ibTestOutcome& test, bool finished) {
						if (!finished) {
							std::lock_guard<std::mutex> lock(m_mutex);
							ibRunning& running = m_running[turn];
							running.m_test = test.m_name;
							running.m_began = std::chrono::steady_clock::now();
							return;
						}
						ibScenarioLine line;
						line.m_test = test.m_name;
						line.m_result = test.m_result == ibTestResult::Passed ? ibScenarioLine::ibResult::Passed
							: test.m_result == ibTestResult::Failed ? ibScenarioLine::ibResult::Failed : ibScenarioLine::ibResult::Skipped;
						line.m_said = test.m_said;
						line.m_milliseconds = test.m_milliseconds;
						tell(line);
					});
					try {
						opened->GetManagerModule()->StartMainModule();
					}
					catch (const ibCoreException& error) {
						stopped(error.GetErrorDescription());
					}
					opened->CloseDatabase(ibRuntimeRequest(forceCloseFlag));
				}
				else
					stopped(ibString::Format(_("The scenario '%s' could not be opened"), scenario.m_strName));
				ibScenarioLine rest;   // …said outside its tests
				rest.m_result = ibScenarioLine::ibResult::Message;
				tell(rest);
			}
		}
		catch (const ibCoreException& error) {
			stopped(error.GetErrorDescription());
		}
		catch (const std::exception& error) {   // …none of the platform's: the run is waited for until it says it is done
			stopped(ibString::FromUTF8(error.what()));
		}
		const std::shared_ptr<ibSession> waiting = asking.shared_from_this();   // …it may end as soon as this one says it is done
		own.m_done = true;
		if (ibWorkerPool* const pool = waiting->GetWorkerPool())
			pool->Wake(waiting.get());
	});
	return working;
}

void ibScenarioRuns::Run()
{
	ibSession* const session = ibSession::Current();
	const auto environment = std::make_shared<ibScenarioEnvironment>();
	const auto isDone = [](const std::shared_ptr<ibWorking>& working) { return working->m_done.load(); };
	// The turn of the next; none is left, or the run is being stopped - none.
	const auto next = [this]() -> std::optional<size_t> {
		std::lock_guard<std::mutex> lock(m_mutex);
		return !m_stopping && m_next < m_turns.size() ? std::optional<size_t>(m_next++) : std::nullopt;
	};
	const auto end = [this]() {
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_running.clear();
			m_active = false;
		}
		if (const std::shared_ptr<ibSession> asking = m_asking.Share())   // …which may be waiting for this (Wait)
			if (ibWorkerPool* const pool = asking->GetWorkerPool())
				pool->Wake(asking.get());
	};
	try {
		for (;;) {
			while (m_working.size() < m_atOnce) {
				const std::optional<size_t> turn = next();
				if (!turn)
					break;
				try {
					const std::shared_ptr<ibWorking> begun = Begin(*turn, environment);
					std::lock_guard<std::mutex> lock(m_mutex);
					m_working.push_back(begun);
				}
				catch (const ibBackendInterruptException&) {
					throw;
				}
				catch (const ibCoreException& error) {   // …no session for it: a line of its own, and the others are run
					ibScenarioLine line;
					line.m_scenario = m_scenarios[m_turns[*turn].m_scenario].m_strName;
					line.m_person = m_people[m_turns[*turn].m_person].m_name;
					line.m_result = ibScenarioLine::ibResult::Stopped;
					line.m_said = error.GetErrorDescription();
					std::lock_guard<std::mutex> lock(m_mutex);
					m_lines.push_back(std::move(line));
				}
			}
			if (m_working.empty())
				break;
			if (ibWorkerPool* const pool = session->GetWorkerPool())
				pool->Await(session, [&]() { return std::any_of(m_working.begin(), m_working.end(), isDone); });
			else
				m_working.front()->m_work.wait();
			// The ended are taken out under the lock, and go outside it: each takes its session down.
			std::vector<std::shared_ptr<ibWorking>> ended;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				const auto at = std::stable_partition(m_working.begin(), m_working.end(), [&](const std::shared_ptr<ibWorking>& one) { return !isDone(one); });
				ended.assign(at, m_working.end());
				m_working.erase(at, m_working.end());
				for (const std::shared_ptr<ibWorking>& one : ended)
					m_running.erase(one->m_turn);
			}
			for (const std::shared_ptr<ibWorking>& one : ended)
				one->m_work.get();
		}
	}
	catch (...) {
		// The window was closed, or the run cancelled there: what runs is stopped, and waited out - what it holds is here.
		Stop();
		for (const std::shared_ptr<ibWorking>& working : m_working)
			working->m_work.wait();
		std::vector<std::shared_ptr<ibWorking>> ended;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			ended.swap(m_working);
		}
		ended.clear();
		end();
		throw;
	}
	end();
}

std::shared_ptr<ibScenarioRuns> ibScenarioRuns::Current()
{
	return ibSession::Current()->Local<ibScenarioRuns>();
}

void ibScenarioRuns::Start()
{
	m_asking = ibSessionWatch(ibSession::Current());
	ibApplicationInstance::GetJobManager()->StartBackground([runs = shared_from_this()](ibSession*) {
		runs->Run();
		return ibValue();
	}, _("Testing"), ibJobTenancy::Tenant);
}

void ibScenarioRuns::Wait()
{
	ibSession* const session = ibSession::Current();
	if (ibWorkerPool* const pool = session->GetWorkerPool())
		pool->Await(session, [this]() { return !IsActive(); });
}

void ibScenarioRuns::ShowReport() const
{
	ibString title;
	std::shared_ptr<ibSpreadsheetObject> sheet = MakeReport(title);
	if (ibBackendDocFrame* const frame = ibSession::CurrentFrame(); frame != nullptr && sheet != nullptr)
		frame->ShowSpreadsheetDocument(title, sheet);
}

bool ibScenarioRuns::SaveReport(const ibString& file) const
{
	ibString title;
	const std::shared_ptr<ibSpreadsheetObject> sheet = MakeReport(title);
	return sheet != nullptr && ibSheetFormatWriteTempFile(file, *sheet);
}

ibScenarioRuns::ibCounts ibScenarioRuns::GetCounts() const
{
	ibCounts counts;
	for (const ibScenarioLine& line : GetLines()) {
		counts.m_passed  += line.m_result == ibScenarioLine::ibResult::Passed;
		counts.m_failed  += line.m_result == ibScenarioLine::ibResult::Failed || line.m_result == ibScenarioLine::ibResult::Stopped;
		counts.m_skipped += line.m_result == ibScenarioLine::ibResult::Skipped;
	}
	return counts;
}

std::shared_ptr<ibSpreadsheetObject> ibScenarioRuns::MakeReport(ibString& title) const
{
	const ibValuePtr<ibValueModelTable> rows(new ibValueModelTable);
	const std::pair<const ibChar*, ibString> fields[] = { { ibT("Scenario"), _("Scenario") }, { ibT("Person"), _("Run as") },
		{ ibT("Result"), _("Result") }, { ibT("Test"), _("Test") }, { ibT("Said"), _("What was said") }, { ibT("Milliseconds"), _("Milliseconds") } };
	std::vector<ibFieldDescription> titled;
	ibString query;
	std::vector<ibModelId> columns;
	const ibTypeDescription text(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(0)));   // of any length
	for (const auto& [name, title] : fields) {
		const bool figure = &title == &fields[std::size(fields) - 1].second;
		columns.push_back(rows->GetColumnCollection()->AddColumn(name, figure ? ibTypeDescription(g_valueNumberCLSID) : text, title)->GetColumnId());
		ibFieldDescription field;
		field.m_path = name;
		field.SayTitle(title);
		titled.push_back(field);
		query << (query.IsEmpty() ? ibT("SELECT ") : ibT(", ")) << ibT("T.") << name << ibT(" AS ") << name;
	}
	for (const ibScenarioLine& line : GetLines()) {
		rows->AppendRow({ { columns[0], line.m_scenario }, { columns[1], line.m_person }, { columns[2], line.GetResultText() },
			{ columns[3], line.m_test }, { columns[4], line.m_said.IsEmpty() ? line.m_output : line.m_said },
			{ columns[5], ibValue(static_cast<double>(line.m_milliseconds)) } });
	}

	const ibValuePtr<ibValueDataComposition> report(new ibValueDataComposition);
	report->ApplyQueryText(query + ibT(" FROM &Rows AS T"));   // …its parameter and its fields read from it
	ibCompositionDescription& composition = report->GetCompositionDesc();
	if (composition.m_selects.empty())
		composition.m_selects.emplace_back();
	composition.m_selects.front().m_fields = titled;
	composition.m_resources.push_back({ ibT("SUM"), ibT("Milliseconds") });
	ibOutputDescription output;
	output.m_name = ibT("Main");
	for (const ibChar* const key : { ibT("Scenario"), ibT("Person") }) {
		ibLevelDescription level;
		level.m_settings.m_group.Append(key);
		output.m_rowGroups.push_back(level);
	}
	output.m_rowGroups.emplace_back().m_kind = ibCompositionLevelKind::Details;
	ibVariantDescription& variant = composition.m_variants[0];
	const ibCounts counts = GetCounts();
	title = ibString::Format(_("How the scenarios came out. Tests: %d, passed: %d, failed: %d, skipped: %d"),
		counts.m_passed + counts.m_failed + counts.m_skipped, counts.m_passed, counts.m_failed, counts.m_skipped);
	variant.m_synonym = title;
	variant.m_settings.m_structure = { output };
	for (const ibChar* const shown : { ibT("Result"), ibT("Test"), ibT("Said"), ibT("Milliseconds") })
		variant.m_settings.m_selected.push_back(ibSelectedFieldDescription::Field(shown));
	report->SetParameter(ibT("Rows"), ibValue(rows));

	return report->Compose() ? report->GetSpreadsheetDocument() : nullptr;
}
