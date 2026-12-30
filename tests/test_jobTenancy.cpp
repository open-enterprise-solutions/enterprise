// =============================================================================
// Rented background runs — ibJobTenancy::Tenant (integration scope).
//
// One background-job concept on the outside, two behaviours inside. A STANDALONE
// run is somebody's own work: its own identity, its own runtime, a row in Active
// Users, and it outlives whoever started it. A TENANT is not: no parent means no
// existence. It is a read performed on the parent's behalf — no identity, no
// runtime, no row — and it creates a session for exactly one reason: a session
// owns a connection, the parent's is busy, and a connection is the one thing
// that cannot be borrowed.
//
// Three things about it are load-bearing for every list in the product, and all
// three are asserted here:
//
//   1. it BORROWS — the parent is reachable from the run, which is what lets
//      ibSession::GetAccessPolicy find the policy nobody threaded through, and
//      ibSession::GetUserInfo the user its rights are asked of;
//   2. it LEAVES NOTHING — no row in the registry, so scrolling a list does not
//      fill Active Users with a line per portion;
//   3. it GIVES THE CONNECTION BACK — the one that mattered in practice. A
//      tenant that leaks its pooled connection exhausts the pool after N
//      scrolls, and the window stops answering with no error anywhere.
//
// Brings up the appData env the way coderunner does, plus a SQLite pool, and
// SKIPS (not fails) if the headless environment cannot come up. Its own target,
// so that bring-up cannot perturb the main suite.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#include <wx/init.h>                                    // wxInitializer — wxBase before appData

#include "backend/appData.h"
#include "backend/appDataCtorToken.h"                   // ib::AppDataCtorToken — OES_TESTING opens it
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/job/jobManager.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/system/systemManager.h"                // ibValueSystemFunction::SetStatus

namespace {

// ONE connection in the pool, deliberately. A tenant takes its connection on the
// calling thread and gives it back when its session dies, so with a pool of one
// the very second run proves the first gave it back — and the leak that used to
// hide behind a 32-slot pool becomes a first-iteration failure instead of a
// thirty-scroll mystery.
constexpr std::size_t kPoolMax = 1;

struct JobTenancyFix : ::testing::Test {
	wxInitializer                          m_wxInit;   // constructed before SetUp
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	std::shared_ptr<ibSession>             parent;
	std::unique_ptr<ibSessionScope>        bound;      // makes `parent` the Current()
	bool ready = false;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		if (ibApplicationInstance::GetSessionRegistry() == nullptr)
			GTEST_SKIP() << "no session registry after CreateAppDataEnv";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, kPoolMax, /*minIdle=*/0);

		// The landlord. Held by shared_ptr because the tenant path takes a
		// shared_from_this on whatever is Current(), and bound for the same reason
		// a form's session is bound when it asks for a portion.
		parent = std::make_shared<ibSession>(ibString(wxT("tenancy-parent")),
		                                     ibSessionKind::Workspace);
		bound  = std::make_unique<ibSessionScope>(parent.get());
		ready  = true;
	}

	void TearDown() override {
		bound.reset();
		parent.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

} // namespace

// ---------------------------------------------------------------------------
// No parent, no tenant
// ---------------------------------------------------------------------------

TEST_F(JobTenancyFix, RentedRunRefusesWithoutTheSessionThatStartsIt)
{
	if (!ready) GTEST_SKIP();

	bound.reset();   // nothing is Current() any more
	ASSERT_EQ(ibSession::Current(), nullptr);

	ibJobManager manager(ib::AppDataCtorToken{});
	std::atomic<bool> ran { false };

	EXPECT_THROW(manager.StartBackground(
		[&ran](ibSession*) { ran.store(true); return ibValue(); },
		wxT("orphan read"), ibJobTenancy::Tenant), ibBackendException)
		<< "a run with nothing to rent from is not a tenant — it must refuse "
		   "rather than quietly run unrented, with no policy and nobody's rights";
	EXPECT_FALSE(ran.load());

	manager.Stop();
}

// ---------------------------------------------------------------------------
// What a tenant IS: the parent's session, one step away
// ---------------------------------------------------------------------------

TEST_F(JobTenancyFix, RentedRunActsForTheParentOnASessionOfItsOwn)
{
	if (!ready) GTEST_SKIP();

	ibJobManager manager(ib::AppDataCtorToken{});

	ibSession* seen        = nullptr;
	ibSession* seenCurrent = nullptr;
	ibSession* seenServer  = nullptr;

	auto run = manager.StartBackground(
		[&](ibSession* session) {
			seen        = session;
			seenCurrent = ibSession::Current();
			// The landlord, reached the way GetAccessPolicy reaches it.
			const std::shared_ptr<ibSession> server = session->Server();
			seenServer  = server.get();
			return ibValue();
		},
		wxT("rented read"), ibJobTenancy::Tenant);

	ASSERT_TRUE(run != nullptr);
	ASSERT_TRUE(run->Wait(10000)) << "the rented run never completed";
	EXPECT_TRUE(run->Error().IsEmpty()) << run->Error();

	ASSERT_NE(seen, nullptr);
	EXPECT_NE(seen, parent.get())
		<< "a tenant needs a session of its own — that is the one thing it cannot "
		   "borrow, because a session owns exactly one connection";
	EXPECT_EQ(seenCurrent, seen)
		<< "the work must run bound to the run's own session: the query layer reads "
		   "the connection and the access policy off Current()";
	EXPECT_EQ(seenServer, parent.get())
		<< "the parent must be reachable from the tenant — that link IS the "
		   "borrowed access policy";

	manager.Stop();
}

// ⭐ A TENANT READS UNDER ITS PARENT'S RIGHTS. The rights are asked of the user, and a tenant has none of its own:
// its empty record answered "nobody", and nobody under no role is open access — every right granted, the role's
// restriction skipped as full access. An assistant's data read through compose_run saw every row that way.
TEST_F(JobTenancyFix, RentedRunAnswersItsParentsUser)
{
	if (!ready) GTEST_SKIP();

	ibUserInfo user;
	user.m_strUserGuid = wxT("22222222-2222-2222-2222-222222222222");
	user.m_strUserName = wxT("clerk");
	ibApplicationInstance::GetSessionRegistry()->InstallUser(parent.get(), user);

	ibJobManager manager(ib::AppDataCtorToken{});

	ibString seenGuid;
	ibString seenOwnGuid;
	auto run = manager.StartBackground(
		[&](ibSession* session) {
			seenGuid    = session->GetUserInfo().m_strUserGuid;
			seenOwnGuid = session->Identity().m_userGuid;
			return ibValue();
		},
		wxT("rented read"), ibJobTenancy::Tenant);

	ASSERT_TRUE(run != nullptr);
	ASSERT_TRUE(run->Wait(10000)) << "the rented run never completed";
	EXPECT_TRUE(run->Error().IsEmpty()) << run->Error();
	EXPECT_EQ(seenGuid, user.m_strUserGuid)
		<< "a rented read acts for its parent, so the rights it is read under are the parent's user's";
	EXPECT_TRUE(seenOwnGuid.IsEmpty())
		<< "it borrows the user, it does not become one: no identity of its own";

	manager.Stop();
}

// …AND ONLY A TENANT. A session a server hosts is somebody else: a client with a user of its own, or with none, and
// none must stay none — borrowing the server's user there would let anyone in as it.
TEST_F(JobTenancyFix, AHostedSessionDoesNotAnswerItsServersUser)
{
	if (!ready) GTEST_SKIP();

	ibUserInfo user;
	user.m_strUserGuid = wxT("33333333-3333-3333-3333-333333333333");
	user.m_strUserName = wxT("server");
	ibApplicationInstance::GetSessionRegistry()->InstallUser(parent.get(), user);

	const auto client = std::make_shared<ibSession>(ibString(wxT("hosted-client")), ibSessionKind::Workspace);
	client->SetServer(parent.get());

	EXPECT_FALSE(client->GetUserInfo().IsOk())
		<< "a hosted client with no user answered its server's";
}

TEST_F(JobTenancyFix, RentedRunLeavesNoRowInTheRegistry)
{
	if (!ready) GTEST_SKIP();

	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);

	ibJobManager manager(ib::AppDataCtorToken{});

	ibString tenantId;
	auto run = manager.StartBackground(
		[&tenantId](ibSession* session) { tenantId = session->GetId(); return ibValue(); },
		wxT("unlisted read"), ibJobTenancy::Tenant);

	ASSERT_TRUE(run->Wait(10000));
	ASSERT_FALSE(tenantId.IsEmpty());

	EXPECT_FALSE(static_cast<bool>(registry->Find(tenantId)))
		<< "a rented run is UNLISTED on purpose: a row per scrolled portion is a "
		   "line an administrator cannot account for, and Add is not free either";

	manager.Stop();
}

// A RUN THAT ANSWERED IS STILL ON ITS WORKER FOR A MOMENT, its task holding the run and the run its session. Stop lets no
// session outlive it: the base goes next, and a session torn down after it asked a freed one (2026-12-30). The moment is
// made long here by what the task has captured, which goes as the task does.
TEST_F(JobTenancyFix, StopTakesDownTheSessionOfARunItsWorkerStillHolds)
{
	if (!ready) GTEST_SKIP();
	ibJobManager manager(ib::AppDataCtorToken{});

	struct Lingers {
		~Lingers() { std::this_thread::sleep_for(std::chrono::milliseconds(150)); }
	};
	std::weak_ptr<ibSession> seen;
	{
		auto run = manager.StartBackground(
			[&seen, lingers = std::make_shared<Lingers>()](ibSession* session) { seen = session->weak_from_this(); return ibValue(); },
			wxT("unlisted read"), ibJobTenancy::Tenant);
		ASSERT_TRUE(run->Wait(10000));
	}
	manager.Stop();
	EXPECT_TRUE(seen.expired()) << "the session of an ended run outlived the manager that started it";
}

// ---------------------------------------------------------------------------
// THE REGRESSION: the connection comes back
// ---------------------------------------------------------------------------

// Ran with a pool of one, so this fails on the SECOND iteration if a tenant ever
// stops returning its connection. That is the bug this pins: ibSession held its
// pooled connection through a holder that never gave it back, and roughly thirty
// scrolls later the window simply stopped answering — no error, no log, nothing
// to see. The fix is a self-returning holder, and nothing about it is visible
// from the outside except this.
TEST_F(JobTenancyFix, RentedRunsDoNotExhaustTheConnectionPool)
{
	if (!ready) GTEST_SKIP();

	ibConnectionPool* const pool = ibApplicationInstance::GetConnectionPool();
	ASSERT_NE(pool, nullptr);

	ibJobManager manager(ib::AppDataCtorToken{});

	constexpr int kRuns = 8;   // well past the pool's single slot
	for (int i = 0; i < kRuns; ++i) {
		std::atomic<bool> ran { false };
		std::shared_ptr<ibBackgroundRun> run;

		ASSERT_NO_THROW(
			run = manager.StartBackground(
				[&ran](ibSession*) { ran.store(true); return ibValue(); },
				ibString::Format(wxT("portion %d"), i), ibJobTenancy::Tenant))
			<< "run " << i << " could not take a connection — the previous tenant "
			   "never gave its own back";

		ASSERT_TRUE(run->Wait(10000)) << "run " << i << " never completed";
		EXPECT_TRUE(run->Error().IsEmpty()) << "run " << i << ": " << run->Error();
		EXPECT_TRUE(ran.load())            << "run " << i << " did not execute its body";

		// Drop the handle: the run owns its session, and the session is what gives
		// the connection back. Held handles are exactly how a form keeps a portion,
		// so this is the ordinary path, not a test-only teardown.
		run.reset();
	}

	EXPECT_LE(pool->LiveSize(), kPoolMax)
		<< "the pool grew past its cap — connections were not returned";

	manager.Stop();
}

// ---------------------------------------------------------------------------
// Where a run has got to
// ---------------------------------------------------------------------------

// ⭐ SetStatus IN A RUN WITH NO WINDOW IS WHERE THE RUN HAS GOT TO (#646) — its activity, which code_status and Active
// Users read; it reached nothing before. A rented run, because it is the one that comes up here without an application;
// the road is the same for every run.
TEST_F(JobTenancyFix, SetStatusInARunIsItsActivity)
{
	if (!ready) GTEST_SKIP();

	ibJobManager manager(ib::AppDataCtorToken{});

	ibString seen;
	auto run = manager.StartBackground(
		[&seen](ibSession*) {
			ibValueSystemFunction::SetStatus(wxT("half way"));
			seen = ibBackgroundRun::Current()->Activity();
			return ibValue();
		},
		wxT("a counted read"), ibJobTenancy::Tenant);

	ASSERT_TRUE(run->Wait(10000));
	EXPECT_TRUE(run->Error().IsEmpty()) << run->Error();
	EXPECT_EQ(seen, ibString(wxT("half way")));

	manager.Stop();
}
