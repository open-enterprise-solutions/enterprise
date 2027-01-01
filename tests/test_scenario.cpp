// =============================================================================
// A SCENARIO — tests of the application, written as the platform's are (metaScenarioObject.h), a file attached to the base's list
// (scenarioInfo.h).
//
// The module says its tests, the run calls them one after another, each in the session's sandbox (ibSandboxScope), and
// nothing any of them wrote is there afterwards: not a document, not a number given out, not what one test leaves for the next -
// not even what the code committed by itself. A test that failed does not stop the others, a test for a role is skipped for
// whoever has none, and what a rollback would not take back is refused.
//
// One document in an application in memory, on SQLite in a file (numbers are given out on a connection of their own), laid out
// as test_beforeWriteMode.cpp lays its orders.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
#include <set>
#include <thread>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/procUnitState.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metadataScenario.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/query/columnLayout.h"
#include "backend/scenarioInfo.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/system/systemManager.h"
#include "backend/userInfo.h"

namespace {

struct ScenarioFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString                               dbPath;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectDocument* orders = nullptr;
	ibValueMetaObjectRole*     role   = nullptr;
	ibScenarioInfo             scenario;
	std::shared_ptr<ibSession> session;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		dbPath = wxFileName::CreateTempFileName(wxT("oesscn"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);
	}

	// A scenario's file, of that module.
	static ibScenarioInfo Scenario(const ibString& name, const ibString& module) {
		const std::shared_ptr<ibMetaDataScenario> made = ibMetaData::MakeShared<ibMetaDataScenario>();
		made->GetScenario()->SetName(name);
		made->GetScenario()->GetScenarioModule()->SetModuleText(module);
		ibScenarioInfo info;
		info.m_strScenarioGuid = ibGuid(ibGuid::newGuid()).str();
		info.m_strName = name;
		EXPECT_TRUE(made->SaveToBuffer(info.m_data));
		return info;
	}

	// The application, run, a clerk in it, and the scenario of that module.
	void Open(const ibString& module) {
		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		orders = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		role   = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_TRUE(orders != nullptr && role != nullptr);
		orders->SetName(wxT("Orders"));
		role->SetName(wxT("Clerk"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + orders->GetQueryable()->GetQueryTableName() + wxT(" (") + FieldList(orders) + wxT(")"));
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE sys_sequence (interval INTEGER, meta_guid TEXT, prefix TEXT, number INTEGER)"));
		db->RunQuery(wxT("%s"), wxT("CREATE UNIQUE INDEX sequence_index ON sys_sequence (interval, meta_guid, prefix)"));

		session = std::make_shared<ibSession>(wxT("clerk"), ibSessionKind::Testing);
		ibUserInfo user;
		user.m_strUserGuid = wxT("33333333-3333-3333-3333-333333333333");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibApplicationInstance::GetSessionRegistry()->InstallUser(session.get(), user);
		ibSessionScope bound(session.get());
		ASSERT_NE(session->CreateRoot(cfg.get()), nullptr);
		ASSERT_TRUE(session->CompileRoot());
		scenario = Scenario(wxT("Stock"), module);
	}

	void TearDown() override {
		if (session) {
			ibSessionScope bound(session.get());
			session->ClearRoot();
		}
		session.reset();
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		for (const wxChar* tail : { wxT(""), wxT("-wal"), wxT("-shm") })
			if (!dbPath.IsEmpty() && wxFileExists(dbPath + tail))
				wxRemoveFile(dbPath + tail);
	}

	static ibString FieldList(const ibValueMetaObjectRecordDataMutableRef* object) {
		ibString list, key;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : object->GetQueryable()->GetQueryColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : object->GetQueryable()->GetPrimaryKeyColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				key << (key.IsEmpty() ? wxT("") : wxT(", ")) << field;
		return key.IsEmpty() ? list : list + wxT(", PRIMARY KEY (") + key + wxT(")");
	}
	static ibString SqliteTypeOf(const ibString& field) {
		if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
		if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
		if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
		return wxT(" INTEGER");
	}

	// The rows of a table as the base has them, whoever reads it.
	int Rows(const ibString& table) {
		return db->GetSingleResultInt(wxT("SELECT COUNT(*) FROM ") + table, 1);
	}
	int Orders() { return Rows(orders->GetQueryable()->GetQueryTableName()); }

	std::vector<ibTestOutcome> Run(ibString* stopped = nullptr, const std::shared_ptr<ibScenarioEnvironment>& environment = std::make_shared<ibScenarioEnvironment>()) {
		ibSessionScope bound(session.get());
		ibString why;
		std::vector<ibTestOutcome> outcomes;
		const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
		EXPECT_TRUE(opened->LoadFromBuffer(scenario.m_data, wxT("Stock.osc")));
		EXPECT_EQ(opened->GetScenario()->GetName(), scenario.m_strName);
		opened->GetManagerModule()->Join(environment, [&outcomes](const ibTestOutcome& test, bool finished) {
			if (finished)
				outcomes.push_back(test);
		});
		try {
			opened->GetManagerModule()->StartMainModule();
		}
		catch (const ibCoreException& error) {
			why = error.GetErrorDescription();
		}
		opened->CloseDatabase(ibRuntimeRequest(forceCloseFlag));
		if (stopped != nullptr)
			*stopped = why;
		else
			EXPECT_TRUE(why.IsEmpty()) << why;
		EXPECT_FALSE(ibBackendException::IsEvalSandbox()) << "the run is over";
		return outcomes;
	}
	// `name=result`, one after another: P passed, F failed, S skipped.
	static ibString Told(const std::vector<ibTestOutcome>& outcomes) {
		ibString told;
		for (const ibTestOutcome& outcome : outcomes)
			told << (told.IsEmpty() ? wxT("") : wxT(" ")) << outcome.m_name << wxT("=")
				<< (outcome.m_result == ibTestResult::Passed ? wxT("P") : outcome.m_result == ibTestResult::Failed ? wxT("F") : wxT("S"));
		return told;
	}
};

// An order written, and how many the base holds - as a scenario's module says them.
const ibString kWords =
	wxT("Function Written() {\n")
	wxT("\torder = Documents.Orders.CreateDocument();\n")
	wxT("\torder.Date = Date(2026, 1, 5);\n")
	wxT("\torder.Write();\n")
	wxT("\treturn order;\n")
	wxT("}\n")
	wxT("Function Held() {\n")
	wxT("\tq = new Query(\"SELECT COUNT(*) AS N FROM Document.Orders\");\n")
	wxT("\trows = q.Execute().Select();\n")
	wxT("\trows.Next();\n")
	wxT("\treturn rows.N;\n")
	wxT("}\n");

} // namespace

TEST_F(ScenarioFix, EachTestStartsFromWhatOnStartPreparedAndNothingStays)
{
	Open(kWords +
		wxT("Procedure OnStart() {\n\tWritten();\n}\n")
		wxT("Test(\"First\", function () {\n\tExpectEqual(Held(), 1);\n\tWritten();\n\tExpectEqual(Held(), 2);\n});\n")
		wxT("Test(\"Second\", function () {\n\tExpectEqual(Held(), 1, \"what the first wrote\");\n\tWritten();\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;

	const std::vector<ibTestOutcome> outcomes = Run();
	EXPECT_EQ(Told(outcomes), ibString(wxT("First=P Second=P"))) << (outcomes.empty() ? ibString() : outcomes.back().m_said);
	EXPECT_EQ(Orders(), 0);
	// …and the numbers it was given are the base's to give again.
	EXPECT_EQ(Rows(wxT("sys_sequence")), 0);
	EXPECT_EQ(Told(Run()), ibString(wxT("First=P Second=P"))) << "run again, it finds the base as it was";
}

TEST_F(ScenarioFix, ATestThatFailsSaysWhereAndDoesNotStopTheNext)
{
	Open(kWords +
		wxT("Test(\"Wrong\", function () {\n\tExpectEqual(Held(), 5, \"on the shelf\");\n\tExpectTrue(False);\n});\n")
		wxT("Test(\"Raises\", function () {\n\tRaise(\"no such warehouse\");\n});\n")
		wxT("Test(\"SaysNo\", function () {\n\treturn False;\n});\n")
		wxT("Test(\"Right\", function () {\n\tWritten();\n\treturn Held() == 1;\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;

	const std::vector<ibTestOutcome> outcomes = Run();
	ASSERT_EQ(Told(outcomes), ibString(wxT("Wrong=F Raises=F SaysNo=F Right=P")));
	EXPECT_NE(outcomes[0].m_said.Find(wxT("on the shelf")), wxNOT_FOUND) << outcomes[0].m_said;
	EXPECT_NE(outcomes[0].m_said.Find(wxT("\n")), wxNOT_FOUND) << "both of what did not come out: " << outcomes[0].m_said;
	EXPECT_NE(outcomes[1].m_said.Find(wxT("no such warehouse")), wxNOT_FOUND) << outcomes[1].m_said;
}

TEST_F(ScenarioFix, ARefusalIsExpectedByItsWords)
{
	Open(kWords +
		wxT("Test(\"Refused\", function () {\n")
		wxT("\tExpectError(function () {\n\t\tWritten();\n\t\tRaise(\"the period is closed\");\n\t}, \"period\");\n});\n")
		wxT("Test(\"Another\", function () {\n\tExpectError(function () {\n\t\tRaise(\"no goods\");\n\t}, \"period\");\n});\n")
		wxT("Test(\"None\", function () {\n\tExpectError(function () {\n\t\tHeld();\n\t});\n});\n")
		wxT("Test(\"After\", function () {\n\tExpectEqual(Held(), 0);\n\tWritten();\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;

	const std::vector<ibTestOutcome> outcomes = Run();
	ASSERT_EQ(Told(outcomes), ibString(wxT("Refused=P Another=F None=F After=P"))) << (outcomes.empty() ? ibString() : outcomes[0].m_said);
	EXPECT_NE(outcomes[1].m_said.Find(wxT("no goods")), wxNOT_FOUND) << "the refusal there was: " << outcomes[1].m_said;
}

TEST_F(ScenarioFix, ATestForARoleIsSkippedForWhoeverHasNone)
{
	Open(
		wxT("Test(\"Mine\", function () {\n\tExpectTrue(True);\n}, \"Administrator, Clerk\");\n")
		wxT("Test(\"Theirs\", function () {\n\tExpectTrue(False);\n}, \"Administrator\");\n")
		wxT("Test(\"NotHere\", function () {\n\tSkipTest(\"no scales on this computer\");\n\tExpectTrue(False);\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;

	const std::vector<ibTestOutcome> outcomes = Run();
	ASSERT_EQ(Told(outcomes), ibString(wxT("Mine=P Theirs=S NotHere=S")));
	EXPECT_NE(outcomes[1].m_said.Find(wxT("Administrator")), wxNOT_FOUND) << outcomes[1].m_said;
	EXPECT_EQ(outcomes[2].m_said, ibString(wxT("no scales on this computer")));
}

TEST_F(ScenarioFix, OnFinishIsCalledWhateverStoppedTheScenario)
{
	Open(kWords +
		wxT("Procedure OnStart() {\n\tWritten();\n\tRaise(\"nothing to start with\");\n}\n")
		wxT("Procedure OnFinish() {\n\tRaise(\"and the end stumbled\");\n}\n")
		wxT("Test(\"Never\", function () {\n\tExpectTrue(True);\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;

	ibString stopped;
	EXPECT_TRUE(Run(&stopped).empty());
	EXPECT_NE(stopped.Find(wxT("nothing to start with")), wxNOT_FOUND) << "what stopped it, not what its end met: " << stopped;
	EXPECT_EQ(Orders(), 0);
}

// ⭐ NOTHING STAYS WHATEVER THE CODE DOES: a commit of a transaction it never began is refused, one it began itself is a level of the
// sandbox, and one it left open goes with the rest.
TEST_F(ScenarioFix, TheCodesOwnCommitKeepsNothing)
{
	Open(kWords +
		wxT("Test(\"Stray\", function () {\n\tWritten();\n\tCommitTransaction();\n});\n")
		wxT("Test(\"Own\", function () {\n\tBeginTransaction();\n\tWritten();\n\tCommitTransaction();\n\tExpectEqual(Held(), 1);\n});\n")
		wxT("Test(\"LeftOpen\", function () {\n\tBeginTransaction();\n\tWritten();\n});\n")
		wxT("Test(\"Last\", function () {\n\tExpectEqual(Held(), 0);\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;

	const std::vector<ibTestOutcome> outcomes = Run();
	ASSERT_EQ(Told(outcomes), ibString(wxT("Stray=F Own=P LeftOpen=P Last=P")));
	EXPECT_EQ(Orders(), 0);
	EXPECT_EQ(Rows(wxT("sys_sequence")), 0);
}

TEST_F(ScenarioFix, WhatARollbackWouldNotTakeBackIsRefused)
{
	Open(
		wxT("Test(\"Program\", function () {\n\tExpectError(function () {\n\t\tRunApp(\"no-such-program\");\n\t}, \"RunApp\");\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	EXPECT_EQ(Told(Run()), ibString(wxT("Program=P")));
}

// …BUT FOR THE HOSTS THE SCENARIO NAMES: a request there goes out - and here finds nobody, which is the connection's own refusal.
TEST_F(ScenarioFix, ARequestGoesOutToAHostTheScenarioNamed)
{
	Open(
		wxT("Function Asked(host) {\n\tconnection = New HTTPConnection(host, 1, \"\", \"\", 2);\n\treturn connection.Get(New HTTPRequest(\"/goods\"));\n}\n")
		wxT("AllowRequests(\"127.0.0.1\");\n")
		wxT("Test(\"Named\", function () {\n\tExpectError(function () {\n\t\tAsked(\"127.0.0.1\");\n\t}, \"GET http://127.0.0.1:1/goods\");\n});\n")
		wxT("Test(\"Beside\", function () {\n\tExpectError(function () {\n\t\tAsked(\"127.0.0.2\");\n\t}, \"AllowRequests\");\n});\n")
		wxT("Test(\"NoHost\", function () {\n\tExpectError(function () {\n\t\tAllowRequests(\"https://api.example.com/v1\");\n\t}, \"the host is a name\");\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	const std::vector<ibTestOutcome> outcomes = Run();
	ibString said;
	for (const ibTestOutcome& outcome : outcomes)
		said << outcome.m_said << wxT("\n");
	EXPECT_EQ(Told(outcomes), ibString(wxT("Named=P Beside=P NoHost=P"))) << said;
}

// WHAT RUNS IN IT IS ASKED ABOUT BY ONE FUNCTION, everybody's: a mailing leaves itself out instead of being refused.
TEST_F(ScenarioFix, TheCodeUnderTestMayAskWhetherItIsOnlyTried)
{
	Open(wxT("Test(\"Tried\", function () {\n\tExpectTrue(TestingMode());\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	EXPECT_EQ(Told(Run()), ibString(wxT("Tried=P")));
	ibSessionScope bound(session.get());
	EXPECT_FALSE(ibValueSystemFunction::TestingMode()) << "the run is over";
}

// The words of a scenario are its root module's: the application's own modules have none of them.
TEST_F(ScenarioFix, ItsWordsAreItsOwn)
{
	Open(wxT("Test(\"Here\", function () {\n\tExpectError(function () {\n\t\tPress(5);\n\t}, \"control\");\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	const std::vector<ibTestOutcome> outcomes = Run();
	EXPECT_EQ(Told(outcomes), ibString(wxT("Here=P"))) << (outcomes.empty() ? ibString() : outcomes[0].m_said);

	ibSessionScope bound(session.get());
	const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
	ASSERT_TRUE(opened->LoadFromBuffer(scenario.m_data, wxT("Stock.osc")));
	EXPECT_NE(opened->GetManagerModule()->FindMethod(wxT("ExpectEqual")), wxNOT_FOUND);
	EXPECT_EQ(session->GetManagerModule()->FindMethod(wxT("ExpectEqual")), wxNOT_FOUND);
}

// WHAT ONE SCENARIO LEAVES THE NEXT FINDS, in the environment of their run - a copy, which the one who left it no longer reaches;
// what nobody left is waited for no longer than was said. A scenario run by itself has an environment of its own.
TEST_F(ScenarioFix, ScenariosOfOneRunShareTheirEnvironment)
{
	Open(wxT("Test(\"Leaves\", function () {\n\tkept = new Structure(\"Quantity\", 5);\n\tEnvironment.Insert(\"Sale\", kept);\n\tkept.Quantity = 7;\n")
		wxT("\tExpectEqual(Environment.Sale.Quantity, 5);\n\tEnvironment.Insert(\"Gone\", 1);\n\tEnvironment.Delete(\"Gone\");\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	const auto environment = std::make_shared<ibScenarioEnvironment>();
	std::vector<ibTestOutcome> outcomes = Run(nullptr, environment);
	EXPECT_EQ(Told(outcomes), ibString(wxT("Leaves=P"))) << (outcomes.empty() ? ibString() : outcomes[0].m_said);

	scenario = Scenario(wxT("Stock"),
		wxT("Test(\"Finds\", function () {\n\tExpectEqual(Environment.WaitFor(\"sale\").Quantity, 5);\n")
		wxT("\tfound = 0;\n\tExpectTrue(!Environment.Property(\"Gone\", found));\n")
		wxT("\tEnvironment.Sale = 6;\n\tExpectEqual(Environment.Sale, 6);\n")
		wxT("\tExpectError(function () {\n\t\tEnvironment.WaitFor(\"Nothing\", 0);\n\t}, \"Nothing\");\n});\n"));
	outcomes = Run(nullptr, environment);
	EXPECT_EQ(Told(outcomes), ibString(wxT("Finds=P"))) << (outcomes.empty() ? ibString() : outcomes[0].m_said);

	scenario = Scenario(wxT("Stock"), wxT("Test(\"Alone\", function () {\n\tfound = 0;\n\tExpectTrue(!Environment.Property(\"Sale\", found));\n});\n"));
	outcomes = Run();
	EXPECT_EQ(Told(outcomes), ibString(wxT("Alone=P"))) << (outcomes.empty() ? ibString() : outcomes[0].m_said);
}

// …and one that waits for it hears it as it comes, from a thread of another.
TEST_F(ScenarioFix, WhatIsWaitedForComesFromAnotherThread)
{
	Open(wxT("Test(\"Waits\", function () {\n\tExpectEqual(Environment.WaitFor(\"Sale\", 20), 5);\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	const auto environment = std::make_shared<ibScenarioEnvironment>();
	std::thread other([environment]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		environment->Insert(wxT("Sale"), ibValue(5));
	});
	const auto began = std::chrono::steady_clock::now();
	const std::vector<ibTestOutcome> outcomes = Run(nullptr, environment);
	other.join();
	EXPECT_EQ(Told(outcomes), ibString(wxT("Waits=P"))) << (outcomes.empty() ? ibString() : outcomes[0].m_said);
	EXPECT_LT(std::chrono::steady_clock::now() - began, std::chrono::seconds(10));
}

// ATTACHED TO THE BASE, as its users are: written under a guid, listed by name, one name - one scenario.
// Scenarios run beside each other come to one breakpoint at once, and the studio has one place to show a stop in: it kept the last, and the
// others stood for good, deaf to the stop of the run and to the end of their sessions (2027-01-01).
TEST_F(ScenarioFix, OfSeveralStoppedTheFirstIsShownAndOneToldToStepKeepsItsPlace)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	const auto first = std::make_shared<ibSession>(wxT("first"), ibSessionKind::Testing), second = std::make_shared<ibSession>(wxT("second"), ibSessionKind::Testing);
	const auto shown = [registry]() { return registry->GetActiveDebugTarget().Share(); };
	for (const auto& stopped : { first, second }) {
		ibSession::PUStateOf(stopped.get())->m_runState = ibRunState::Running;
		registry->EnterDebugLoop(stopped.get());
	}
	EXPECT_EQ(shown(), first);
	registry->EnterDebugLoop(first.get());
	EXPECT_EQ(shown(), first) << "told to step, it has stopped again: the next one is not shown between its steps";
	ibSession::PUStateOf(first.get())->m_runState = ibRunState::Idle;
	EXPECT_EQ(shown(), second) << "its run is over, and it will stop nowhere";
	registry->LeaveDebugLoop(first.get());
	registry->LeaveDebugLoop(second.get());
	EXPECT_EQ(shown(), nullptr);

	// A step ends where it was told to, and is that session's alone.
	first->Debug().m_stepContext = 2;
	EXPECT_FALSE(first->Debug().IsStepEnd(3));
	EXPECT_TRUE(first->Debug().IsStepEnd(2));
	EXPECT_FALSE(second->Debug().IsStepping());
	EXPECT_FALSE(second->Debug().IsStepEnd(1));
}

TEST_F(ScenarioFix, TheBaseKeepsTheList)
{
	Open(wxT("Test(\"Here\", function () {\n\tExpectTrue(True);\n});\n"));
	if (HasFatalFailure() || IsSkipped()) return;
	ibSessionScope bound(session.get());
	EXPECT_TRUE(ibScenarioInfo::ListAll().empty()) << "a base made before scenarios holds none";

	ibScenarioInfo::Save(scenario);
	ibScenarioInfo::Save(Scenario(wxT("Prices"), wxT("Test(\"Priced\", function () {});\n")));
	std::vector<ibScenarioInfo::Brief> list = ibScenarioInfo::ListAll();
	ASSERT_EQ(list.size(), 2u);
	EXPECT_EQ(list[0].m_strName, ibString(wxT("Prices")));
	EXPECT_EQ(list[1].m_strScenarioGuid, scenario.m_strScenarioGuid);

	const ibScenarioInfo read = ibScenarioInfo::Read(ibGuid(scenario.m_strScenarioGuid));
	ASSERT_TRUE(read.IsOk());
	EXPECT_EQ(read.m_strName, scenario.m_strName);
	EXPECT_EQ(read.m_data.GetDataLen(), scenario.m_data.GetDataLen());
	EXPECT_EQ(Told(Run()), ibString(wxT("Here=P")));

	// All together, as the base's archive carries them: read back in place of what stands.
	ibMemoryBuffer all;
	ibScenarioInfo::SaveToBuffer(all);
	ibScenarioInfo::Delete(ibGuid(scenario.m_strScenarioGuid));
	ibScenarioInfo::Save(Scenario(wxT("Later"), ibString()));
	ibScenarioInfo::LoadFromBuffer(all);
	list = ibScenarioInfo::ListAll();
	ASSERT_EQ(list.size(), 2u);
	EXPECT_EQ(list[0].m_strName, ibString(wxT("Prices")));
	EXPECT_EQ(ibScenarioInfo::Read(ibGuid(scenario.m_strScenarioGuid)).m_data.GetDataLen(), scenario.m_data.GetDataLen());

	// Another of the same name is refused, its own guid's is written over.
	EXPECT_THROW(ibScenarioInfo::Save(Scenario(wxT("stock"), ibString())), ibBackendException);
	EXPECT_THROW(ibScenarioInfo::Save(Scenario(wxT(" "), ibString())), ibBackendException);
	scenario.m_strName = wxT("Shelf");
	ibScenarioInfo::Save(scenario);
	EXPECT_EQ(ibScenarioInfo::ListAll().size(), 2u);
	ibScenarioInfo::Delete(ibGuid(scenario.m_strScenarioGuid));
	list = ibScenarioInfo::ListAll();
	ASSERT_EQ(list.size(), 1u);
	EXPECT_EQ(list[0].m_strName, ibString(wxT("Prices")));
}
