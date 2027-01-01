// =============================================================================
// PostgreSQL dialect — executed against a REAL server (integration scope).
//
// WHY THIS TARGET EXISTS. Everything else in the suite runs on SQLite, and
// SQLite is the polygon: fast, embedded, reproducible, and perfect for pinning
// SEMANTICS — how a query is built, how columns are laid out, how composition
// behaves. What it cannot pin is the other half: whether the SERVER agrees.
//
// The existing dialect tests (test_dialectDictionary, test_materializationDialect)
// check that we RENDER the right SQL per driver. Nobody checked that the driver
// then reads the answer back correctly — and PostgreSQL is the engine production
// runs on, while SQLite is being kept for tests and the log.
//
// So this target executes, on a live server, exactly the things that differ
// between engines and cannot differ silently:
//
//   * numeric precision — a decimal must survive the round trip unrounded;
//   * timestamps — a date with a time, back as the same instant;
//   * guids — the identity column type, back as the same string;
//   * blobs — bytes in, same bytes out;
//   * upsert — the dialect's own spelling (ON CONFLICT), including the second
//     write that must UPDATE rather than duplicate;
//   * the fold only this engine does — GROUP BY ROLLUP — asserted on the road
//     it took as well as on the answer (queryRoad.h).
//
// CONNECTION comes from the environment, so the same binary is a no-op on a
// developer machine and a real test in CI:
//
//   OES_PG_HOST (default 127.0.0.1)  OES_PG_PORT (default 5432)
//   OES_PG_DB   (default oes_test)   OES_PG_USER / OES_PG_PASSWORD
//
// Without OES_PG_USER every test SKIPS — a missing server is not a failure,
// it is an absent opportunity to check.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/datetime.h>   // wxDateTime - the engine's headers include no wx

#include <wx/init.h>
#include <wx/string.h>

#include "backend/databaseLayer/postgres/postgresDatabaseLayer.h"
#include "backend/databaseLayer/databaseResultSet.h"
#include "backend/databaseLayer/preparedStatement.h"
#include "backend/databaseLayer/databaseLayerException.h"
#include "backend/backend_exception.h"
#include "backend/appData.h"                                  // ibApplicationInstance — the door reads through the application's pool
#include "backend/compiler/value.h"                           // ibValue / ibNumber / g_value*CLSID
#include "backend/databaseLayer/connectionPool.h"             // ibConnectionPool::ThreadHolder
#include "backend/databaseLayer/connectionHolder.h"           // ibDatabaseConnectionHolder
#include "backend/query/dataQueryBuilder.h"                   // ibDataQueryBuilder — a totals through the door
#include "backend/query/queryProvider.h"                      // ibQueryRamTable — the rows a temp table is made of
#include "backend/query/querySelectorTree.h"                  // ibSelectorTree — the headings that come back
#include "backend/query/provider/database/tempTableManager.h" // ibTempTableManager — a table on the server for them
#include "core/description/typeDescription.h"                 // ibTypeDescription
#include "queryRoad.h"                                        // MeasureSent — the road a totals took

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <memory>
#include <thread>

namespace {

ibString EnvOr(const char* name, const ibString& fallback)
{
	const char* value = std::getenv(name);
	return (value != nullptr && *value != '\0') ? ibString::FromUTF8(value) : fallback;
}

bool HaveServer()
{
	const char* user = std::getenv("OES_PG_USER");
	return user != nullptr && *user != '\0';
}

std::shared_ptr<ibDatabaseLayerPostgres> OpenFresh()
{
	auto db = std::make_shared<ibDatabaseLayerPostgres>();
	const bool opened = db->Open(
		EnvOr("OES_PG_HOST", wxT("127.0.0.1")),
		EnvOr("OES_PG_PORT", wxT("5432")),
		EnvOr("OES_PG_DB", wxT("oes_test")),
		EnvOr("OES_PG_USER", wxT("postgres")),
		EnvOr("OES_PG_PASSWORD", wxEmptyString));
	if (!opened)
		return nullptr;
	return db;
}

// One connection for the whole target: opening PostgreSQL is a network round
// trip plus authentication, and every test here needs the same database.
class PostgresDialect : public ::testing::Test {
protected:
	static void SetUpTestSuite()
	{
		if (!HaveServer())
			return;

		static wxInitializer s_wxInit;   // wxString / wxDateTime need wxBase up

		s_db = std::make_shared<ibDatabaseLayerPostgres>();
		const bool opened = s_db->Open(
			EnvOr("OES_PG_HOST", wxT("127.0.0.1")),
			EnvOr("OES_PG_PORT", wxT("5432")),
			EnvOr("OES_PG_DB", wxT("oes_test")),
			EnvOr("OES_PG_USER", wxT("postgres")),
			EnvOr("OES_PG_PASSWORD", wxEmptyString));

		if (!opened)
			s_db.reset();
	}

	static void TearDownTestSuite()
	{
		if (s_db) {
			s_db->Close();
			s_db.reset();
		}
	}

	void SetUp() override
	{
		if (!HaveServer())
			GTEST_SKIP() << "OES_PG_USER not set — no PostgreSQL to talk to";
		if (!s_db)
			GTEST_SKIP() << "PostgreSQL is configured but did not open";
	}

	static std::shared_ptr<ibDatabaseLayerPostgres> s_db;
};

std::shared_ptr<ibDatabaseLayerPostgres> PostgresDialect::s_db;

} // namespace

TEST_F(PostgresDialect, NumericSurvivesTheRoundTripUnrounded)
{
	// The case SQLite cannot answer: it stores numerics as doubles, so a value
	// that must stay exact is exact there by luck. PostgreSQL has a real
	// NUMERIC, and the driver has to read it back without going through a
	// double on the way.
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_numeric"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_numeric (v NUMERIC(28,10))"));
	s_db->RunQuery(wxT("INSERT INTO oes_dialect_numeric (v) VALUES (12345678901234.1234567891)"));

	// ibResultSetGuard, NOT unique_ptr. A result set is owned by the LAYER as well
	// as by the caller: RunQueryWithResults registers it, and the layer closes
	// whatever is still registered when it goes away. Deleting it directly leaves
	// that registration pointing at freed memory, and the layer's destructor walks
	// into it — the process then dies AFTER the last test passes, which is exactly
	// how this read (all four green, then SIGSEGV at teardown, with only
	// "ResultSet NOT closed and cleaned up by the ibDatabaseLayer dtor" as a hint).
	// The guard calls Close() and CloseResultSet(), so both owners agree.
	ibResultSetGuard rs(s_db,
		s_db->RunQueryWithResults(wxT("SELECT v FROM oes_dialect_numeric")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());

	EXPECT_EQ(wxT("12345678901234.1234567891"), rs->GetResultString(1));

	s_db->RunQuery(wxT("DROP TABLE oes_dialect_numeric"));
}

// The zeros at the end of a fraction are the scale the server computed with, not the value.
TEST_F(PostgresDialect, AComputedNumberHasNoZerosOfTheScale)
{
	ibResultSetGuard rs(s_db, s_db->RunQueryWithResults(wxT("SELECT -127.000000::numeric, 57251.950000::numeric, 100::numeric, 0.000::numeric, 1200.50::numeric(15,2)")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(rs->GetResultNumber(1).ToString(), ibString(wxT("-127")));
	EXPECT_EQ(rs->GetResultNumber(2).ToString(), ibString(wxT("57251.95")));
	EXPECT_EQ(rs->GetResultNumber(3).ToString(), ibString(wxT("100")));
	EXPECT_EQ(rs->GetResultNumber(4).ToString(), ibString(wxT("0")));
	EXPECT_EQ(rs->GetResultNumber(5).ToString(), ibString(wxT("1200.5")));
}

// The server spells a boolean `t` or `f`, and `f` is not `0`: compared with that alone every boolean of a base read as true -
// a document not posted as posted (2026-12-27).
TEST_F(PostgresDialect, AFalseBooleanReadsAsFalse)
{
	ibResultSetGuard rs(s_db, s_db->RunQueryWithResults(wxT("SELECT FALSE, TRUE, NULL::boolean, 0, 1, bool_and(v) FROM (VALUES (TRUE), (FALSE)) AS s(v)")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());
	EXPECT_FALSE(rs->GetResultBool(1));
	EXPECT_TRUE(rs->GetResultBool(2));
	EXPECT_FALSE(rs->GetResultBool(3));
	EXPECT_FALSE(rs->GetResultBool(4));
	EXPECT_TRUE(rs->GetResultBool(5));
	EXPECT_FALSE(rs->GetResultBool(6));
}

// What the statement computed has the type the driver tells: nobody else knows it - no column of the application stands behind
// a sum of a nested query. A NUMERIC the driver did not know was read as text, and a report's totals passed it over: 0 in
// place of the sum (2026-12-27).
TEST_F(PostgresDialect, AComputedColumnTellsItsType)
{
	ibResultSetGuard rs(s_db, s_db->RunQueryWithResults(
		wxT("SELECT SUM(s.v), COUNT(*), MAX(s.w), MAX(s.k::text)::uuid, 1.5::numeric / 3 FROM (SELECT 1.25::numeric(15,2) AS v, 'a'::char(3) AS w, '00000000-0000-0000-0000-000000000001'::uuid AS k) AS s")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ibResultSetMetaData* const types = rs->GetMetaData();
	ASSERT_NE(types, nullptr);
	EXPECT_EQ(types->GetColumnType(1), ibResultSetMetaData::COLUMN_DOUBLE);
	EXPECT_EQ(types->GetColumnType(2), ibResultSetMetaData::COLUMN_INTEGER);
	EXPECT_EQ(types->GetColumnType(3), ibResultSetMetaData::COLUMN_STRING);
	EXPECT_EQ(types->GetColumnType(4), ibResultSetMetaData::COLUMN_STRING);
	EXPECT_EQ(types->GetColumnType(5), ibResultSetMetaData::COLUMN_DOUBLE);
}

// A floating value the server computed is spelled at its own digits - fifteen for a float8, six for a float4 - as
// SQLite spells its doubles: 0.3, not PostgreSQL 12's shortest 0.30000000000000004 (extra_float_digits = 0, set at
// Open, 2026-11-05).
TEST_F(PostgresDialect, AFloatingValueIsSpelledAtItsOwnDigits)
{
	ibResultSetGuard rs(s_db, s_db->RunQueryWithResults(wxT("SELECT 0.1::float8 + 0.2::float8, 0.1::float4")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(0, rs->GetResultNumber(1).Compare(ibNumber(ibString(wxT("0.3"))))) << rs->GetResultNumber(1).ToString();
	EXPECT_EQ(0, rs->GetResultNumber(2).Compare(ibNumber(ibString(wxT("0.1"))))) << rs->GetResultNumber(2).ToString();
}

TEST_F(PostgresDialect, TimestampComesBackAsTheSameInstant)
{
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_stamp"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_stamp (v TIMESTAMP)"));

	// ibStatementGuard for the same reason the result set has one: PrepareStatement
	// registers the statement with the LAYER, so deleting it directly leaves that
	// registration dangling and the layer's dtor walks into freed memory.
	ibStatementGuard stmt(s_db,
		s_db->PrepareStatement(wxT("INSERT INTO oes_dialect_stamp (v) VALUES (?)")));
	ASSERT_TRUE(static_cast<bool>(stmt));

	const ibDateTime written(2026, 8, 4, 16, 33, 48);
	stmt->SetParamDate(1, written);
	stmt->RunQuery();

	ibResultSetGuard rs(s_db,
		s_db->RunQueryWithResults(wxT("SELECT v FROM oes_dialect_stamp")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());

	const ibDateTime read = rs->GetResultDate(1);
	EXPECT_EQ(written, read)
		<< "a timestamp must not drift through the driver";

	s_db->RunQuery(wxT("DROP TABLE oes_dialect_stamp"));
}

TEST_F(PostgresDialect, BlobBytesAreReturnedIntact)
{
	// Blobs are where drivers differ most: PostgreSQL wants BYTEA with its own
	// escaping, and a byte that is mangled on the way in is invisible until
	// somebody reads a schedule, a settings record or a value storage back.
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_blob"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_blob (v BYTEA)"));

	const unsigned char payload[] = { 0x00, 0x01, 0xFE, 0xFF, 0x7F, 0x80, 0x0A, 0x0D };

	ibStatementGuard stmt(s_db,
		s_db->PrepareStatement(wxT("INSERT INTO oes_dialect_blob (v) VALUES (?)")));
	ASSERT_TRUE(static_cast<bool>(stmt));
	stmt->SetParamBlob(1, payload, sizeof(payload));
	stmt->RunQuery();

	ibResultSetGuard rs(s_db,
		s_db->RunQueryWithResults(wxT("SELECT v FROM oes_dialect_blob")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());

	ibMemoryBuffer readBack;
	rs->GetResultBlob(1, readBack);
	ASSERT_EQ(sizeof(payload), readBack.GetDataLen());
	EXPECT_EQ(0, memcmp(payload, readBack.GetData(), sizeof(payload)));

	s_db->RunQuery(wxT("DROP TABLE oes_dialect_blob"));
}

TEST_F(PostgresDialect, TheLeastAndGreatestOfAReferenceKeyAreFolded)
{
	// A reference's key is BYTEA here, and PostgreSQL folds no bytea by MIN / MAX of its own: the routines a database
	// is made with add them (#868), and a NULL among the keys — a row that reached no reference — is passed over, not
	// taken for the answer. The uuid pair beside them is held to the same.
	ASSERT_TRUE(s_db->CreateMissingRoutines());

	ibResultSetGuard keys(s_db, s_db->RunQueryWithResults(wxT(
		"SELECT encode(MIN(v), 'hex'), encode(MAX(v), 'hex') FROM (VALUES (NULL::bytea), ('\\x02'::bytea), ")
		wxT("('\\x03'::bytea), ('\\x01'::bytea), (NULL::bytea)) AS t(v)")));
	ASSERT_TRUE(static_cast<bool>(keys));
	ASSERT_TRUE(keys->Next());
	EXPECT_EQ(wxT("01"), keys->GetResultString(1));
	EXPECT_EQ(wxT("03"), keys->GetResultString(2));

	ibResultSetGuard guids(s_db, s_db->RunQueryWithResults(wxT(
		"SELECT CAST(MIN(v) AS TEXT), CAST(MAX(v) AS TEXT) FROM (VALUES (NULL::uuid), ")
		wxT("('00000000-0000-0000-0000-000000000002'::uuid), ('00000000-0000-0000-0000-000000000001'::uuid)) AS t(v)")));
	ASSERT_TRUE(static_cast<bool>(guids));
	ASSERT_TRUE(guids->Next());
	EXPECT_EQ(wxT("00000000-0000-0000-0000-000000000001"), guids->GetResultString(1));
	EXPECT_EQ(wxT("00000000-0000-0000-0000-000000000002"), guids->GetResultString(2));
}

// What a measurement shows of a statement (databaseProfiler.h) - asked once it ran, of the server, with the values it ran with.
TEST_F(PostgresDialect, APreparedStatementTellsItsPlan)
{
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_plan"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_plan (k INTEGER PRIMARY KEY, v TEXT)"));
	{
		ibStatementGuard stmt(s_db, s_db->PrepareStatement(wxT("SELECT v FROM oes_dialect_plan WHERE k = ?")));
		ASSERT_TRUE(static_cast<bool>(stmt));
		stmt->SetParamInt(1, 7);
		ibResultSetGuard rs(s_db, stmt->RunQueryWithResults());
		const ibString plan = stmt->GetPlan();
		EXPECT_TRUE(plan.Contains(wxT("oes_dialect_plan"))) << plan;
		EXPECT_TRUE(plan.Contains(wxT("cost="))) << plan;
	}
	{
		// …and asked of a write, it does not write again
		ibStatementGuard stmt(s_db, s_db->PrepareStatement(wxT("INSERT INTO oes_dialect_plan (k, v) VALUES (?, 'a')")));
		stmt->SetParamInt(1, 1);
		stmt->RunQuery();
		EXPECT_TRUE(stmt->GetPlan().Contains(wxT("Insert"))) << stmt->GetPlan();
	}
	ibResultSetGuard rs(s_db, s_db->RunQueryWithResults(wxT("SELECT COUNT(*) FROM oes_dialect_plan")));
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(rs->GetResultInt(1), 1);
}

// A plan the server refuses leaves the transaction it was asked in as it was: what was written before it is committed.
TEST_F(PostgresDialect, APlanRefusedDoesNotAbortTheTransaction)
{
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_plan"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_plan (k INTEGER PRIMARY KEY)"));
	s_db->BeginTransaction();
	s_db->RunQuery(wxT("INSERT INTO oes_dialect_plan (k) VALUES (1)"));
	{
		ibStatementGuard stmt(s_db, s_db->PrepareStatement(wxT("LOCK TABLE oes_dialect_plan IN SHARE MODE")));   // EXPLAIN takes no LOCK
		stmt->RunQuery();
		EXPECT_TRUE(stmt->GetPlan().IsEmpty()) << stmt->GetPlan();
	}
	s_db->RunQuery(wxT("INSERT INTO oes_dialect_plan (k) VALUES (2)"));
	s_db->Commit();

	ibResultSetGuard rs(s_db, s_db->RunQueryWithResults(wxT("SELECT COUNT(*) FROM oes_dialect_plan")));
	ASSERT_TRUE(rs->Next());
	EXPECT_EQ(rs->GetResultInt(1), 2);
}

TEST_F(PostgresDialect, UpsertUpdatesInsteadOfDuplicating)
{
	// The register (sys_job) and the shared clock both depend on this: the
	// dialect renders ON CONFLICT for PostgreSQL, and the SECOND write must
	// change the row rather than add one.
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_upsert"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_upsert (k VARCHAR(36) PRIMARY KEY, v INTEGER)"));

	s_db->RunQuery(wxT("INSERT INTO oes_dialect_upsert (k, v) VALUES ('key', 1) ")
		wxT("ON CONFLICT (k) DO UPDATE SET v = EXCLUDED.v"));
	s_db->RunQuery(wxT("INSERT INTO oes_dialect_upsert (k, v) VALUES ('key', 2) ")
		wxT("ON CONFLICT (k) DO UPDATE SET v = EXCLUDED.v"));

	ibResultSetGuard rs(s_db,
		s_db->RunQueryWithResults(wxT("SELECT count(*) AS c, max(v) AS m FROM oes_dialect_upsert")));
	ASSERT_TRUE(static_cast<bool>(rs));
	ASSERT_TRUE(rs->Next());

	EXPECT_EQ(1, rs->GetResultInt(1)) << "upsert inserted a second row";
	EXPECT_EQ(2, rs->GetResultInt(2)) << "upsert did not update the existing row";

	s_db->RunQuery(wxT("DROP TABLE oes_dialect_upsert"));
}

// A noWait transaction must be refused when the row is held, not block.
// The safety statement_timeout is only so a broken lock_timeout fails this
// test in a few seconds instead of hanging the job; the refusal we want is
// lock_not_available (55P03), which fires before that bound.
TEST_F(PostgresDialect, NoWaitDoesNotWaitForAHeldRow)
{
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_nowait"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_nowait (id INTEGER PRIMARY KEY)"));
	s_db->RunQuery(wxT("INSERT INTO oes_dialect_nowait (id) VALUES (1)"));

	const auto holder = OpenFresh();
	const auto waiter = OpenFresh();
	ASSERT_TRUE(holder);
	ASSERT_TRUE(waiter);

	holder->BeginTransaction();
	// RunQuery rejects a SELECT (it wants COMMAND_OK). The row lock is the
	// transaction's, so it outlives this result.
	{
		ibResultSetGuard held(holder,
			holder->RunQueryWithResults(wxT("SELECT id FROM oes_dialect_nowait WHERE id = 1 FOR UPDATE")));
		ASSERT_TRUE(static_cast<bool>(held));
		ASSERT_TRUE(held->Next());
	}

	waiter->RunQuery(wxT("SET statement_timeout = '3s'"));
	ibDatabaseLayer::ibTxOptions opts;
	opts.noWait = true;
	waiter->BeginTransaction(opts);

	ibString state;
	const auto started = std::chrono::steady_clock::now();
	try {
		ibResultSetGuard blocked(waiter,
			waiter->RunQueryWithResults(wxT("SELECT id FROM oes_dialect_nowait WHERE id = 1 FOR UPDATE")));
		if (blocked && blocked->Next())
			state = wxT("acquired");
	}
	catch (const ibDatabaseLayerException& err) {
		// lock_not_available. The statement path records the SQLSTATE, so the
		// refusal is not guessed from the server's message.
		state = err.GetSqlState();
	}
	catch (const ibBackendInterruptException&) {
		state = wxT("57014");
	}
	const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - started).count();

	if (waiter->IsActiveTransaction())
		waiter->RollBack();
	if (holder->IsActiveTransaction())
		holder->RollBack();
	waiter->Close();
	holder->Close();
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_nowait"));

	EXPECT_EQ(wxT("55P03"), state)
		<< "a noWait transaction must be refused for the lock, not cancelled: " << state.utf8_str();
	EXPECT_LT(waited, 1000) << "waited " << waited << " ms";
}

// …and what is only tried (rollbackOnly) waits its turn, however short a wait the server sets for others, and is not committed by
// whoever asks: two scenarios beside each other write one row, and the second is not refused for the first.
TEST_F(PostgresDialect, WhatIsOnlyTriedWaitsAndIsNotKept)
{
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_tried"));
	s_db->RunQuery(wxT("CREATE TABLE oes_dialect_tried (id INTEGER PRIMARY KEY, n INTEGER)"));
	s_db->RunQuery(wxT("INSERT INTO oes_dialect_tried (id, n) VALUES (1, 0)"));

	const auto holder = OpenFresh();
	const auto waiter = OpenFresh();
	ASSERT_TRUE(holder);
	ASSERT_TRUE(waiter);
	waiter->RunQuery(wxT("SET lock_timeout = '100ms'"));

	ibDatabaseLayer::ibTxOptions tried;
	tried.rollbackOnly = true;
	holder->BeginTransaction(tried);
	holder->RunQuery(wxT("UPDATE oes_dialect_tried SET n = 1 WHERE id = 1"));
	std::thread first([&holder] {
		std::this_thread::sleep_for(std::chrono::milliseconds(600));
		holder->RollBack();
	});

	waiter->BeginTransaction(tried);
	const auto started = std::chrono::steady_clock::now();
	EXPECT_NO_THROW(waiter->RunQuery(wxT("UPDATE oes_dialect_tried SET n = 2 WHERE id = 1")));
	const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
	first.join();
	EXPECT_GT(waited, 300) << "the row was held, and the wait the server sets is 100 ms";

	EXPECT_THROW(waiter->Commit(), ibBackendDatabaseException);
	EXPECT_TRUE(waiter->IsActiveTransaction()) << "refused, it is still its owner's to take back";
	waiter->RollBack();
	{
		ibResultSetGuard kept(s_db, s_db->RunQueryWithResults(wxT("SELECT n FROM oes_dialect_tried WHERE id = 1")));
		ASSERT_TRUE(kept && kept->Next());
		EXPECT_EQ(kept->GetResultInt(wxT("n")), 0);
	}
	waiter->Close();
	holder->Close();
	s_db->RunQuery(wxT("DROP TABLE IF EXISTS oes_dialect_tried"));
}

// =============================================================================
// THE FOLD ONLY THIS ENGINE DOES. PostgreSQL folds every level of a totals in one statement (GROUP BY ROLLUP); SQLite
// and Firebird have none, so on them a figure the groups below do not add up to — an average, a count of distinct
// values — is folded in memory. Nothing else in the suite sees this fold run, so it is asserted on the road as well as
// on the answer. The door reads through the application's pool, so this fixture brings one up over the same server.
// =============================================================================
namespace {

class PostgresRoads : public ::testing::Test {
protected:
	void SetUp() override
	{
		if (!HaveServer())
			GTEST_SKIP() << "OES_PG_USER not set — no PostgreSQL to talk to";
		static wxInitializer s_wxInit;   // wxString / wxDateTime need wxBase up
		m_db = OpenFresh();
		if (m_db == nullptr)
			GTEST_SKIP() << "PostgreSQL is configured but did not open";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		pool->Init(m_db, /*maxSize=*/1, /*minIdle=*/0);
	}

	void TearDown() override
	{
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	std::shared_ptr<ibDatabaseLayerPostgres> m_db;
};

} // namespace

// An average under two levels of headings: no plain GROUP BY adds it up from the groups below, so the server folds
// every level at once and what comes back is the headings — three items, two categories, the grand total — not the
// eight rows. Every average is whole, so the figures are compared exactly.
TEST_F(PostgresRoads, AnAverageUnderHeadingsIsFoldedByRollup)
{
	const ibMetaId CAT = 801, ITEM = 802, QTY = 803;
	ibQueryRamTable ram;
	ram.AddColumn(CAT,  wxT("cat"),  ibTypeDescription(g_valueStringCLSID));
	ram.AddColumn(ITEM, wxT("item"), ibTypeDescription(g_valueStringCLSID));
	ram.AddColumn(QTY,  wxT("qty"),  ibTypeDescription(g_valueNumberCLSID));
	const auto add = [&](const ibString& cat, const ibString& item, long qty) {
		const long r = ram.AppendRow();
		ram.SetCell(r, CAT,  ibValue(cat));
		ram.SetCell(r, ITEM, ibValue(item));
		ram.SetCell(r, QTY,  ibValue(ibNumber(qty)));
	};
	add(wxT("a"), wxT("x"), 10); add(wxT("a"), wxT("x"), 20); add(wxT("a"), wxT("x"), 30);   // x: 20
	add(wxT("a"), wxT("y"), 40); add(wxT("a"), wxT("y"), 60);                                // y: 50, a: 160 / 5 = 32
	add(wxT("b"), wxT("z"), 6);  add(wxT("b"), wxT("z"), 8);  add(wxT("b"), wxT("z"), 10);   // z: 8, b: 8; all: 184 / 8 = 23

	ibDatabaseConnectionHolder* holder = ibConnectionPool::ThreadHolder();
	ASSERT_NE(holder, nullptr);
	const std::unique_ptr<ibTempTableManager> temp = ibTempTableManager::Materialise(holder, ram, nullptr);
	ASSERT_NE(temp, nullptr) << "PostgreSQL vends a temp-table dialect";
	std::shared_ptr<const ibBackendQueryColumn> cat, item, qty;
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : temp->Queryable()->GetQueryColumns()) {
		if      (c->GetColumnId() == CAT)  cat  = c;
		else if (c->GetColumnId() == ITEM) item = c;
		else if (c->GetColumnId() == QTY)  qty  = c;
	}
	ASSERT_TRUE(cat != nullptr && item != nullptr && qty != nullptr);

	ibDataQueryBuilder q(holder);
	q.From(temp->Queryable());
	q.TotalBy(cat, ibDimensionKind::Elements);
	q.TotalBy(item, ibDimensionKind::Elements);
	q.Totals().Avg(qty, wxT("Mean"));
	ibSelectorTree tree;
	const SentToDatabase sent = MeasureSent([&] { tree = q.SelectTotals(); });

	const auto mean = [&qty](const ibSelectorTree::Node& node) { return node.m_values.at(qty->GetColumnId()).GetNumber(); };
	EXPECT_EQ(0, mean(tree.Root()).Compare(ibNumber(23))) << "the grand average is over the rows, not over the groups";
	std::map<ibString, ibNumber> byCat, byItem;
	for (const std::unique_ptr<ibSelectorTree::Node>& c : tree.Root().m_children) {
		byCat[c->m_values.at(cat->GetColumnId()).GetString()] = mean(*c);
		for (const std::unique_ptr<ibSelectorTree::Node>& i : c->m_children)
			byItem[i->m_values.at(item->GetColumnId()).GetString()] = mean(*i);
	}
	ASSERT_EQ(byCat.size(), 2u);
	ASSERT_EQ(byItem.size(), 3u);
	EXPECT_EQ(0, byCat[wxT("a")].Compare(ibNumber(32)));
	EXPECT_EQ(0, byCat[wxT("b")].Compare(ibNumber(8)));
	EXPECT_EQ(0, byItem[wxT("x")].Compare(ibNumber(20)));
	EXPECT_EQ(0, byItem[wxT("y")].Compare(ibNumber(50)));
	EXPECT_EQ(0, byItem[wxT("z")].Compare(ibNumber(8)));

	EXPECT_TRUE(std::any_of(sent.m_texts.begin(), sent.m_texts.end(),
		[](const ibString& text) { return text.Contains(wxT("ROLLUP")); })) << sent;
	EXPECT_EQ(sent.m_rows, 6u) << "the headings came back, not the eight rows\n" << sent;
	EXPECT_TRUE(std::any_of(sent.m_databasePlans.begin(), sent.m_databasePlans.end(),
		[](const ibString& plan) { return plan.Contains(wxT("Aggregate")); })) << "the measurement shows how the server folded them\n" << sent;
}
