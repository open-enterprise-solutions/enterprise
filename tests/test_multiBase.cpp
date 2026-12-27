// =============================================================================
// Several bases in one process — ibApplicationHost (integration scope).
//
// One chain answers "which base does this thread work for" (ibApplicationInstance::
// Get, docs/private/multi-base-process.md § 3), and a process holding two bases
// is where it is tested:
//
//   1. a thread bound to a base gets THAT base — its pool, its data;
//   2. a thread with no session and no base is REFUSED — there is no global
//      current base, not even "the only one"; the hot path (ibSession::Current)
//      answers "no session" instead of throwing;
//   3. two threads, two bases, at once — neither sees the other's table;
//   4. the thread that OPENED a base works for it — every host of today opens its
//      base and goes on to log in from the same thread.
//
// Each base is opened the way coderunner opens one, plus its own in-memory SQLite
// pool, and the fixture SKIPS (not fails) if the headless environment cannot come
// up. Its own target, like oes_job_tenancy_test: an appData bring-up must not
// perturb the main suite.
// =============================================================================

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <sstream>                                      // an unload written nowhere
#include <thread>

#include <wx/filename.h>                                // a file the pool's clones all open
#include <wx/init.h>                                    // wxInitializer — wxBase before appData

#include "backend/appData.h"
#include "backend/appHost.h"
#include "backend/backend_exception.h"
#include "backend/compiler/value.h"                     // what a background body answers
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"        // the users' table, made by hand
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/job/jobManager.h"                     // a background run, bound to a session or named a user
#include "backend/metaCollection/metaObject.h"          // an object of the application being edited
#include "backend/metadataApplication.h"                // the application an unload carries
#include "backend/restructureInfo.h"                    // the gate a save asks, and what it leaves held (#404)
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"           // Start — a base put together by hand starts its registry
#include "backend/session/sessionException.h"          // single-user mode refused: OthersActive
#include "backend/session/sessionSnapshot.h"           // the rows the acquire read
#include "backend/userInfo.h"                          // the account a session is let in by
#include "core/zip/zip.h"                              // an unload read back

// A run that names its user — the engine's start, not offered to script (ibBackgroundRequest::m_runAsUser).
struct JobLaunchAccess {
	static std::shared_ptr<ibBackgroundRun> Launch(ibJobManager& manager, ibJobManager::ibBackgroundBody body,
		const ibBackgroundRequest& request) {
		return manager.Launch(std::move(body), request, request.m_description, ibJobTenancy::Standalone);
	}
};

namespace {

// A base with no database, then a database of its own — an in-memory SQLite in its own pool, set up while
// this thread works for it. Null when the environment cannot come up.
// poolSize 1 is the whole base: nothing else borrows a connection. A session
// registry keeps one, so a login beside it needs a wider pool, and every
// connection has to be the same database — a clone of :memory: is empty.
ibApplicationInstance* OpenBase(ibRunMode mode = ibRunMode::eFILE_MODE,
                                std::size_t poolSize = 1,
                                const ibString& database = wxT(":memory:"))
{
	if (!ibApplicationInstance::CreateAppDataEnv(mode))
		return nullptr;
	ibApplicationInstance* const applicationInstance = ibApplicationHost::GetInstances().back();

	ibApplicationInstanceScope working(applicationInstance);
	ibConnectionPool* const pool = ibApplicationInstance::GetConnectionPool();
	auto db = std::make_shared<ibDatabaseLayerSQLite>();
	if (pool == nullptr || !db->Open(database))
		return nullptr;
	pool->Init(db, poolSize, /*minIdle=*/0);
	return applicationInstance;
}

// Does the table exist in the base this thread works for?
bool HasTable(const ibString& table)
{
	return db_query != nullptr && db_query->TableExists(table);
}

struct MultiBaseFix : ::testing::Test {
	wxInitializer      m_wxInit;   // constructed before SetUp
	ibApplicationInstance* first  = nullptr;
	ibApplicationInstance* second = nullptr;
	bool               ready  = false;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		first  = OpenBase();
		second = OpenBase();
		if (first == nullptr || second == nullptr)
			GTEST_SKIP() << "appData env unavailable headless";
		ready = true;
	}

	void TearDown() override {
		ibApplicationInstance::DestroyAppDataEnv();
	}
};

struct OneBaseFix : ::testing::Test {
	wxInitializer      m_wxInit;
	ibApplicationInstance* only  = nullptr;
	bool               ready = false;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		only = OpenBase();
		if (only == nullptr)
			GTEST_SKIP() << "appData env unavailable headless";
		ready = true;
	}

	void TearDown() override {
		ibApplicationInstance::DestroyAppDataEnv();
	}
};

} // namespace

TEST_F(MultiBaseFix, OpeningAddsABaseAndDoesNotReplaceTheOneThereWas)
{
	if (!ready) GTEST_SKIP();

	ASSERT_EQ(ibApplicationHost::GetInstances().size(), 2u)
		<< "opening used to destroy the base there was; a process of several must keep both";
	EXPECT_NE(first, second);
}

TEST_F(MultiBaseFix, ABoundThreadGetsItsOwnBase)
{
	if (!ready) GTEST_SKIP();

	ibConnectionPool* poolOfFirst  = nullptr;
	ibConnectionPool* poolOfSecond = nullptr;
	{
		ibApplicationInstanceScope working(first);
		EXPECT_EQ(ibApplicationInstance::Get(), first);
		poolOfFirst = ibApplicationInstance::GetConnectionPool();
	}
	{
		ibApplicationInstanceScope working(second);
		EXPECT_EQ(ibApplicationInstance::Get(), second);
		poolOfSecond = ibApplicationInstance::GetConnectionPool();
	}
	ASSERT_NE(poolOfFirst, nullptr);
	EXPECT_NE(poolOfFirst, poolOfSecond) << "each base owns its pool — the accessor must answer the bound one";
}

TEST_F(MultiBaseFix, AThreadWithNoSessionAndNoBaseIsRefused)
{
	if (!ready) GTEST_SKIP();

	// A FRESH thread — this one opened the bases and is bound to the last of them.
	bool refused = false, refusedDoor = false, noSession = false;
	std::thread fresh([&] {
		try { (void)ibApplicationInstance::Get(); } catch (const ibBackendException&) { refused = true; }
		try { (void)db_query; } catch (const ibBackendException&) { refusedDoor = true; }
		// …while the hot path that runs from error handlers and teardown listeners answers without throwing.
		try { noSession = ibSession::Current() == nullptr; } catch (...) {}
	});
	fresh.join();

	EXPECT_TRUE(refused) << "with nothing bound there is no right answer — it must be said, not guessed";
	EXPECT_TRUE(refusedDoor);
	EXPECT_TRUE(noSession) << "ibSession::Current answers \"no session\" and does not throw";
}

TEST_F(MultiBaseFix, EachBaseKeepsItsOwnData)
{
	if (!ready) GTEST_SKIP();

	{
		ibApplicationInstanceScope working(first);
		ASSERT_NE(db_query, nullptr);
		db_query->RunStatement(wxT("CREATE TABLE only_in_first (x INTEGER)"));
		EXPECT_TRUE(HasTable(wxT("only_in_first")));
	}
	{
		ibApplicationInstanceScope working(second);
		EXPECT_FALSE(HasTable(wxT("only_in_first"))) << "the second base must not see the first one's table";
	}
}

TEST_F(MultiBaseFix, TwoThreadsTwoBasesAtOnce)
{
	if (!ready) GTEST_SKIP();

	ibApplicationInstance* seenByA = nullptr;
	ibApplicationInstance* seenByB = nullptr;
	bool aSeesB = true, bSeesA = true;

	std::thread a([&] {
		ibApplicationInstanceScope working(first);
		db_query->RunStatement(wxT("CREATE TABLE made_by_a (x INTEGER)"));
		seenByA = ibApplicationInstance::Get();
		aSeesB  = HasTable(wxT("made_by_b"));
	});
	std::thread b([&] {
		ibApplicationInstanceScope working(second);
		db_query->RunStatement(wxT("CREATE TABLE made_by_b (x INTEGER)"));
		seenByB = ibApplicationInstance::Get();
		bSeesA  = HasTable(wxT("made_by_a"));
	});
	a.join();
	b.join();

	EXPECT_EQ(seenByA, first);
	EXPECT_EQ(seenByB, second);
	EXPECT_FALSE(aSeesB);
	EXPECT_FALSE(bSeesA);
}

TEST_F(OneBaseFix, TheThreadThatOpenedTheBaseWorksForIt)
{
	if (!ready) GTEST_SKIP();

	EXPECT_EQ(ibApplicationInstance::Get(), only) << "every host of today opens its base and logs in from that thread";
	EXPECT_NE(db_query, nullptr);
}

TEST_F(OneBaseFix, AFreshThreadIsRefusedEvenWithOneBase)
{
	if (!ready) GTEST_SKIP();

	bool refused = false;
	std::thread fresh([&] {
		try { (void)ibApplicationInstance::Get(); } catch (const ibBackendException&) { refused = true; }
	});
	fresh.join();
	EXPECT_TRUE(refused) << "there is no global current base — not even \"the only one\"";
}

// An empty sys_user that was actually read is open access, including the
// application server's own login and a workspace's session in a file base. A table
// that cannot be read is not empty, and the login is refused - raised with its reason,
// not answered as a wrong password (2026-12-14).
TEST_F(OneBaseFix, AnEmptyUserListOpensAndAnUnreadableOneRefuses)
{
	if (!ready) GTEST_SKIP();

	// ListAll reads guid, name and fullName. A table of only name is not an
	// empty list: that read fails, and a failed read is the refusal below.
	const ibString emptyUserList = wxT(
		"CREATE TABLE sys_user (guid TEXT, name TEXT, fullName TEXT)");

	{
		ibApplicationInstanceScope working(only);
		ASSERT_NE(db_query, nullptr);
		ASSERT_NE(db_query->RunQuery(emptyUserList), -1);
		ibUserInfo info;
		EXPECT_TRUE(only->AuthenticateUser(wxEmptyString, wxEmptyString, info));
		EXPECT_TRUE(ibUserInfo::ListAll().empty());

		ASSERT_NE(db_query->RunQuery(wxT("DROP TABLE sys_user")), -1);
		EXPECT_THROW((void)only->AuthenticateUser(wxEmptyString, wxEmptyString, info), ibCoreException);
		EXPECT_THROW(ibUserInfo::ListAll(), ibCoreException);
	}

	ibApplicationInstance* const server = OpenBase(ibRunMode::eSERVER_MODE);
	if (server == nullptr)
		GTEST_SKIP() << "server env unavailable headless";
	{
		ibApplicationInstanceScope working(server);
		ASSERT_TRUE(server->ServiceMode());
		ASSERT_NE(db_query->RunQuery(emptyUserList), -1);
		ibUserInfo info;
		EXPECT_TRUE(server->AuthenticateUser(wxEmptyString, wxEmptyString, info));
	}

	// The registry, started below as Open starts it, holds a connection
	// for sys_session. On the one-connection :memory: base above, the login's
	// read then waits until the pool says it is exhausted and the door
	// refuses. A file and a wider pool let that read see the empty list.
	const ibString path = wxFileName::CreateTempFileName(wxT("oes-users"));
	ASSERT_FALSE(path.IsEmpty());
	ibApplicationInstance* const fileBase = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	ASSERT_NE(fileBase, nullptr);
	{
		ibApplicationInstanceScope working(fileBase);
		ASSERT_NE(db_query->RunQuery(emptyUserList), -1);
		// The registry writes and re-reads this row on its own connection.
		ASSERT_NE(db_query->RunQuery(wxT(
			"CREATE TABLE sys_session ("
			"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, "
			"started TEXT, lastActive TEXT, computer TEXT)")), -1);
		// …the base being put together by hand, its registry is started the way Open starts it.
		ibApplicationInstance::GetSessionRegistry()->Start();
		ibSessionHolder workspace = fileBase->CreateSession(ibSessionKind::Workspace);
		ASSERT_NE(workspace.Get(), nullptr);
		ibSessionScope scope(workspace.Get());
		ibUserInfo info;
		EXPECT_TRUE(fileBase->AuthenticateUser(wxEmptyString, wxEmptyString, info));
		EXPECT_TRUE(ibUserInfo::ListAll().empty());
	}
	wxRemoveFile(path);
}

// #649 — a studio in an application server asks for single-user mode beside the server's own login
// (ibSessionKind::Service, appServer.cpp). The login is the HOST'S: it passes both of the acquire's checks — this
// process's sessions, and the snapshot's rows, where the registry wrote its row. A job running at that moment refuses
// as one to wait for (JobRunning: it ends by itself), a second client refuses outright (NotSole) and outweighs a job.
TEST(SingleUserBesideTheHost, TheHostsOwnLoginPassesAJobAndASecondClientDoNot)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-single-user"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	// A file and a wider pool: the registry keeps a connection of its own for sys_session.
	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	registry->Start();

	ibSessionHolder host = base->CreateSession(ibSessionKind::Service);
	ibSessionHolder studio = base->CreateSession(ibSessionKind::Studio);
	ASSERT_NE(host.Get(), nullptr);
	ASSERT_NE(studio.Get(), nullptr);

	// The registry's verdict, asked as an apply asks it (ibRestructureInfo::RequireSingleUserForDDL); a grant is let go.
	using R = ibSession::ibSingleUserResult;
	const auto acquire = [&]() {
		const R verdict = registry->SetSingleUser(studio.Get(), true);
		if (verdict == R::Granted)
			registry->SetSingleUser(studio.Get(), false);
		return verdict;
	};

	EXPECT_EQ(acquire(), R::Granted) << "the host's own login is not another session";
	EXPECT_TRUE(host->GetUserInfo().m_strUserName.IsEmpty()) << "nobody is let into the host's session";
	EXPECT_EQ(registry->GetClusterSnapshot().CountByKind(ibSessionKind::Service), 1u)
		<< "the snapshot the acquire read held the host's row — the second check knew it as this registry's";

	{
		ibSessionHolder job = base->CreateSession(ibSessionKind::SystemJob);
		ASSERT_NE(job.Get(), nullptr);
		EXPECT_EQ(acquire(), R::JobRunning) << "a running job refuses, as one to wait for";
		EXPECT_THROW(studio.Get()->SetSingleUser(true), ibBackendSessionException)
			<< "and the session's door refuses with it";

		ibSessionHolder client = base->CreateSession(ibSessionKind::Workspace);
		ASSERT_NE(client.Get(), nullptr);
		EXPECT_EQ(acquire(), R::NotSole) << "a client beside the job outweighs it";
	}

	EXPECT_EQ(acquire(), R::Granted) << "the job and the client gone, the request made again is granted";
}

// …and ANOTHER server's login passes with it: a base served by two processes (server.conf's Processes) had a Service
// row of the other one, alive, and its structure was never changed from the studio (2026-12-27). Whoever WORKS in the
// other server stands in the way as anybody does. The base opened twice is the two processes: each has a registry of
// its own, and knows the other's sessions by their rows alone.
TEST(SingleUserBesideTheHost, AnotherServersLoginPassesAndItsClientDoesNot)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-two-servers"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const first = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (first == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	{
		ibApplicationInstanceScope working(first);
		ASSERT_NE(db_query->RunQuery(wxT(
			"CREATE TABLE sys_session ("
			"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
			"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
			"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	}
	ibApplicationInstance* const second = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	ASSERT_NE(second, nullptr);
	ASSERT_NE(first, second);
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(first);
	registry->Start();
	ibApplicationInstance::GetSessionRegistry(second)->Start();

	ibApplicationInstanceScope working(first);
	ibSessionHolder host = first->CreateSession(ibSessionKind::Service);
	ibSessionHolder studio = first->CreateSession(ibSessionKind::Studio);
	ibSessionHolder peer = second->CreateSession(ibSessionKind::Service);
	ASSERT_NE(host.Get(), nullptr);
	ASSERT_NE(studio.Get(), nullptr);
	ASSERT_NE(peer.Get(), nullptr);

	using R = ibSession::ibSingleUserResult;
	const auto acquire = [&]() {
		const R verdict = registry->SetSingleUser(studio.Get(), true);
		if (verdict == R::Granted)
			registry->SetSingleUser(studio.Get(), false);
		return verdict;
	};

	EXPECT_EQ(acquire(), R::Granted) << "the other server's own login is nobody at work";
	EXPECT_EQ(registry->GetClusterSnapshot().CountByKind(ibSessionKind::Service), 2u)
		<< "the other server's row stood there, alive, as the mode was taken";

	ibSessionHolder client = second->CreateSession(ibSessionKind::Workspace);
	ASSERT_NE(client.Get(), nullptr);
	EXPECT_EQ(acquire(), R::NotSole) << "a client of the other server is somebody at work";
}

// #404 — an apply that will run DDL takes the session's OWN single-user mode before its first step (ApplyApplication),
// not the gate's at its first DDL tens of seconds in. What that rests on: every save lets the gate's go
// (ibStructureBuilder::OnAfterSave), and the apply's first step is a save of its own — the session's survives them.
// Refused beside another client: TheHostsOwnLoginPassesAJobAndASecondClientDoNot, above.
TEST(SingleUserBesideTheHost, TheSessionsSingleUserOutlivesASavesGate)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-apply-single-user"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibApplicationInstance::GetSessionRegistry()->Start();

	ibSessionHolder studio = base->CreateSession(ibSessionKind::Studio);
	ASSERT_NE(studio.Get(), nullptr);
	ibSessionScope bound(studio.Get());

	studio.Get()->SetSingleUser(true);
	EXPECT_TRUE(appData->SingleUserMode()) << "the studio alone: held from the start";

	// A save inside the apply: its first DDL asks the gate, its OnAfterSave lets the gate's own go.
	ibRestructureInfo::RequireSingleUserForDDL();
	ibRestructureInfo::ReleaseAutoSingleUser();
	EXPECT_TRUE(appData->SingleUserMode()) << "the save found it held and left it — the apply still holds it";

	studio.Get()->SetSingleUser(false);
	EXPECT_FALSE(appData->SingleUserMode()) << "the apply over, it is let go";
}

// The base's whole-base operations take it ALONE (ibSingleUserScope — Max, 2026-12-17: "all these unloads and loads are
// monopoly operations"): beside a client the unload is refused before a byte is written; the studio alone, the scope
// takes the mode, a scope inside it leaves it held, and the outer one lets it go.
TEST(SingleUserBesideTheHost, TheUnloadTakesTheBaseAlone)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-unload-single-user"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibApplicationInstance::GetSessionRegistry()->Start();

	ibSessionHolder studio = base->CreateSession(ibSessionKind::Studio);
	ASSERT_NE(studio.Get(), nullptr);
	ibSessionScope bound(studio.Get());

	{
		ibSessionHolder client = base->CreateSession(ibSessionKind::Workspace);
		ASSERT_NE(client.Get(), nullptr);
		std::ostringstream out;
		EXPECT_THROW(appData->SaveDatabase(out), ibBackendSessionException) << "a client in the base: the unload is refused";
		EXPECT_TRUE(out.str().empty()) << "…before a byte is written";
		EXPECT_FALSE(appData->SingleUserMode()) << "and nothing is left held";

		// …and to a file: refused before the file is made, so nothing stands where the unload was to go (an empty
		// file was left there, found live 2026-12-17).
		const ibString unload = path + ibT(".osv");
		EXPECT_THROW(appData->SaveDatabase(unload), ibBackendSessionException);
		EXPECT_FALSE(wxFileExists(unload)) << "no file where a refused unload was to go";
	}

	{
		const ibSingleUserScope alone(studio.Get());
		EXPECT_TRUE(appData->SingleUserMode()) << "the studio alone: the scope takes the mode";
		{
			const ibSingleUserScope inner(studio.Get());
		}
		EXPECT_TRUE(appData->SingleUserMode()) << "a scope inside one already held leaves it as it is";
	}
	EXPECT_FALSE(appData->SingleUserMode()) << "the outer scope over, the mode is let go";
}

// The application of an unload is the one the BASE RUNS: its rows are laid out by it, and a load applies what it finds.
// The studio's edited one went into the file, so an edit saved and not applied yet came up applied in the base made
// from it (a demo base, 2026-12-26).
TEST(SingleUserBesideTheHost, TheUnloadCarriesTheApplicationTheBaseRuns)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-unload-application"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ibMetaDataApplicationStorage::CreateApplicationTable();
	ibMetaDataApplicationStorage::CreateApplicationSaveTable();
	ibMetaDataApplicationStorage::CreateApplicationSequence();
	ASSERT_NE(db_query->RunQuery(wxT("CREATE TABLE sys_user (guid TEXT, name TEXT, fullName TEXT)")), -1);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibApplicationInstance::GetSessionRegistry()->Start();

	ibSessionHolder studio = base->CreateSession(ibSessionKind::Studio);
	ASSERT_NE(studio.Get(), nullptr);
	ibSessionScope bound(studio.Get());
	ibApplicationInstance::GetSessionRegistry()->NotifyAuthenticated(studio.Get());   // let in: the application it edits is made

	ibMetaDataApplicationBase* const edited = studio.Get()->GetMetaData();
	ASSERT_NE(edited, nullptr);
	ASSERT_TRUE(edited->IsOpen());
	ASSERT_NE(edited->GetApplication(), nullptr) << "the studio's application has the base's copy beside it";

	ibValueMetaObject* const draft = edited->CreateMetaObject(g_metaDataToolCLSID, edited->GetRootMetaObject(), false);
	ASSERT_NE(draft, nullptr);
	const ibGuid added = draft->GetGuid().GetGuid();

	std::stringstream unload;
	ASSERT_TRUE(appData->SaveDatabase(unload));

	ibMemoryBuffer application;
	ibZipReader zip(unload);
	for (ibString name; zip.GetNextEntry(name); ) {
		ibMemoryBuffer entry;
		ASSERT_TRUE(zip.ReadEntry(entry)) << name.ToStdString();
		if (name == ibT("application"))
			application = entry;
	}
	ASSERT_GT(application.GetDataLen(), 0u);

	const std::shared_ptr<ibMetaDataApplicationFile> carried = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
	ASSERT_TRUE(carried->LoadApplicationFromBuffer(application));
	EXPECT_EQ(carried->FindAnyObjectByFilter<ibValueMetaObject>(added), nullptr) << "an edit the base has not taken stays out";
	EXPECT_NE(edited->FindAnyObjectByFilter<ibValueMetaObject>(added), nullptr) << "…and stays in the studio";
}

// The base's one user, Claude — in the table a base keeps them in, made by hand as the base was.
static ibGuid MakeClaude()
{
	ibDatabaseQueryBuilder q;
	q.Execute(ibCreateTable(user_table, {
		{ wxT("guid"),       ibTypeString(36),  /*notNull*/false, /*pk*/true },
		{ wxT("name"),       ibTypeString(64),  /*notNull*/true,  /*pk*/false },
		{ wxT("fullName"),   ibTypeString(128), /*notNull*/true,  /*pk*/false },
		{ wxT("changed"),    ibTypeDate(),      /*notNull*/true,  /*pk*/false },
		{ wxT("dataSize"),   ibTypeInteger(),   /*notNull*/true,  /*pk*/false },
		{ wxT("binaryData"), ibTypeBlob(),      /*notNull*/true,  /*pk*/false },
	}));
	ibUserInfo claude;
	claude.m_strUserGuid = ibNewUniqueGuid;
	claude.m_strUserName = wxT("Claude");
	claude.m_strUserFullName = wxT("Claude");
	EXPECT_TRUE(ibUserInfo::Save(claude));
	return ibGuid(claude.m_strUserGuid);
}

// A user let in by the account — an assistant's grant, a job's run-as user — is written as
// a login is: into the session's identity and into its row, made nameless as the session was. Only installed on the
// session, the row stayed '' — Active Users did not say whose it was, and an account's removal (EndSessionsOf, by the
// row's name) left an assistant's session working.
TEST(SessionRegistryAttach, AUserLetInByTheAccountIsWrittenIntoTheSessionsRow)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-run-as"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	registry->Start();

	const ibGuid claude = MakeClaude();

	ibSessionHolder stranger = base->CreateSession(ibSessionKind::Assistant);
	ASSERT_NE(stranger.Get(), nullptr);
	EXPECT_FALSE(registry->Attach(stranger.Get(), ibGuid(ibGuid::newGuid()))) << "an account the base has not lets nobody in";
	EXPECT_THROW(registry->Attach(stranger.Get(), claude), ibBackendSessionException)
		<< "the ticket is burnt: a session refused once is never let in";

	ibSessionHolder call = base->CreateSession(ibSessionKind::Assistant);
	ASSERT_NE(call.Get(), nullptr);
	ASSERT_TRUE(registry->Attach(call.Get(), claude));

	EXPECT_EQ(call.Get()->Identity().m_userName, wxT("Claude")) << "the identity names the user";
	EXPECT_EQ(call.Get()->GetUserInfo().m_strUserName, wxT("Claude")) << "and the session works as them";

	ibString written;
	ibDatabaseResultSet* rs = db_query->RunQueryWithResults(   // not const: CloseResultSet takes it by reference
		wxT("SELECT userName FROM sys_session WHERE session = '%s'"), call.Get()->GetId());
	ASSERT_NE(rs, nullptr);
	if (rs->Next())
		written = rs->GetResultString(1);
	db_query->CloseResultSet(rs);
	EXPECT_EQ(written, wxT("Claude")) << "the row names the user, as a login's does";
}

// THE LAST ONE OUT CLOSES NOTHING — the base is up while it is open, on a server and in a file base alike. A server's
// own login (Service) never left, so there it never happened; a file base under a web server has none, and the last
// session out — a request, an assistant, a session made only to ask a right — force-closed the rest: a job at work, a
// request on its way in.
TEST(SessionRegistryAttach, TheLastOneOutClosesNothing)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-last-out"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	registry->Start();

	const ibGuid claude = MakeClaude();

	ibSessionHolder job = base->CreateSession(ibSessionKind::SystemJob);   // at work and never let in, as a platform job
	ibSessionHolder call = base->CreateSession(ibSessionKind::HttpService);
	ASSERT_NE(job.Get(), nullptr);
	ASSERT_NE(call.Get(), nullptr);
	ASSERT_TRUE(registry->Attach(call.Get(), claude));
	{
		ibSessionHolder asking = base->CreateSession(ibSessionKind::Assistant);
		ASSERT_NE(asking.Get(), nullptr);
		ASSERT_TRUE(registry->Attach(asking.Get(), claude));
	}
	EXPECT_FALSE(job.Get()->IsForceExit()) << "a session made to ask a right went: the job goes on";

	call.Reset();
	EXPECT_FALSE(job.Get()->IsForceExit()) << "the last session let in went: the job goes on";
}

// A CONNECTION IS ANSWERED AFTER ITS LISTENERS — the base hears a publication another process made there (appData.cpp),
// and a connection told "added" before them took the application the base was about to put in place: a login waited,
// a job with no user to let in went on in the one before.
TEST(SessionRegistryConnect, AConnectionIsAnsweredAfterItsListeners)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	std::atomic<bool> heard{ false };
	std::atomic<bool> addedBefore{ false };

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-connect"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	registry->OnConnectCreate([&heard, &addedBefore](ibSession* s) {
		addedBefore.store(s->State() == ibSessionState::Added);
		std::this_thread::sleep_for(std::chrono::milliseconds(200));   // what reading an application takes
		heard.store(true);
	});
	registry->Start();

	ibSessionHolder job = base->CreateSession(ibSessionKind::SystemJob);
	ASSERT_NE(job.Get(), nullptr);
	EXPECT_TRUE(heard.load()) << "the connection was answered before its listeners were done";
	EXPECT_FALSE(addedBefore.load()) << "the listeners ran on a session already told it was added";
}

// A BACKGROUND RUN IS BOUND TO THE SESSION THAT STARTS IT — let in as that session works, by no account of its own:
// the user's struct is not handed on and no guid is read again. And a run nobody starts, that names nobody, is refused
// rather than run as nobody.
TEST(BackgroundRun, ARunIsLetInAsTheSessionThatStartsItWorks)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-bound-run"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	registry->Start();

	const ibGuid claude = MakeClaude();
	ibJobManager manager(ib::AppDataCtorToken{ base });

	ASSERT_EQ(ibSession::Current(), nullptr);
	EXPECT_THROW(manager.StartBackground([](ibSession*) { return ibValue(); }, wxT("nobody's run")), ibBackendException)
		<< "a run that names nobody and that nobody starts ran as nobody";

	ibSessionHolder starter = base->CreateSession(ibSessionKind::Workspace);
	ASSERT_NE(starter.Get(), nullptr);
	ASSERT_TRUE(registry->Attach(starter.Get(), claude));

	ibString seen;
	std::shared_ptr<ibBackgroundRun> run;
	{
		const ibSessionScope bound(starter.Get());
		run = manager.StartBackground([&seen](ibSession* session) {
			seen = session->GetUserInfo().m_strUserName;
			return ibValue();
		}, wxT("the starter's run"));
	}
	ASSERT_NE(run, nullptr);
	ASSERT_TRUE(run->Wait(10000)) << "the run never completed";
	EXPECT_TRUE(run->Error().IsEmpty()) << run->Error();
	EXPECT_EQ(seen, wxT("Claude")) << "the run works as the session that started it";

	manager.Stop();
}

// …OR NAMES ITS USER, AND IS BOUND TO NO SESSION — the engine's start: let in by the account, read again as the run
// starts, with nobody starting it.
TEST(BackgroundRun, ARunThatNamesItsUserIsLetInByTheAccount)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibString path = wxFileName::CreateTempFileName(wxT("oes-named-run"));
	ASSERT_FALSE(path.IsEmpty());
	struct Gone {
		ibString path;
		~Gone() {
			ibApplicationInstance::DestroyAppDataEnv();
			wxRemoveFile(path);
		}
	} gone{ path };

	ibApplicationInstance* const base = OpenBase(ibRunMode::eFILE_MODE, /*poolSize=*/4, path);
	if (base == nullptr)
		GTEST_SKIP() << "appData env unavailable headless";
	ibApplicationInstanceScope working(base);
	ASSERT_NE(db_query->RunQuery(wxT(
		"CREATE TABLE sys_session ("
		"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, started TEXT, lastActive TEXT, "
		"computer TEXT, pid INTEGER, address TEXT, currentActivity TEXT, kind INTEGER, signal TEXT, "
		"singleUser INTEGER NOT NULL DEFAULT 0, tokenHash TEXT)")), -1);
	ibApplicationInstance::GetSessionRegistry()->Start();

	const ibGuid claude = MakeClaude();
	ibJobManager manager(ib::AppDataCtorToken{ base });

	ASSERT_EQ(ibSession::Current(), nullptr);
	ibBackgroundRequest request;
	request.m_description = wxT("Claude's run");
	request.m_runAsUser = claude;

	ibString seen;
	const std::shared_ptr<ibBackgroundRun> run = JobLaunchAccess::Launch(manager, [&seen](ibSession* session) {
		seen = session->GetUserInfo().m_strUserName;
		return ibValue();
	}, request);
	ASSERT_NE(run, nullptr);
	ASSERT_TRUE(run->Wait(10000)) << "the run never completed";
	EXPECT_TRUE(run->Error().IsEmpty()) << run->Error();
	EXPECT_EQ(seen, wxT("Claude")) << "the run works as the user it names";

	request.m_runAsUser = ibGuid(ibGuid::newGuid());
	const std::shared_ptr<ibBackgroundRun> stranger = JobLaunchAccess::Launch(manager, [](ibSession*) {
		return ibValue();
	}, request);
	ASSERT_NE(stranger, nullptr);
	ASSERT_TRUE(stranger->Wait(10000)) << "the run never completed";
	EXPECT_FALSE(stranger->Error().IsEmpty()) << "a run named an account the base has not ran as nobody";

	manager.Stop();
}
