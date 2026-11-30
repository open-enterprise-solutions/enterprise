// =============================================================================
// A query's text, run as a script runs it - New Query(text), SetParameter, Execute() - over a document's rows in an
// application in memory, its base an SQLite file. What is pinned is what the script gets back:
//
//   * a package answers with its last result, and a DROP, having none, leaves the one before (#694);
//   * a selection counts its rows, and the walk stays on the row it stood on (#690);
//   * DISTINCT over a grouped select keeps the values it groups and computes (#693);
//   * a Boolean - a constant or a parameter - is a condition on its own (#691);
//   * (a, b) IN (SELECT …) reads a temporary table (#692);
//   * `T.*` is every field of one source, in its order, and `X.*` naming no source is refused (#707).
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <map>
#include <memory>
#include <set>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/query/columnLayout.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/provider/database/columnCodec.h"
#include "backend/query/queryable.h"            // ibSourceMetaDataScope — the application a query resolves its sources in
#include "backend/system/value/valueQuery.h"    // ibValueQueryExec, ibValueQueryResult, ibValueQuerySelect
#include "backend/system/value/valueTable.h"    // ibValueModelTable — a result, unloaded

namespace {

struct QueryRunFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's. The binary runs VES
	// (test_compiler.cpp), so TearDown puts it back, as StyleGuard does.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString                               dbPath;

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
		db = std::make_shared<ibDatabaseLayerSQLite>();
		// A file, not :memory: - a package may read on a second connection, and a clone of :memory: is another,
		// empty, database.
		dbPath = wxFileName::CreateTempFileName(wxT("oesqry"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		sale = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(sale, nullptr);
		sale->SetName(wxT("Sale"));
		// Numbered by a number, so a select can add the numbers up.
		sale->GetDocumentNumber()->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + sale->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + FieldList(sale) + wxT(")"));
		// Three sales, numbered 1, 2 and 3, a day apart.
		for (int number = 1; number <= 3; ++number)
			Write(ibDateTime(2025, 7, number, 10, 0, 0), number);
	}
	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		if (!dbPath.IsEmpty()) {
			if (wxFileExists(dbPath)) wxRemoveFile(dbPath);
			if (wxFileExists(dbPath + wxT("-wal"))) wxRemoveFile(dbPath + wxT("-wal"));
			if (wxFileExists(dbPath + wxT("-shm"))) wxRemoveFile(dbPath + wxT("-shm"));
		}
	}

	// Every field a read of the document selects, declared by what it holds, as the platform's own DDL declares them.
	static ibString FieldList(const ibValueMetaObjectDocument* doc) {
		ibString list;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : doc->GetQueryable()->GetQueryColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
		return list;
	}
	static ibString SqliteTypeOf(const ibString& field) {
		if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
		if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
		if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
		return wxT(" INTEGER");   // _TYPE, _RTRef, _B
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
	void Write(const ibDateTime& when, int number) {
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), sale->GetMetaID(), ibGuid(ibGuid::newGuid())));
		std::vector<ibDmlAssign> row;
		Assign(row, sale->GetDataReference()->GetQueryColumn(), ref);
		Assign(row, sale->GetDocumentDate()->GetQueryColumn(), ibValue(when));
		Assign(row, sale->GetDocumentNumber()->GetQueryColumn(), ibValue(ibNumber(number)));
		Assign(row, sale->GetDocumentPosted()->GetQueryColumn(), ibValue(true));
		Assign(row, sale->GetDataDeletionMark()->GetQueryColumn(), ibValue(false));
		ibDatabaseQueryBuilder insert;
		EXPECT_GE(insert.Execute(ibInsert(sale->GetQueryable()->GetQueryTableName(), row)), 0);
	}

	// What Execute() gives for a query's text - New Query(text), SetParameter for each one given - under the application
	// the caller's scope names.
	static ibValue Executed(const ibString& text, const std::map<ibString, ibValue>& parameters = {}) {
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue said(text);
		ibValue* init[] = { &said };
		EXPECT_TRUE(query->Init(init, 1)) << text;
		for (const auto& [name, value] : parameters) {
			ibValue named(name), given(value);
			ibValue* args[] = { &named, &given };
			EXPECT_TRUE(query->CallAsProc(query->FindMethod(wxT("SetParameter")), args, 2)) << name;
		}
		ibValue result;
		EXPECT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0)) << text;
		return result;
	}
	// …unloaded, as `Execute().Unload()` - null when it gives no table.
	static ibValuePtr<ibValueModelTable> Unloaded(const ibValue& result) {
		ibValueQueryResult* rows = nullptr;
		ibValue unloaded;
		ibValueModelTable* table = nullptr;
		if (!result.ConvertToValue(rows) || rows == nullptr
		    || !rows->CallAsFunc(rows->FindMethod(wxT("Unload")), unloaded, nullptr, 0)
		    || !unloaded.ConvertToValue(table) || table == nullptr)
			return nullptr;
		return ibValuePtr<ibValueModelTable>(table);   // held past the unloaded value that hands it out
	}
	// The rows a text gives; -1 when it gives none.
	long RowsOf(const ibString& text, const std::map<ibString, ibValue>& parameters = {}) const {
		const ibSourceMetaDataScope application(cfg.get());
		const ibValuePtr<ibValueModelTable> table = Unloaded(Executed(text, parameters));
		return table ? table->GetRowCount() : -1;
	}
	// The columns a text gives; -1 when it gives none.
	long ColumnsOf(const ibString& text) const {
		const ibSourceMetaDataScope application(cfg.get());
		const ibValuePtr<ibValueModelTable> table = Unloaded(Executed(text));
		return table ? static_cast<long>(table->GetColumnCollection()->GetColumnCount()) : -1;
	}

	// A result walked as code walks it - Select(), Next() - each row its fields by the names asked for.
	static std::vector<std::map<ibString, ibValue>> Walked(const ibValue& result, const std::vector<ibString>& names) {
		std::vector<std::map<ibString, ibValue>> rows;
		ibValueQueryResult* read = nullptr;
		ibValue selected;
		ibValueQuerySelect* selection = nullptr;
		if (!result.ConvertToValue(read) || read == nullptr
		    || !read->CallAsFunc(read->FindMethod(wxT("Select")), selected, nullptr, 0)
		    || !selected.ConvertToValue(selection) || selection == nullptr)
			return rows;
		const long next = selection->FindMethod(wxT("Next"));
		ibValue more;
		while (selection->CallAsFunc(next, more, nullptr, 0) && more.GetBoolean()) {
			std::map<ibString, ibValue>& row = rows.emplace_back();
			for (const ibString& name : names)
				selection->GetPropVal(selection->FindProp(name), row[name]);
		}
		return rows;
	}
};

} // namespace

// A package answers with its last statement's rows, not with the count its first one put into the temporary table;
// a DROP at the end has no rows of its own, so the statement before it answers.
TEST_F(QueryRunFix, APackageAnswersWithItsLastResult) {
	EXPECT_EQ(RowsOf(wxT("SELECT Number INTO Picked FROM Document.Sale WHERE Number > 1; SELECT Number FROM Picked")), 2);
	EXPECT_EQ(RowsOf(wxT("SELECT Number INTO Kept FROM Document.Sale WHERE Number > 1; SELECT Number FROM Kept; DROP Kept")), 2);
}

// Count() is the number of rows the walk gives, asked on any row; the walk goes on from the row it stood on.
TEST_F(QueryRunFix, ASelectionCountsItsRowsAndTheWalkStaysWhereItIs) {
	const ibSourceMetaDataScope application(cfg.get());
	ibValueQueryResult* read = nullptr;
	const ibValue result = Executed(wxT("SELECT Number FROM Document.Sale"));
	ASSERT_TRUE(result.ConvertToValue(read) && read != nullptr);
	ibValue selected;
	ASSERT_TRUE(read->CallAsFunc(read->FindMethod(wxT("Select")), selected, nullptr, 0));
	ibValueQuerySelect* selection = nullptr;
	ASSERT_TRUE(selected.ConvertToValue(selection) && selection != nullptr);
	const long next = selection->FindMethod(wxT("Next"));
	const long count = selection->FindMethod(wxT("Count"));

	ibValue more, counted;
	ASSERT_TRUE(selection->CallAsFunc(next, more, nullptr, 0));
	ASSERT_TRUE(more.GetBoolean());
	ASSERT_TRUE(selection->CallAsFunc(count, counted, nullptr, 0));
	EXPECT_EQ(counted.GetInteger(), 3);

	int after = 0;
	while (selection->CallAsFunc(next, more, nullptr, 0) && more.GetBoolean())
		++after;
	EXPECT_EQ(after, 2) << "the walk went on from the first row";
	ASSERT_TRUE(selection->CallAsFunc(count, counted, nullptr, 0));
	EXPECT_EQ(counted.GetInteger(), 3);
}

// DISTINCT over a grouped select gave the right number of rows with every field empty and a computed sum zero; an
// output the server cannot compute, such as PRESENTATION, was the same.
TEST_F(QueryRunFix, DistinctOverAGroupKeepsTheValuesItGroupsAndComputes) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> grouped = Walked(Executed(wxT(
		"SELECT DISTINCT S.Ref AS Ref, SUM(S.Number) + SUM(S.Number) AS Q FROM Document.Sale AS S GROUP BY S.Ref")),
		{ wxT("Ref"), wxT("Q") });
	ASSERT_EQ(grouped.size(), 3u);
	std::set<int> doubled;
	for (const std::map<ibString, ibValue>& row : grouped) {
		EXPECT_FALSE(row.at(wxT("Ref")).IsEmpty());
		doubled.insert(row.at(wxT("Q")).GetInteger());
	}
	EXPECT_EQ(doubled, (std::set<int>{ 2, 4, 6 }));

	const std::vector<std::map<ibString, ibValue>> presented = Walked(Executed(wxT(
		"SELECT DISTINCT PRESENTATION(S.Ref) AS P FROM Document.Sale AS S ORDER BY P")), { wxT("P") });
	ASSERT_EQ(presented.size(), 3u);
	for (const std::map<ibString, ibValue>& row : presented)
		EXPECT_FALSE(row.at(wxT("P")).GetString().IsEmpty());
}

// A Boolean constant or parameter stands as a condition by itself, alone or beside another.
TEST_F(QueryRunFix, ABooleanIsAConditionOnItsOwn) {
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale WHERE TRUE")), 3);
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale WHERE FALSE")), 0);
	const ibString either = wxT("SELECT Number FROM Document.Sale WHERE &All OR Number = &N");
	EXPECT_EQ(RowsOf(either, { { wxT("All"), ibValue(false) }, { wxT("N"), ibValue(ibNumber(2)) } }), 1);
	EXPECT_EQ(RowsOf(either, { { wxT("All"), ibValue(true) }, { wxT("N"), ibValue(ibNumber(2)) } }), 3);
}

// A pair of fields IN a temporary table's rows: answered over that table, not refused.
TEST_F(QueryRunFix, ATupleInReadsATemporaryTable) {
	EXPECT_EQ(RowsOf(wxT(
		"SELECT Number, Posted INTO Picked FROM Document.Sale WHERE Number = 2;"
		"SELECT Number FROM Document.Sale WHERE (Number, Posted) IN (SELECT Number, Posted FROM Picked)")), 1);
}

// `T.*` is every field of one source - the same fields `*` gives over that source alone, a temporary table's too -
// and `X.*` that names no source of the select is refused, not read as nothing.
TEST_F(QueryRunFix, AStarOfOneSourceIsEveryFieldOfIt) {
	const long all = ColumnsOf(wxT("SELECT * FROM Document.Sale"));
	ASSERT_GT(all, 0);
	EXPECT_EQ(ColumnsOf(wxT("SELECT S.* FROM Document.Sale AS S")), all);
	EXPECT_EQ(ColumnsOf(wxT("SELECT S.Number AS N, S.* FROM Document.Sale AS S")), all + 1);
	EXPECT_EQ(ColumnsOf(wxT("SELECT Number, Posted INTO Picked FROM Document.Sale; SELECT P.* FROM Picked AS P")), 2);

	const ibSourceMetaDataScope application(cfg.get());
	EXPECT_THROW(Executed(wxT("SELECT X.* FROM Document.Sale AS S")), ibCoreException);
}
