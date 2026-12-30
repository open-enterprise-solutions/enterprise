// =============================================================================
// A fold over a value brought to a type — `SUM(CAST(x AS Number(15, 2)))`, MAX, MIN, AVG, `String(10)` — run as a script
// runs it, over a document's rows written in a base the platform's own DDL made: SQLite, and Firebird where its kit is
// laid out beside the binary (CI's Firebird job runs `Firebird*`).
//
// A CAST standing as a value is answered over the row that came back, never by an engine, and a fold is the statement's.
// The fold was written with nothing to fold: the base was sent `SUM()`, which Firebird refused, and over a nested query
// computed in memory the column came back empty (#925). The value is now brought to its type over the rows one level
// down, and the fold reads it there as a field.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <chrono>
#include <map>
#include <memory>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>
#include <wx/stdpaths.h>

#include "activeMetaDataAccess.h"
#include "queryRoad.h"                          // MeasureSent, Mentions — what a read sent
#include "backend/appData.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#ifdef OES_USE_FIREBIRD
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#endif
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/query/columnLayout.h"
#include "backend/query/provider/database/columnCodec.h"
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/query/queryable.h"            // ibSourceMetaDataScope — the application a query resolves its sources in
#include "backend/restructureInfo.h"
#include "backend/system/value/valueQuery.h"    // ibValueQueryExec, ibValueQueryResult
#include "backend/system/value/valueTable.h"    // ibValueModelTable — a result, unloaded

namespace {

enum class ibFoldBase { SQLite, Firebird };

struct QueryFoldOverCast : ::testing::TestWithParam<ibFoldBase> {
	wxInitializer                    m_wxInit;
	std::shared_ptr<ibDatabaseLayer> db;
	ibString                         dbPath;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectDocument*                 sale = nullptr;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = Open();
		if (db == nullptr)
			GTEST_SKIP() << "no client for this base on this machine (" << dbPath.ToStdString() << ")";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		sale = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(sale, nullptr);
		sale->SetName(wxT("Sale"));
		sale->GetDocumentNumber()->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(nullptr, cfg->BuildSchemaSnapshot(), nullptr, &report), 1);
		ASSERT_FALSE(report.HasErrors());
		Settle();

		// Three sales numbered 1, 2 and 3; the second is not posted. Posted: 1 and 3, a quarter of each 0.25 and 0.75.
		for (int number = 1; number <= 3; ++number)
			Write(ibDateTime(2025, 7, number, 10, 0, 0), number, number != 2);
		Settle();
	}
	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		if (!dbPath.IsEmpty() && wxFileExists(dbPath))
			wxRemoveFile(dbPath);
	}

	std::shared_ptr<ibDatabaseLayer> Open() {
		if (GetParam() == ibFoldBase::SQLite) {
			dbPath = wxFileName::CreateTempFileName(wxT("oesfold"));
			auto sqlite = std::make_shared<ibDatabaseLayerSQLite>();
			return sqlite->Open(dbPath) ? sqlite : nullptr;
		}
#ifdef OES_USE_FIREBIRD
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		dbPath = wxFileName(wxStandardPaths::Get().GetTempDir(),
			ibString::Format(wxT("oes_fb_fold_%lld.fdb"), (long long)now)).GetFullPath();
		try {
			auto firebird = std::make_shared<ibDatabaseLayerFirebird>();
			firebird->SetUser(wxT("SYSDBA"));
			firebird->SetPassword(wxT("masterkey"));
			return firebird->Open(dbPath) ? firebird : nullptr;
		}
		catch (...) {
			return nullptr;   // no client on this machine
		}
#else
		return nullptr;
#endif
	}

	static void Settle() {
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		ibSchemaBuilder(nullptr).Flush();
		if (db_query->IsActiveTransaction())
			db_query->Commit();
	}

	// A value said as the fields that hold it - the same codec a document's write goes through.
	void Assign(std::vector<ibDmlAssign>& out, const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& value) const {
		const std::vector<ibString> fields = ColumnFieldNames(*column);
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		ibColumnCodec::WriteValue(*column, cfg.get(), value, &capture, position);
		const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
		for (size_t i = 0; i < fields.size(); ++i)
			out.push_back(ibDmlAssign{ fields[i], (i < consts.size() && consts[i]) ? consts[i] : ibConst(ibValue()) });
	}

	// A written sale: its row, as the document's own write lays it out.
	void Write(const ibDateTime& when, int number, bool posted) {
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		std::vector<ibDmlAssign> row;
		Assign(row, sale->GetDataReference()->GetQueryColumn(), ref);
		Assign(row, sale->GetDocumentDate()->GetQueryColumn(), ibValue(when));
		Assign(row, sale->GetDocumentNumber()->GetQueryColumn(), ibValue(ibNumber(number)));
		Assign(row, sale->GetDocumentPosted()->GetQueryColumn(), ibValue(posted));
		Assign(row, sale->GetDataDeletionMark()->GetQueryColumn(), ibValue(false));
		ibDatabaseQueryBuilder insert;
		EXPECT_GE(insert.Execute(ibInsert(sale->GetQueryable()->GetQueryTableName(), row)), 0);
	}

	// The rows of `New Query(text).Execute().Unload()`, each its cells by the names asked for.
	std::vector<std::map<ibString, ibValue>> Rows(const ibString& text, const std::vector<ibString>& names) const {
		const ibSourceMetaDataScope application(cfg.get());
		std::vector<std::map<ibString, ibValue>> rows;
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue said(text);
		ibValue* init[] = { &said };
		EXPECT_TRUE(query->Init(init, 1)) << text;
		ibValue result, unloaded;
		ibValueQueryResult* read = nullptr;
		ibValueModelTable* table = nullptr;
		EXPECT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0)) << text;
		if (!result.ConvertToValue(read) || read == nullptr
		    || !read->CallAsFunc(read->FindMethod(wxT("Unload")), unloaded, nullptr, 0)
		    || !unloaded.ConvertToValue(table) || table == nullptr) {
			ADD_FAILURE() << "no table for: " << text.ToStdString();
			return rows;
		}
		const ibValuePtr<ibValueModelTable> held(table);
		const std::shared_ptr<ibValueIteratorState> walk = ibValue(held).CreateIterator();
		ibValue row;
		while (walk != nullptr && walk->MoveNext(row)) {
			std::map<ibString, ibValue>& cells = rows.emplace_back();
			for (const ibString& name : names)
				row.GetPropVal(row.FindProp(name), cells[name]);
		}
		return rows;
	}

	// The row whose `key` is `value`.
	static const std::map<ibString, ibValue>* RowOf(const std::vector<std::map<ibString, ibValue>>& rows,
	                                                const ibString& key, bool value) {
		for (const std::map<ibString, ibValue>& row : rows)
			if (row.at(key).GetBoolean() == value)
				return &row;
		return nullptr;
	}
};

::testing::AssertionResult IsNumber(const ibValue& value, const ibNumber& expected) {
	if (value.GetType() == ibValueTypes::TYPE_NUMBER && value.GetNumber().Compare(expected) == 0)
		return ::testing::AssertionSuccess();
	return ::testing::AssertionFailure() << "got '" << value.GetString().ToStdString() << "' of type "
	                                     << static_cast<int>(value.GetType()) << ", expected " << ibValue(expected).GetString().ToStdString();
}

const ibNumber kQuarter = ibNumber(1) / ibNumber(4);

} // namespace

// Grouped, the five folds over a value brought to a number, and MAX over one brought to a string: each is the fold of the
// values cast, beside the fold of the field itself, and nothing sent to the base folds nothing.
TEST_P(QueryFoldOverCast, EachFoldOverACastFoldsTheValuesCast) {
	std::vector<std::map<ibString, ibValue>> rows;
	const SentToDatabase sent = MeasureSent([&] {
		rows = Rows(wxT("SELECT S.Posted AS P, SUM(CAST(S.Number / 4 AS Number(15, 2))) AS B, SUM(S.Number) AS A, "
		                "MAX(CAST(S.Number AS Number)) AS Hi, MIN(CAST(S.Number AS Number(12, 2))) AS Lo, "
		                "AVG(CAST(S.Number AS Number(15, 2))) AS Mean, COUNT(CAST(S.Number AS Number)) AS N, "
		                "MAX(CAST(S.Number AS String(10))) AS Text "
		                "FROM Document.Sale AS S GROUP BY S.Posted"),
		            { wxT("P"), wxT("B"), wxT("A"), wxT("Hi"), wxT("Lo"), wxT("Mean"), wxT("N"), wxT("Text") });
	});
	ASSERT_EQ(rows.size(), 2u) << sent;
	const std::map<ibString, ibValue>* posted = RowOf(rows, wxT("P"), true);
	const std::map<ibString, ibValue>* draft  = RowOf(rows, wxT("P"), false);
	ASSERT_NE(posted, nullptr);
	ASSERT_NE(draft, nullptr);
	EXPECT_TRUE(IsNumber(posted->at(wxT("B")), ibNumber(1)));            // 0.25 + 0.75
	EXPECT_TRUE(IsNumber(posted->at(wxT("A")), ibNumber(4)));
	EXPECT_TRUE(IsNumber(posted->at(wxT("Hi")), ibNumber(3)));
	EXPECT_TRUE(IsNumber(posted->at(wxT("Lo")), ibNumber(1)));
	EXPECT_TRUE(IsNumber(posted->at(wxT("Mean")), ibNumber(2)));
	EXPECT_TRUE(IsNumber(posted->at(wxT("N")), ibNumber(2)));
	EXPECT_EQ(posted->at(wxT("Text")).GetString(), wxT("3"));
	EXPECT_TRUE(IsNumber(draft->at(wxT("B")), ibNumber(2) * kQuarter));
	EXPECT_TRUE(IsNumber(draft->at(wxT("A")), ibNumber(2)));
	EXPECT_EQ(draft->at(wxT("Text")).GetString(), wxT("2"));
	for (const wxChar* empty : { wxT("SUM()"), wxT("MAX()"), wxT("MIN()"), wxT("AVG()"), wxT("COUNT()") })
		EXPECT_EQ(Mentions(sent, empty), 0u) << sent;
}

// …and with no grouping: the one row of the whole.
TEST_P(QueryFoldOverCast, AFoldOverACastWithNoGroupingIsTheWholesFold) {
	const std::vector<std::map<ibString, ibValue>> rows =
		Rows(wxT("SELECT SUM(CAST(S.Number / 4 AS Number(15, 2))) AS B, MAX(CAST(S.Number AS Number)) AS Hi FROM Document.Sale AS S"),
		     { wxT("B"), wxT("Hi") });
	ASSERT_EQ(rows.size(), 1u);
	EXPECT_TRUE(IsNumber(rows[0].at(wxT("B")), ibNumber(6) * kQuarter));
	EXPECT_TRUE(IsNumber(rows[0].at(wxT("Hi")), ibNumber(3)));
}

// ⭐ A FIGURE A STATEMENT COMPUTES BESIDE ONE KEPT UNDER A TAG IS THE SAME FIGURE. A union lined up in memory took from a later
// branch the field of the role alone: a sum is one field and a cast constant a tag and a value, and neither found the other's -
// the reserve of a warehouse beside its stock came back empty, and so did the stock.
TEST_P(QueryFoldOverCast, AUnionOfAComputedFigureAndACastConstantKeepsBoth) {
	const std::vector<std::map<ibString, ibValue>> rows =
		Rows(wxT("SELECT A.S AS S, CAST(0 AS Number) AS R FROM (SELECT S.Posted AS P, SUM(S.Number) AS S FROM Document.Sale AS S GROUP BY S.Posted) AS A "
		         "UNION ALL SELECT 7, B.S FROM (SELECT S.Posted AS P, SUM(S.Number) AS S FROM Document.Sale AS S GROUP BY S.Posted) AS B"),
		     { wxT("S"), wxT("R") });
	ASSERT_EQ(rows.size(), 4u);
	ibNumber first(0), second(0);
	for (const std::map<ibString, ibValue>& row : rows) {
		EXPECT_EQ(row.at(wxT("S")).GetType(), ibValueTypes::TYPE_NUMBER);
		EXPECT_EQ(row.at(wxT("R")).GetType(), ibValueTypes::TYPE_NUMBER);
		first += row.at(wxT("S")).GetNumber();
		second += row.at(wxT("R")).GetNumber();
	}
	EXPECT_TRUE(IsNumber(ibValue(first), ibNumber(20)));
	EXPECT_TRUE(IsNumber(ibValue(second), ibNumber(6)));
}

// Over a nested query with UNION ALL, computed in memory: the fold over the cast came back empty in every row.
TEST_P(QueryFoldOverCast, AFoldOverACastOfANestedUnionIsFilled) {
	const std::vector<std::map<ibString, ibValue>> rows =
		Rows(wxT("SELECT D.P AS P, SUM(CAST(D.X AS Number(15, 2))) AS B, SUM(D.X) AS A "
		         "FROM (SELECT S.Posted AS P, S.Number AS X FROM Document.Sale AS S "
		         "UNION ALL SELECT S.Posted, 0 FROM Document.Sale AS S) AS D GROUP BY D.P"),
		     { wxT("P"), wxT("B"), wxT("A") });
	ASSERT_EQ(rows.size(), 2u);
	const std::map<ibString, ibValue>* posted = RowOf(rows, wxT("P"), true);
	ASSERT_NE(posted, nullptr);
	EXPECT_TRUE(IsNumber(posted->at(wxT("B")), ibNumber(4)));
	EXPECT_TRUE(IsNumber(posted->at(wxT("A")), ibNumber(4)));
}

// A fold over a cast in HAVING judges the groups, and one selected orders them by its name.
TEST_P(QueryFoldOverCast, AFoldOverACastJudgesAndOrdersTheGroups) {
	const std::vector<std::map<ibString, ibValue>> kept =
		Rows(wxT("SELECT S.Posted AS P FROM Document.Sale AS S GROUP BY S.Posted HAVING SUM(CAST(S.Number AS Number(15, 2))) > 3"),
		     { wxT("P") });
	ASSERT_EQ(kept.size(), 1u);
	EXPECT_TRUE(kept[0].at(wxT("P")).GetBoolean());

	const std::vector<std::map<ibString, ibValue>> ordered =
		Rows(wxT("SELECT S.Posted AS P, SUM(CAST(S.Number AS Number)) AS B FROM Document.Sale AS S GROUP BY S.Posted ORDER BY B DESC"),
		     { wxT("P") });
	ASSERT_EQ(ordered.size(), 2u);
	EXPECT_TRUE(ordered[0].at(wxT("P")).GetBoolean());
	EXPECT_FALSE(ordered[1].at(wxT("P")).GetBoolean());
}

// ⭐ A RESULT WITH TOTALS IS READ AS MANY TIMES AS IT IS ASKED: as its tree and as its records, whichever comes first.
TEST_P(QueryFoldOverCast, AResultWithTotalsIsReadMoreThanOnce) {
	const ibSourceMetaDataScope application(cfg.get());
	ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
	ibValue said(ibString(wxT("SELECT S.Posted AS P, S.Number AS N FROM Document.Sale AS S GROUP BY S.Posted, S.Number ORDER BY N TOTALS BY P")));
	ibValue* init[] = { &said };
	ASSERT_TRUE(query->Init(init, 1));
	ibValue result;
	ibValueQueryResult* read = nullptr;
	ASSERT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0));
	ASSERT_TRUE(result.ConvertToValue(read));
	ibValue byGroups = ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroups);
	for (int time = 0; time < 2; ++time) {
		ibValue tree, table;
		ibValue* grouped[] = { &byGroups };
		ASSERT_NO_THROW(read->CallAsFunc(read->FindMethod(wxT("Unload")), tree, grouped, 1)) << time;
		ASSERT_NO_THROW(read->CallAsFunc(read->FindMethod(wxT("Unload")), table, nullptr, 0)) << time;
		ibValueModelTable* rows = nullptr;
		ASSERT_TRUE(table.ConvertToValue(rows)) << time;
		EXPECT_EQ(rows->GetRowCount(), 3) << time;
		ibValue empty;
		ASSERT_NO_THROW(read->CallAsFunc(read->FindMethod(wxT("IsEmpty")), empty, nullptr, 0)) << time;
		EXPECT_FALSE(empty.GetBoolean()) << time;
	}
}

INSTANTIATE_TEST_SUITE_P(SQLite, QueryFoldOverCast, ::testing::Values(ibFoldBase::SQLite));
INSTANTIATE_TEST_SUITE_P(Firebird, QueryFoldOverCast, ::testing::Values(ibFoldBase::Firebird));
