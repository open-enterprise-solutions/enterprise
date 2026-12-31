// =============================================================================
// OES Enterprise — ibConnectionPool unit tests
//
// Exercises the pool's public lifecycle on a directly-constructed instance
// (no global ibApplicationInstance required), and who holds a connection of a
// pool of one: a holder, its scope, its transaction.
// =============================================================================

#include <gtest/gtest.h>

#include "backend/appHost.h"   // the process's own pool
#include "backend/backend_exception.h"
#include "backend/databaseLayer/connectionHolder.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/preparedStatement.h"
#include "backend/databaseLayer/databaseMemoryBase.h"
#include "mock_database_layer.h"

#include <functional>

// ---------------------------------------------------------------------------
// Lifecycle: IsInitialised flips on Init, off on Shutdown
// ---------------------------------------------------------------------------

TEST(ConnectionPool, IsInitialisedFalseBeforeInit) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    EXPECT_FALSE(pool.IsInitialised());
}

TEST(ConnectionPool, IsInitialisedAfterInit) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, /*maxSize=*/8, /*minIdle=*/2);
    EXPECT_TRUE(pool.IsInitialised());
    pool.Shutdown();
}

TEST(ConnectionPool, ShutdownClearsInitialised) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, 8, 2);
    pool.Shutdown();
    EXPECT_FALSE(pool.IsInitialised());
}

// ---------------------------------------------------------------------------
// Sizing: minIdle pre-warms, maxSize caps
// ---------------------------------------------------------------------------

TEST(ConnectionPool, MaxAndMinIdleConfigured) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, /*maxSize=*/16, /*minIdle=*/4);
    EXPECT_EQ(pool.MaxSize(), 16u);
    EXPECT_EQ(pool.MinIdle(), 4u);
    pool.Shutdown();
}

TEST(ConnectionPool, LiveSizeAtLeastMinIdleAfterInit) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, /*maxSize=*/8, /*minIdle=*/3);
    // Init should pre-warm to at least minIdle entries (master + clones).
    EXPECT_GE(pool.LiveSize(), 3u);
    pool.Shutdown();
}

TEST(ConnectionPool, LiveSizeNeverExceedsMax) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, /*maxSize=*/2, /*minIdle=*/0);
    EXPECT_LE(pool.LiveSize(), 2u);
    pool.Shutdown();
}

TEST(ConnectionPool, ShutdownIsIdempotent) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, 4, 1);
    pool.Shutdown();
    pool.Shutdown();   // second call must be a no-op, not a crash
    EXPECT_FALSE(pool.IsInitialised());
}

TEST(ConnectionPool, ReinitializeReplacesPrimary) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto first  = std::make_shared<MockDatabaseLayer>();
    auto second = std::make_shared<MockDatabaseLayer>();
    pool.Init(first, 4, 1);
    pool.Init(second, 6, 2);   // second Init wins
    EXPECT_EQ(pool.MaxSize(), 6u);
    EXPECT_EQ(pool.MinIdle(), 2u);
    pool.Shutdown();
}

// ---------------------------------------------------------------------------
// Idle / live counts symmetry
// ---------------------------------------------------------------------------

TEST(ConnectionPool, IdleSizeDoesNotExceedLive) {
    ibConnectionPool pool(ib::AppDataCtorToken{});
    auto primary = std::make_shared<MockDatabaseLayer>();
    pool.Init(primary, 8, 4);
    EXPECT_LE(pool.IdleSize(), pool.LiveSize());
    pool.Shutdown();
}

// ---------------------------------------------------------------------------
// Who holds a connection
// ---------------------------------------------------------------------------

namespace {

// A pool of one connection and two people at it.
struct PoolOfOne : ::testing::Test {
    PoolOfOne() {
        pool.Init(std::make_shared<MockDatabaseLayer>(), /*maxSize=*/1, /*minIdle=*/0);
        first.SetPool(&pool);
        second.SetPool(&pool);
    }
    ~PoolOfOne() override { pool.Shutdown(); }

    // Whether the second is given the connection now, without waiting for it.
    bool IsFree() {
        try {
            return second.EnsureConnection(std::chrono::milliseconds(1)) != nullptr;
        }
        catch (const ibBackendException&) {
            return false;
        }
    }

    ibConnectionPool pool{ ib::AppDataCtorToken{} };
    ibSingleConnectionHolder first, second;
};

} // namespace

// A session that asked for its connection once - "is the base open" - and went on kept it until its user left, and the
// thirty-third user of a server waited half a minute for one of thirty-two idle connections (2026-12-31).
TEST_F(PoolOfOne, AConnectionAskedForIsHeldOnlyWhileItIsUsed) {
    std::shared_ptr<ibDatabaseLayer> conn = first.EnsureConnection();
    ASSERT_NE(conn, nullptr);
    EXPECT_FALSE(IsFree());
    // …asked for twice, it is one connection, and is given back with the last of the two
    std::shared_ptr<ibDatabaseLayer> again = first.EnsureConnection();
    EXPECT_EQ(again, conn);
    conn.reset();
    EXPECT_FALSE(IsFree());
    again.reset();
    EXPECT_EQ(pool.IdleSize(), 1u);
    EXPECT_TRUE(IsFree());
}

TEST_F(PoolOfOne, ATransactionKeepsTheConnectionItWasBegunOn) {
    first.EnsureConnection()->BeginTransaction();
    EXPECT_TRUE(first.IsActiveTransaction());
    EXPECT_FALSE(IsFree());
    first.EnsureConnection()->Commit();
    EXPECT_FALSE(first.IsActiveTransaction());
    EXPECT_TRUE(IsFree());
}

TEST_F(PoolOfOne, AScopeOverAConnectionAskedForHoldsItWhileItLasts) {
    first.EnsureConnection();
    {
        ibConnectionScope scope = first.OpenConnectionScope();
        EXPECT_FALSE(IsFree());
        {
            ibConnectionScope inner = first.OpenConnectionScope();
            EXPECT_EQ(inner.shared(), scope.shared());
        }
        EXPECT_FALSE(IsFree());
    }
    EXPECT_TRUE(IsFree());
}

// The register's readings build their tree with a builder and run it with another: the first asked the pool too.
TEST_F(PoolOfOne, ABuilderThatOnlyBuildsTakesNoConnection) {
    ibConnectionScope reading = second.OpenConnectionScope();
    ibDatabaseQueryBuilder q(&first);
    q.From(ibT("Totals")).Limit(1);
    EXPECT_NE(q.Build().m_root, nullptr);
    EXPECT_THROW(first.EnsureConnection(std::chrono::milliseconds(1)), ibBackendException);
}

namespace {

// A statement nobody closed: tells of its end.
struct LeftStatement : ibPreparedStatement {
    explicit LeftStatement(std::function<void()> ended) : m_ended(std::move(ended)) {}
    ~LeftStatement() override { m_ended(); }

    void Close() override {}
    void SetParamInt(int, int) override {}
    void SetParamDouble(int, double) override {}
    void SetParamNumber(int, const ibNumber&) override {}
    void SetParamString(int, const ibString&) override {}
    void SetParamNull(int) override {}
    void SetParamBlob(int, const void*, long) override {}
    void SetParamDate(int, const ibDateTime&) override {}
    void SetParamBool(int, bool) override {}
    int  GetParameterCount() override { return 0; }
    int  RunQuery() override { return 0; }
    ibDatabaseResultSet* RunQueryWithResults() override { return nullptr; }

    std::function<void()> m_ended;
};

// …and what a driver does with one it has prepared: the connection keeps it, to close it if nobody does.
struct Keeping : ibDatabaseLayer {
    static void Keep(ibDatabaseLayer& layer, ibPreparedStatement* statement) {
        (layer.*&Keeping::LogStatementForCleanup)(statement);
    }
};

} // namespace

// A person leaves with a statement open. The connection was free before the statement was closed, so the next person took
// it, and what was closed was the statement they had just begun: the server fell as two left and sixteen came (2026-12-31).
TEST(ConnectionPool, AConnectionIsNobodysUntilWhatWasLeftOnItIsClosed) {
    // The process's own pool: a holder's end lets go of nothing in one the process does not know.
    ibConnectionPool& pool = *ibApplicationHost::GetQueryMemoryManager().GetConnectionPool();

    std::size_t closed = 0, idleAtTheClose = 0, idleWhileHeld = 0;
    {
        ibSingleConnectionHolder leaving;
        leaving.SetPool(&pool);
        Keeping::Keep(*leaving.EnsureConnection(), new LeftStatement([&] { ++closed; idleAtTheClose = pool.IdleSize(); }));
        idleWhileHeld = pool.IdleSize();
    }
    EXPECT_EQ(closed, 1u);
    EXPECT_EQ(idleAtTheClose, idleWhileHeld);
    EXPECT_EQ(pool.IdleSize(), idleWhileHeld + 1);
}
