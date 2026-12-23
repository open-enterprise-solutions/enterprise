// =============================================================================
// OES Enterprise — two transactions that write a totals row's FIRST movement at once, against a live Firebird
//
// A register's trigger adds a movement to the totals row of its key, and inserts that row where there is none
// (MERGE). Two transactions that open a key together both see none and both insert it: the second waits for the
// first to commit, and was then refused — "attempt to store duplicate value … TOTALS_PK … At trigger" — a row its
// statement's snapshot could not see. A posting was lost so whenever a few callers opened a period together (one
// document of 24 by eight callers, 2026-12-23). The driver runs such a statement again
// (ibPreparedStatementFirebirdWrapper::DoRunQuery); a duplicate that is one is refused as it was.
//
// SKIPS when no Firebird client can be loaded — the general CI jobs have none (docs/portability.md).
// CI's Firebird job runs `Firebird*` with the kit beside the binary, and fails on a skip.
// =============================================================================

#include <gtest/gtest.h>

#include "backend/backend_exception.h"
#include "backend/databaseLayer/databaseLayerException.h"
#include "backend/databaseLayer/databaseResultSet.h"
#include "backend/databaseLayer/preparedStatement.h"
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"

#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

namespace {

ibString ScratchDbPath(const char* testName)
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
	return wxFileName(wxStandardPaths::Get().GetTempDir(),
		ibString::Format(ibT("oes_fb_race_%s_%lld.fdb"), testName, (long long)now)).GetFullPath();
}

class FirebirdTotalsRace : public ::testing::Test {
protected:
	// shared_ptr: a statement holds a weak_ptr back to its layer.
	std::shared_ptr<ibDatabaseLayerFirebird> one, two;   // two connections of one base
	ibString dbPath;

	std::shared_ptr<ibDatabaseLayerFirebird> Connect() const {
		auto layer = std::make_shared<ibDatabaseLayerFirebird>();
		layer->SetUser(ibT("SYSDBA"));
		layer->SetPassword(ibT("masterkey"));
		return layer->Open(dbPath) ? layer : nullptr;
	}

	void SetUp() override {
		dbPath = ScratchDbPath(::testing::UnitTest::GetInstance()->current_test_info()->name());
		// The constructor loads fbclient and raises where there is none, so only that is guarded.
		try { one = Connect(); }
		catch (...) { one.reset(); }
		if (!one)
			GTEST_SKIP() << "no Firebird client on this machine (" << dbPath.ToStdString() << ")";

		one->RunQuery(ibT("CREATE TABLE MOVES (K INTEGER NOT NULL, N INTEGER NOT NULL)"));
		one->RunQuery(ibT("CREATE TABLE TOTALS (K INTEGER NOT NULL, N INTEGER NOT NULL)"));
		one->RunQuery(ibT("CREATE UNIQUE INDEX TOTALS_PK ON TOTALS (K)"));
		// Whole: a text run otherwise is taken apart by its `;`, and a trigger's body has them.
		one->RunStatement(ibString(ibT("CREATE TRIGGER MOVES_AI FOR MOVES ACTIVE AFTER INSERT POSITION 0 AS BEGIN ")
			ibT("MERGE INTO TOTALS t USING (SELECT NEW.K AS K, NEW.N AS N FROM RDB$DATABASE) s ON (t.K = s.K) ")
			ibT("WHEN MATCHED THEN UPDATE SET N = t.N + s.N WHEN NOT MATCHED THEN INSERT (K, N) VALUES (s.K, s.N); END")));
		two = Connect();
		ASSERT_NE(two, nullptr);
	}

	void TearDown() override {
		for (auto& layer : { two, one })
			if (layer && layer->IsOpen()) layer->Close();
		two.reset();
		one.reset();
		if (wxFileExists(dbPath)) wxRemoveFile(dbPath);
	}

	// As the engine writes a movement: one prepared INSERT.
	static void Move(const std::shared_ptr<ibDatabaseLayerFirebird>& layer, int key, int amount) {
		ibPreparedStatement* insert = layer->PrepareStatement(ibString(ibT("INSERT INTO MOVES (K, N) VALUES (?, ?)")));
		insert->SetParamInt(1, key);
		insert->SetParamInt(2, amount);
		insert->RunQuery();
		layer->CloseStatement(insert);
	}

	int Value(const ibString& query) {
		ibDatabaseResultSet* rs = one->RunQueryWithResults(query);
		int value = -1;
		if (rs != nullptr) {
			if (rs->Next())
				value = rs->GetResultInt(1);
			one->CloseResultSet(rs);
		}
		return value;
	}
};

} // namespace

TEST_F(FirebirdTotalsRace, TheSecondWriterOfANewKeyAddsToTheRowTheFirstInserted)
{
	one->BeginTransaction();
	Move(one, 7, 10);   // the row of key 7 inserted, and not committed

	std::string refused;
	std::atomic<bool> done{ false };
	std::thread second([&] {
		try {
			two->BeginTransaction();
			Move(two, 7, 5);   // waits for the first, then finds a row it could not see
			two->Commit();
		}
		catch (const std::exception& err) { refused = err.what(); }
		done = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	EXPECT_FALSE(done) << "the second writer did not wait for the first: the race was not met";
	one->Commit();
	second.join();

	EXPECT_EQ(refused, "");
	EXPECT_EQ(Value(ibT("SELECT COUNT(*) FROM TOTALS")), 1);
	EXPECT_EQ(Value(ibT("SELECT N FROM TOTALS WHERE K = 7")), 15);
	EXPECT_EQ(Value(ibT("SELECT COUNT(*) FROM MOVES")), 2);
}

// A row that is there for every snapshot is refused, and once: the statement does not run for ever.
TEST_F(FirebirdTotalsRace, ATrueDuplicateIsStillRefused)
{
	one->RunQuery(ibT("CREATE UNIQUE INDEX MOVES_UQ ON MOVES (K, N)"));
	Move(one, 1, 1);
	EXPECT_THROW(Move(one, 1, 1), ibDatabaseLayerException);
	EXPECT_EQ(Value(ibT("SELECT N FROM TOTALS WHERE K = 1")), 1) << "the refused movement reached the totals";
}
