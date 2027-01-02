// =============================================================================
// A query's text, run as a script runs it - New Query(text), SetParameter, Execute() - over a document's rows in an
// application in memory, its base an SQLite file. What is pinned is what the script gets back:
//
//   * a package answers with its last result, and a DROP, having none, leaves the one before (#694);
//   * a selection counts its rows, and the walk stays on the row it stood on (#690);
//   * DISTINCT over a grouped select keeps the values it groups and computes (#693);
//   * a Boolean - a constant or a parameter - is a condition on its own (#691);
//   * (a, b) IN (SELECT …) reads a temporary table (#692);
//   * `T.*` is every field of one source, in its order, and `X.*` naming no source is refused (#707);
//   * TOP n picks the rows a temporary table keeps by the order written with it (#739);
//   * `T.Ref.Presentation` is PRESENTATION(T.Ref), in SELECT, WHERE and ORDER BY (#743);
//   * a CASE branch may be a condition, and a CASE stands as a condition (#740);
//   * a minus before a number, and arithmetic over constants, are a value a comparison takes;
//   * a figure of TOTALS may be a CASE over folds (#736);
//   * HAVING says what a WHERE says over the figures — folds added, compared, OR-ed, asked IS NULL, BETWEEN, IN — with
//     no GROUP BY over the one group, and over a join; TOTALS add up the groups it keeps (#873);
//   * a CASE worked out over the finished row reads what its conditions ask of, not its arms alone (#1030);
//   * a column of a constant, a parameter or a text made in the query holds its value whole (#1031);
//   * a field after CAST(… AS T) is T's, whatever the other sources hold (#734);
//   * over a LEFT JOIN, a CASE comparing a scalar call (#750) and a walk inside a CASE (#742) are answered;
//   * a fold of a CASE comparing two fields of a join is answered over its rows;
//   * a CASE of a string and a reference reads each as it is, selected and grouped by (#750);
//   * a CASE among a CASE's arms answers with its own, and ISNULL asks a computed value: ISNULL(ISNULL(a, b), c) (#1007);
//   * a grouped sort walking on from a key stays a walk from it beside a key computed through a walk (#741);
//   * a union's column that its first branch leaves NULL is typed by the branch that fills it (#738);
//   * a result of TOTALS unloads by groups as a value tree: a level per key, the records under the last (#697);
//   * ISNULL(x, 0) keeps x's decimals: the column holds both values, not the literal's whole number (#833);
//   * a nested union's column holds every branch's values: a whole first branch does not round the next, nor does a
//     whole one after a NULL one, and a day's date does not cut the next one's time (#831);
//   * a group row of a tree unloaded by groups is NULL outside its keys and totals, and a direct unload holds the NULL
//     of an outer join (#830) — but for what its key fixes, a walk from it, which its heading holds (#903);
//   * a table joined to itself is read under a word an engine takes, whatever its alias says;
//   * a reference parameter selected is the reference, on its own and in a UNION's branch (#905);
//   * MAX and MIN of a reference are references, the last and the first of its order (#868);
//   * what runs is described: a comparison in an output whose sides are not a field and a value, a condition in ON over
//     the joined table alone, a CASE standing as the WHERE (#731);
//   * a parameter standing as a condition with no value is refused for that (#735);
//   * a link may walk through a reference (#836);
//   * a LEFT JOIN nothing reads, by the joined table's key, is not made, and the rows are the same; a nested source
//     loses the outputs its reader does not name, unless DISTINCT, a UNION or the totals over it need them
//     (query-builder.md § 4.1); its reader's condition is stated inside it and answers the same (§ 4.2).
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "queryRoad.h"                          // MeasureSent, Mentions — what a read sent
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/composition/dataComposer.h"   // ibDataDBComposer — a composition over the data sets a package names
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
#include "backend/query/queryLowering.h"        // ibQueryLowering::DescribeOutput — the outputs, without the read
#include "core/query/queryParser.h"             // ibQueryParser — the text a list describes
#include "backend/system/value/valueGuid.h"          // ibValueGuid - an identifier a field keeps
#include "backend/system/value/valuePointInTime.h"   // ibValuePointInTime - a document's moment
#include "core/inputMask.h"                          // ibInputMask - what a field of its type lets be typed
#include "backend/system/value/valueQuery.h"    // ibValueQueryExec, ibValueQueryResult, ibValueQuerySelect
#include "backend/system/value/valueTable.h"    // ibValueModelTable — a result, unloaded
#include "backend/system/value/valueTree.h"     // ibValueModelTree — a result, unloaded by groups
#include "threadSpeaks.h"   // ThreadSpeaks - the language a number is read in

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
		FillApplication(root);
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + sale->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + FieldList(sale) + wxT(")"));
		// Three sales, numbered 1, 2 and 3, a day apart.
		for (int number = 1; number <= 3; ++number)
			Write(ibDateTime(2025, 7, number, 10, 0, 0), number);
	}
	// What a heir adds to the application before it runs.
	virtual void FillApplication(ibValueMetaObjectApplication* root) {}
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
	static ibString FieldList(const ibValueMetaObjectDocument* doc) { return FieldList(*doc->GetQueryable()); }
	static ibString FieldList(const ibBackendQueryable& source) {
		ibString list;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : source.GetQueryColumns())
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
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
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
	// The rows of `Execute().Unload()`, each a script's row: its cells by the names asked for, to the column's type.
	static std::vector<std::map<ibString, ibValue>> UnloadedRows(const ibString& text, const std::vector<ibString>& names) {
		std::vector<std::map<ibString, ibValue>> rows;
		const ibValuePtr<ibValueModelTable> table = Unloaded(Executed(text));
		EXPECT_TRUE(table != nullptr) << text;
		if (table == nullptr)
			return rows;
		const std::shared_ptr<ibValueIteratorState> walk = ibValue(table).CreateIterator();
		ibValue row;
		while (walk != nullptr && walk->MoveNext(row)) {
			std::map<ibString, ibValue>& cells = rows.emplace_back();
			for (const ibString& name : names)
				row.GetPropVal(row.FindProp(name), cells[name]);
		}
		return rows;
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

	// …unloaded by a traversal (QueryResultIteration), as `Execute().Unload(by)` - empty when it gives nothing.
	static ibValue UnloadedBy(const ibValue& result, ibSelectKind kind) {
		ibValueQueryResult* rows = nullptr;
		ibValue by = ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(kind), unloaded;
		ibValue* args[] = { &by };
		if (!result.ConvertToValue(rows) || rows == nullptr
		    || !rows->CallAsFunc(rows->FindMethod(wxT("Unload")), unloaded, args, 1))
			return ibValue();
		return unloaded;
	}
	// `owner.Rows`, as `foreach (Row In owner.Rows)` hands them out - a tree's or a row's.
	static std::vector<ibValue> RowsUnder(ibValue owner) {
		std::vector<ibValue> out;
		ibValue rows;
		const long prop = owner.FindProp(wxT("Rows"));
		EXPECT_GE(prop, 0);
		if (prop < 0 || !owner.GetPropVal(prop, rows))
			return out;
		const std::shared_ptr<ibValueIteratorState> walk = rows.CreateIterator();
		ibValue row;
		while (walk != nullptr && walk->MoveNext(row))
			out.push_back(row);
		return out;
	}
	// `row.name`.
	static ibValue Field(ibValue row, const ibString& name) {
		ibValue out;
		const long prop = row.FindProp(name);
		EXPECT_GE(prop, 0) << name.ToStdString();
		if (prop >= 0)
			row.GetPropVal(prop, out);
		return out;
	}
	// `row.Level()`.
	static int LevelOf(ibValue row) {
		ibValue out;
		row.CallAsFunc(row.FindMethod(wxT("Level")), out, nullptr, 0);
		return out.GetInteger();
	}

	// A result walked as code walks it - Select(), Next() - each row its fields by the names asked for. Given a traversal
	// (QueryResultIteration), Select(by): the first level of that walk.
	static std::vector<std::map<ibString, ibValue>> Walked(const ibValue& result, const std::vector<ibString>& names,
	                                                       const ibValue& by = ibValue()) {
		std::vector<std::map<ibString, ibValue>> rows;
		ibValueQueryResult* read = nullptr;
		ibValue selected, traversal(by);
		ibValue* args[] = { &traversal };
		ibValueQuerySelect* selection = nullptr;
		if (!result.ConvertToValue(read) || read == nullptr
		    || !read->CallAsFunc(read->FindMethod(wxT("Select")), selected, by.IsEmpty() ? nullptr : args, by.IsEmpty() ? 0 : 1)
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

// A parameter standing as a condition with no value given is refused for that, not as an expression the engine does
// not know (#735).
TEST_F(QueryRunFix, AParameterStandingAsAConditionWithNoValueIsRefusedForIt) {
	const ibSourceMetaDataScope application(cfg.get());
	try {
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue said(ibString(wxT("SELECT Number FROM Document.Sale WHERE &Flag"))), named(ibString(wxT("Flag"))), nothing;
		ibValue* init[] = { &said };
		ASSERT_TRUE(query->Init(init, 1));
		ibValue* args[] = { &named, &nothing };
		ASSERT_TRUE(query->CallAsProc(query->FindMethod(wxT("SetParameter")), args, 2));
		ibValue result;
		query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0);
		ADD_FAILURE() << "a parameter with no value stood as a condition";
	}
	catch (const ibCoreException& err) {
		EXPECT_TRUE(err.GetErrorDescription().Contains(wxT("'&Flag' stands as a condition and is not set")))
			<< err.GetErrorDescription();
	}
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

// TOP n written with INTO keeps the rows its ORDER BY picks: the order is not kept, it chooses. Without TOP it would sort
// for nothing, and is refused (#739).
TEST_F(QueryRunFix, TopWithAnOrderPicksTheRowsATemporaryTableKeeps) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> latest = Walked(Executed(wxT(
		"SELECT TOP 1 Number INTO Latest FROM Document.Sale ORDER BY Number DESC; SELECT Number FROM Latest")), { wxT("Number") });
	ASSERT_EQ(latest.size(), 1u);
	EXPECT_EQ(latest.front().at(wxT("Number")).GetInteger(), 3);
	EXPECT_THROW(Executed(wxT("SELECT Number INTO Kept FROM Document.Sale ORDER BY Number DESC; SELECT Number FROM Kept")),
		ibCoreException);
}

// `T.Ref.Presentation` is the call PRESENTATION(T.Ref): selected, sorted by and filtered on (#743).
TEST_F(QueryRunFix, APresentationAtTheEndOfAPathIsTheCall) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(wxT(
		"SELECT S.Number AS N, S.Ref.Presentation AS P, PRESENTATION(S.Ref) AS F FROM Document.Sale AS S "
		"ORDER BY S.Ref.Presentation")), { wxT("N"), wxT("P"), wxT("F") });
	ASSERT_EQ(read.size(), 3u);
	ibString second;
	for (const std::map<ibString, ibValue>& row : read) {
		EXPECT_FALSE(row.at(wxT("P")).GetString().IsEmpty());
		EXPECT_EQ(row.at(wxT("P")).GetString(), row.at(wxT("F")).GetString());
		if (row.at(wxT("N")).GetInteger() == 2)
			second = row.at(wxT("P")).GetString();
	}
	for (size_t at = 1; at < read.size(); ++at)
		EXPECT_FALSE(read[at].at(wxT("P")).GetString() < read[at - 1].at(wxT("P")).GetString()) << "sorted by it";
	EXPECT_EQ(RowsOf(wxT("SELECT S.Number FROM Document.Sale AS S WHERE S.Ref.Presentation = &P"),
		{ { wxT("P"), ibValue(second) } }), 1);
}

// A CASE branch may be a condition - `ELSE S.Number = &N` - and the CASE then stands as a condition itself: a report's
// optional filter (#740). Several WHENs, a condition in a branch, in WHERE and in SELECT.
TEST_F(QueryRunFix, ACaseBranchMayBeACondition) {
	const ibString optional = wxT("SELECT Number FROM Document.Sale AS S WHERE CASE WHEN &N = 0 THEN TRUE ELSE S.Number = &N END");
	EXPECT_EQ(RowsOf(optional, { { wxT("N"), ibValue(ibNumber(0)) } }), 3);
	EXPECT_EQ(RowsOf(optional, { { wxT("N"), ibValue(ibNumber(2)) } }), 1);
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale AS S "
		"WHERE CASE WHEN S.Number = 1 THEN S.Number > 0 WHEN S.Number = 2 THEN FALSE ELSE S.Number > 2 END")), 2);

	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> said = Walked(Executed(wxT(
		"SELECT S.Number AS N, CASE WHEN TRUE THEN S.Number > 1 ELSE FALSE END AS B FROM Document.Sale AS S")),
		{ wxT("N"), wxT("B") });
	ASSERT_EQ(said.size(), 3u);
	for (const std::map<ibString, ibValue>& row : said)
		EXPECT_EQ(row.at(wxT("B")).GetBoolean(), row.at(wxT("N")).GetInteger() > 1) << row.at(wxT("N")).GetInteger();
}

// A minus before a number is a negative number, and arithmetic over constants is a constant: a comparison takes either
// as it takes a literal (2026-12-04, checked live: `WHERE Quantity > -1` was refused as "expected a literal or a
// parameter").
TEST_F(QueryRunFix, ArithmeticOverConstantsIsAComparisonValue) {
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale AS S WHERE S.Number > -1")), 3);
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale AS S WHERE S.Number > 4 - 3")), 2);
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale AS S WHERE S.Number = &N * 2 - 1"),
		{ { wxT("N"), ibValue(ibNumber(2)) } }), 1);
	EXPECT_EQ(RowsOf(wxT("SELECT Number FROM Document.Sale AS S WHERE -1 < 0")), 3);
}

// A figure of TOTALS may be a CASE over folds - a ratio guards its zero denominator - and two of them stand side by side
// (#736: "expected a column" at the CASE).
TEST_F(QueryRunFix, AFigureMayBeACaseOverFolds) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> overall = Walked(Executed(wxT(
		"SELECT S.Number AS A, S.Number * 0 AS Z FROM Document.Sale AS S "
		"TOTALS CASE WHEN SUM(Z) = 0 THEN 0 ELSE SUM(A) / SUM(Z) END AS X, "
		"CASE WHEN SUM(A) = 0 THEN 0 ELSE SUM(A) / SUM(A) END AS Y BY OVERALL")), { wxT("X"), wxT("Y") },
		ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroups));
	ASSERT_FALSE(overall.empty()) << "the grand total heads the walk";
	EXPECT_EQ(overall.front().at(wxT("X")).GetInteger(), 0) << "the zero denominator is guarded";
	EXPECT_EQ(overall.front().at(wxT("Y")).GetInteger(), 1);
}

// A CONSTANT IS TAKEN WHEREVER A COMPUTED VALUE IS: grouped by, and on the left of LIKE, BETWEEN, IN and IS NULL.
TEST_F(QueryRunFix, AConstantStandsWhereAComputedValueDoes) {
	const ibString sales = wxT("SELECT S.Number AS N FROM Document.Sale AS S WHERE ");
	EXPECT_EQ(RowsOf(wxT("SELECT \"Goods\" AS K, SUM(S.Number) AS Q FROM Document.Sale AS S GROUP BY \"Goods\"")), 1);
	EXPECT_EQ(RowsOf(wxT("SELECT \"Goods\" AS K, S.Number AS N, SUM(S.Number) AS Q FROM Document.Sale AS S GROUP BY \"Goods\", S.Number")), 3);
	EXPECT_EQ(RowsOf(sales + wxT("\"abc\" LIKE \"a%\"")), 3);
	EXPECT_EQ(RowsOf(sales + wxT("\"abc\" NOT LIKE \"a%\"")), 0);
	EXPECT_EQ(RowsOf(sales + wxT("&P BETWEEN 1 AND 9"), { { wxT("P"), ibValue(ibNumber(5)) } }), 3);
	EXPECT_EQ(RowsOf(sales + wxT("&P IN (1, 2)"), { { wxT("P"), ibValue(ibNumber(5)) } }), 0);
	EXPECT_EQ(RowsOf(sales + wxT("\"a\" IS NULL OR S.Number = 2")), 1);
	EXPECT_EQ(RowsOf(wxT("SELECT ISNULL(\"a\", S.Number) AS K FROM Document.Sale AS S")), 3);
	// …and rows none of whose fields anybody names are rows all the same.
	const ibString joined = wxT("(SELECT CASE WHEN 1 = 2 THEN 1 ELSE 0 END AS Y FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON A.Ref = B.Ref) AS T");
	EXPECT_EQ(RowsOf(wxT("SELECT T.Y AS Y FROM ") + joined + wxT(" WHERE T.Y = 0")), 3);
	EXPECT_EQ(RowsOf(wxT("SELECT COUNT(*) AS N FROM ") + joined + wxT(" WHERE T.Y = 1 HAVING COUNT(*) = 0")), 1);
}

// HAVING says what a WHERE says, over the groups' figures (#873: only `AGG(field) <op> value` was taken; a sum of folds
// was refused about a field named '', an OR as "HAVING must compare an aggregate function to a value"). The three sales
// are three groups by their reference, each summing its own number — 1, 2, 3 — and a fold the condition alone asks for
// is no column of the result.
TEST_F(QueryRunFix, HavingSaysWhatAWhereSaysOverTheFigures) {
	const ibString grouped = wxT("SELECT S.Ref AS R, SUM(S.Number) AS Q FROM Document.Sale AS S GROUP BY S.Ref HAVING ");
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(S.Number) + SUM(S.Number) <> 4")), 2);
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(ISNULL(S.Number, 0)) <> 2")), 2);
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(S.Number) = 1 OR SUM(S.Number) = 3")), 2);
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(S.Number) > COUNT(*) * 2")), 1);
	EXPECT_EQ(RowsOf(grouped + wxT("MAX(S.Number) IS NULL")), 0);
	EXPECT_EQ(RowsOf(grouped + wxT("MAX(S.Number) IS NOT NULL")), 3);
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(S.Number) BETWEEN 2 AND 3")), 2);
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(S.Number) IN (1, 3)")), 2);
	EXPECT_EQ(RowsOf(grouped + wxT("SUM(S.Number) NOT IN (1, 3)")), 1);
	EXPECT_EQ(ColumnsOf(grouped + wxT("SUM(S.Number) + COUNT(*) <> 4")), 2);
}

// With no GROUP BY the whole result is one group, kept or dropped by its HAVING — and a field beside it that is neither
// grouped nor folded is refused, as SQL refuses it, rather than read row by row with the HAVING never applied. Over a
// join the groups' condition is the same tree.
TEST_F(QueryRunFix, HavingJudgesTheOneGroupAndTheGroupsOfAJoin) {
	EXPECT_EQ(RowsOf(wxT("SELECT SUM(S.Number) AS Q FROM Document.Sale AS S HAVING SUM(S.Number) > 5")), 1);
	EXPECT_EQ(RowsOf(wxT("SELECT SUM(S.Number) AS Q FROM Document.Sale AS S HAVING SUM(S.Number) > 6")), 0);
	{
		const ibSourceMetaDataScope application(cfg.get());
		EXPECT_THROW(Executed(wxT("SELECT S.Number AS N FROM Document.Sale AS S HAVING SUM(S.Number) > 6")), ibCoreException);
	}

	const ibString joined = wxT("SELECT A.Ref AS R, SUM(B.Number) AS Q FROM Document.Sale AS A "
		"LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref GROUP BY A.Ref HAVING ");
	EXPECT_EQ(RowsOf(joined + wxT("SUM(B.Number) > 1")), 2);
	EXPECT_EQ(RowsOf(joined + wxT("SUM(A.Number) + SUM(B.Number) > 2")), 2);
	EXPECT_EQ(RowsOf(joined + wxT("SUM(A.Number) = 1 OR SUM(B.Number) = 3")), 2);
	EXPECT_EQ(RowsOf(joined + wxT("SUM(ISNULL(B.Number, 0)) > 1")), 2);
}

// TOTALS add up the groups the HAVING keeps: 1 + 1 is not over 2, so the grand total is the second and third sale's.
TEST_F(QueryRunFix, TotalsAddUpTheGroupsAHavingKeeps) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> overall = Walked(Executed(wxT(
		"SELECT S.Ref AS R, SUM(S.Number) AS Q FROM Document.Sale AS S GROUP BY S.Ref "
		"HAVING SUM(S.Number) + COUNT(*) > 2 TOTALS SUM(Q) BY OVERALL")), { wxT("Q") },
		ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroups));
	ASSERT_FALSE(overall.empty()) << "the grand total heads the walk";
	EXPECT_EQ(overall.front().at(wxT("Q")).GetInteger(), 5);
}

// A field after CAST(… AS Document.Sale) is the document's, though the other source of the join has a field of that
// name; a bare name in the same query stays ambiguous (#734).
TEST_F(QueryRunFix, AFieldAfterACastIsTheCastTypesOwn) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(wxT(
		"SELECT A.Number AS N, CAST(B.Ref AS Document.Sale).Number AS M "
		"FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref")), { wxT("N"), wxT("M") });
	ASSERT_EQ(read.size(), 3u);
	for (const std::map<ibString, ibValue>& row : read)
		EXPECT_EQ(row.at(wxT("M")).GetInteger(), row.at(wxT("N")).GetInteger());
	EXPECT_THROW(Executed(wxT("SELECT Number FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref")),
		ibCoreException);
}

// Over a LEFT JOIN, a CASE whose WHEN compares a scalar call - ISNULL(B.Number, 0) = 2 - is computed over the rows the
// join makes, as one over a single source is; grouped by the same CASE too (#750: "name the fields", and they were).
TEST_F(QueryRunFix, ACaseComparingAScalarCallOverAJoinIsAnswered) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(wxT(
		"SELECT A.Number AS N, CASE WHEN ISNULL(B.Number, 0) = 2 THEN 0 ELSE B.Number END AS M "
		"FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref")), { wxT("N"), wxT("M") });
	ASSERT_EQ(read.size(), 3u);
	for (const std::map<ibString, ibValue>& row : read) {
		const int number = row.at(wxT("N")).GetInteger();
		EXPECT_EQ(row.at(wxT("M")).GetInteger(), number == 2 ? 0 : number) << number;
	}

	std::map<int, int> sums;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT(
		"SELECT CASE WHEN ISNULL(B.Number, 0) = 2 THEN 0 ELSE B.Number END AS M, SUM(A.Number) AS Q "
		"FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref "
		"GROUP BY CASE WHEN ISNULL(B.Number, 0) = 2 THEN 0 ELSE B.Number END")), { wxT("M"), wxT("Q") }))
		sums[row.at(wxT("M")).GetInteger()] = row.at(wxT("Q")).GetInteger();
	EXPECT_EQ(sums, (std::map<int, int>{ { 0, 2 }, { 1, 1 }, { 3, 3 } }));
}

// …AND SO IS A FOLD OF A CASE THAT COMPARES TWO FIELDS OF THE JOIN: MAX(CASE WHEN B.Number = A.Number THEN …) was told to
// name the fields it named.
TEST_F(QueryRunFix, AFoldOfACaseComparingFieldsOfAJoinIsAnswered) {
	const ibSourceMetaDataScope application(cfg.get());
	std::map<int, std::pair<int, int>> read;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT(
		"SELECT A.Number AS N, MAX(CASE WHEN B.Number = A.Number THEN B.Number ELSE 0 END) AS Own, "
		"SUM(CASE WHEN B.Number > A.Number THEN 1 ELSE 0 END) AS Above "
		"FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON B.Number >= A.Number GROUP BY A.Number")),
		{ wxT("N"), wxT("Own"), wxT("Above") }))
		read[row.at(wxT("N")).GetInteger()] = { row.at(wxT("Own")).GetInteger(), row.at(wxT("Above")).GetInteger() };
	EXPECT_EQ(read, (std::map<int, std::pair<int, int>>{ { 1, { 1, 2 } }, { 2, { 2, 1 } }, { 3, { 3, 0 } } }));
}

// A CASE whose arms answer with values of different types - a placeholder string where a reference is missing - holds
// each as it is: the string reads as the string, the reference as the reference, over one source and over a LEFT JOIN,
// selected and grouped by (#750, checked live: the reference came back as the bytes of its key).
TEST_F(QueryRunFix, ACaseOfAStringAndAReferenceReadsEach) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibString& text : {
		ibString(wxT("SELECT S.Number AS N, S.Ref AS R, CASE WHEN S.Number = 2 THEN \"two\" ELSE S.Ref END AS C "
			"FROM Document.Sale AS S")),
		ibString(wxT("SELECT A.Number AS N, A.Ref AS R, CASE WHEN ISNULL(B.Number, 0) = 2 THEN \"two\" ELSE B.Ref END AS C "
			"FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref")) }) {
		const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(text), { wxT("N"), wxT("R"), wxT("C") });
		ASSERT_EQ(read.size(), 3u) << text;
		for (const std::map<ibString, ibValue>& row : read) {
			const int number = row.at(wxT("N")).GetInteger();
			if (number == 2)
				EXPECT_EQ(row.at(wxT("C")).GetString(), ibString(wxT("two"))) << text;
			else
				EXPECT_TRUE(row.at(wxT("C")).CompareValueEQ(row.at(wxT("R")))) << number << ": " << text;
		}
	}

	int strings = 0, references = 0, referenced = 0;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT(
		"SELECT CASE WHEN S.Number = 2 THEN \"two\" ELSE S.Ref END AS C, SUM(S.Number) AS Q FROM Document.Sale AS S "
		"GROUP BY CASE WHEN S.Number = 2 THEN \"two\" ELSE S.Ref END")), { wxT("C"), wxT("Q") })) {
		const ibValue& c = row.at(wxT("C"));
		if (c.GetType() == ibValueTypes::TYPE_STRING) {
			EXPECT_EQ(c.GetString(), ibString(wxT("two")));
			EXPECT_EQ(row.at(wxT("Q")).GetInteger(), 2);
			++strings;
		}
		else if (IsReference(c.GetClassType())) {
			referenced += row.at(wxT("Q")).GetInteger();
			++references;
		}
	}
	EXPECT_EQ(strings, 1);
	EXPECT_EQ(references, 2);
	EXPECT_EQ(referenced, 4);   // the sales numbered 1 and 3, a group each
}

// ⭐ A CASE AMONG A CASE'S ARMS ANSWERS WITH ITS OWN - ISNULL of a CASE, of an ISNULL. Taken for one scalar, the outer one
// compared a reference's key with a number: `=` and `<>` both dropped every row with nothing said, and selected, the
// reference came back as nothing. ISNULL of a computed value was refused as "not a field", in a selection too (#1007: a
// balance by a kind of analytics, whose dimension is a CASE over the slots).
TEST_F(QueryRunFix, ACaseInsideACaseAnswersWithTheReference) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString from  = wxT(" FROM Document.Sale AS S");
	const ibString empty = wxT("VALUE(Document.Sale.EmptyRef)");
	const ibString some  = wxT("CASE WHEN S.Number <> 2 THEN S.Ref END");   // nothing for the sale numbered 2
	for (const ibString& computed : {
		wxT("CASE WHEN S.Number = 2 THEN ") + empty + wxT(" ELSE (") + some + wxT(") END"),
		wxT("ISNULL(") + some + wxT(", ") + empty + wxT(")"),
		wxT("ISNULL(ISNULL(") + some + wxT(", CASE WHEN S.Number = 5 THEN S.Ref END), ") + empty + wxT(")") }) {
		SCOPED_TRACE(computed.ToStdString());
		EXPECT_EQ(RowsOf(wxT("SELECT S.Number AS N") + from + wxT(" WHERE ") + computed + wxT(" = ") + empty), 1);
		EXPECT_EQ(RowsOf(wxT("SELECT S.Number AS N") + from + wxT(" WHERE ") + computed + wxT(" <> ") + empty), 2);
		EXPECT_EQ(RowsOf(wxT("SELECT V.N AS N FROM (SELECT S.Number AS N, ") + computed + wxT(" AS C") + from
			+ wxT(") AS V WHERE V.C = ") + empty), 1);
		EXPECT_EQ(RowsOf(wxT("SELECT ") + computed + wxT(" AS C, SUM(S.Number) AS Q") + from + wxT(" GROUP BY ") + computed), 3);

		const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(
			wxT("SELECT S.Number AS N, S.Ref AS R, ") + computed + wxT(" AS C") + from), { wxT("N"), wxT("R"), wxT("C") });
		ASSERT_EQ(read.size(), 3u);
		for (const std::map<ibString, ibValue>& row : read) {
			if (row.at(wxT("N")).GetInteger() == 2)
				EXPECT_TRUE(row.at(wxT("C")).IsEmpty());
			else
				EXPECT_TRUE(row.at(wxT("C")).CompareValueEQ(row.at(wxT("R"))));
		}
	}

	// A CASE with no ELSE is NULL where it says nothing, whatever it is of - not that type's empty.
	for (const ibString& of : { ibString(wxT("S.Ref")), ibString(wxT("S.Number")), ibString(wxT("S.Date")), ibString(wxT("7")) }) {
		SCOPED_TRACE(of.ToStdString());
		const ibString rows = wxT("(SELECT S.Number AS N, CASE WHEN S.Number <> 2 THEN ") + of + wxT(" END AS X") + from + wxT(") AS V");
		EXPECT_EQ(RowsOf(wxT("SELECT V.N AS N FROM ") + rows + wxT(" WHERE V.X IS NULL")), 1);
		for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT("SELECT V.N AS N, V.X AS X FROM ") + rows), { wxT("N"), wxT("X") }))
			EXPECT_EQ(row.at(wxT("X")).IsNull(), row.at(wxT("N")).GetInteger() == 2);
	}

	// Asked whether it is there, where the query names no field to be read one level down.
	EXPECT_EQ(RowsOf(wxT("SELECT *") + from + wxT(" WHERE (") + some + wxT(") IS NULL")), 1);
	EXPECT_EQ(RowsOf(wxT("SELECT *") + from + wxT(" WHERE (") + some + wxT(") IS NOT NULL")), 2);

	// …and of numbers, over one source and over a join.
	for (const ibString& text : {
		ibString(wxT("SELECT S.Number AS N, ISNULL(ISNULL(CASE WHEN S.Number = 1 THEN S.Number END, "
			"CASE WHEN S.Number = 2 THEN 20 END), 0) AS X FROM Document.Sale AS S")),
		ibString(wxT("SELECT A.Number AS N, ISNULL(ISNULL(B.Number, CASE WHEN A.Number = 2 THEN 20 END), 0) AS X "
			"FROM Document.Sale AS A LEFT JOIN (SELECT S.Ref AS Ref, S.Number AS Number FROM Document.Sale AS S "
			"WHERE S.Number = 1) AS B ON A.Ref = B.Ref")) }) {
		SCOPED_TRACE(text.ToStdString());
		std::map<int, int> said;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(text), { wxT("N"), wxT("X") }))
			said[row.at(wxT("N")).GetInteger()] = row.at(wxT("X")).GetInteger();
		EXPECT_EQ(said, (std::map<int, int>{ { 1, 1 }, { 2, 20 }, { 3, 0 } }));
	}
}

// A CASE THAT NO ENGINE IS ASKED FOR - one of its arms brings a constant to a type - is worked out over the row that came
// back, and the row holds what its conditions ask of, not only what its arms read. The condition was asked of an empty
// cell, so every row took the ELSE, with nothing said (#1030).
TEST_F(QueryRunFix, ACasesConditionIsAskedOfItsFieldWhateverTheArmsAre) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> rows = Walked(Executed(wxT(
		"SELECT S.Number AS N, CASE WHEN S.Number = 2 THEN 1 ELSE 5 END AS Plain, "
		"CASE WHEN S.Number = 2 THEN 1 ELSE CAST(5 AS Number) END AS ElseCast, "
		"CASE WHEN S.Number = 2 THEN CAST(5 AS Number) ELSE 1 END AS ThenCast, "
		"CASE WHEN S.Number > 1 AND S.Posted THEN \"x\" ELSE CAST(\"y\" AS String(20)) END AS TextCast "
		"FROM Document.Sale AS S ORDER BY N")),
		{ wxT("N"), wxT("Plain"), wxT("ElseCast"), wxT("ThenCast"), wxT("TextCast") });
	ASSERT_EQ(rows.size(), 3u);
	for (const std::map<ibString, ibValue>& row : rows) {
		const int number = row.at(wxT("N")).GetInteger();
		EXPECT_EQ(row.at(wxT("Plain")).GetInteger(), number == 2 ? 1 : 5) << number;
		EXPECT_EQ(row.at(wxT("ElseCast")).GetInteger(), number == 2 ? 1 : 5) << number;
		EXPECT_EQ(row.at(wxT("ThenCast")).GetInteger(), number == 2 ? 5 : 1) << number;
		EXPECT_EQ(row.at(wxT("TextCast")).GetString(), ibString(number > 1 ? wxT("x") : wxT("y"))) << number;
	}
	// …over a join, where the read brings only what it is told of.
	const std::vector<std::map<ibString, ibValue>> joined = Walked(Executed(wxT(
		"SELECT A.Number AS N, CASE WHEN B.Number = 2 THEN 1 ELSE CAST(5 AS Number) END AS X "
		"FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON A.Ref = B.Ref ORDER BY N")), { wxT("N"), wxT("X") });
	ASSERT_EQ(joined.size(), 3u);
	for (const std::map<ibString, ibValue>& row : joined)
		EXPECT_EQ(row.at(wxT("X")).GetInteger(), row.at(wxT("N")).GetInteger() == 2 ? 1 : 5);
}

// Unload() gives what Select() gives. A column typed by the class of a constant alone is a String(10) and a Number(10, 0):
// a text was cut to ten characters, 1.75 read as 2 and 12345678901234 as -9999999999, with nothing said (#1031).
TEST_F(QueryRunFix, AColumnOfAConstantHoldsItWhole) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString text(wxT("abcdefghijklmnop"));
	const auto same = [&](const ibString& query, const std::map<ibString, ibValue>& parameters = {}) {
		const std::vector<std::map<ibString, ibValue>> walked = Walked(Executed(query, parameters), { wxT("A") });
		const ibValuePtr<ibValueModelTable> table = Unloaded(Executed(query, parameters));
		ASSERT_FALSE(walked.empty()) << query;
		ASSERT_TRUE(table != nullptr) << query;
		const std::shared_ptr<ibValueIteratorState> walk = ibValue(table).CreateIterator();
		ibValue row, cell;
		for (const std::map<ibString, ibValue>& expected : walked) {
			ASSERT_TRUE(walk->MoveNext(row)) << query;
			row.GetPropVal(row.FindProp(wxT("A")), cell);
			EXPECT_TRUE(cell.CompareValueEQ(expected.at(wxT("A")))) << query << ": " << cell.GetString() << " for " << expected.at(wxT("A")).GetString();
		}
	};
	same(wxT("SELECT \"abcdefghijklmnop\" AS A FROM Document.Sale AS S"));
	same(wxT("SELECT CASE WHEN S.Number = 2 THEN \"abcdefghijklmnop\" ELSE \"x\" END AS A FROM Document.Sale AS S ORDER BY S.Number"));
	same(wxT("SELECT \"abcdefgh\" + \"ijklmnop\" AS A FROM Document.Sale AS S"));
	same(wxT("SELECT SUBSTRING(\"abcdefghijklmnop\", 1, 14) AS A FROM Document.Sale AS S"));
	same(wxT("SELECT PRESENTATION(S.Ref) + \" in all its words\" AS A FROM Document.Sale AS S ORDER BY S.Number"));
	same(wxT("SELECT PRESENTATION(S.Ref) AS A FROM Document.Sale AS S ORDER BY S.Number"));
	same(wxT("SELECT &P AS A FROM Document.Sale AS S"), { { wxT("P"), ibValue(text) } });
	same(wxT("SELECT N.A AS A FROM (SELECT \"abcdefghijklmnop\" AS A FROM Document.Sale AS S) AS N"));
	same(wxT("SELECT \"abc\" AS A FROM Document.Sale AS S UNION ALL SELECT \"abcdefghijklmnop\" FROM Document.Sale AS S ORDER BY A"));
	same(wxT("SELECT \"abcdefghijklmnop\" AS A INTO Kept FROM Document.Sale AS S; SELECT K.A AS A FROM Kept AS K"));
	same(wxT("SELECT 1.75 AS A FROM Document.Sale AS S"));
	same(wxT("SELECT 12345678901234 AS A FROM Document.Sale AS S"));
	for (const wxChar* number : { wxT("0.123456789"), wxT("12345678901234") })
		EXPECT_EQ(Walked(Executed(wxT("SELECT ") + ibString(number) + wxT(" AS A FROM Document.Sale AS S")), { wxT("A") }).front().at(wxT("A")).GetNumber()
			.Compare(ibNumber(ibString(number))), 0) << ibString(number);
	same(wxT("SELECT &P AS A FROM Document.Sale AS S"), { { wxT("P"), ibValue(ibNumber(11) / ibNumber(4)) } });

	const std::vector<std::map<ibString, ibValue>> kept = UnloadedRows(
		wxT("SELECT \"abcdefghijklmnop\" AS A INTO Kept FROM Document.Sale AS S; SELECT K.A AS A FROM Kept AS K"), { wxT("A") });
	ASSERT_EQ(kept.size(), 3u);
	EXPECT_EQ(kept.front().at(wxT("A")).GetString(), text) << "a temporary table keeps it whole as well";
}

// …AND ONE LEVEL DOWN: a nested query publishes an ISNULL or a CASE of references as the reference it answers with - read,
// walked through, grouped by and ordered by from outside. It was declared as one field: the bytes of the key, or nothing,
// with nothing said (2026-12-26, a list over a query of its own).
TEST_F(QueryRunFix, AnIsNullOfReferencesIsReadOneLevelDown) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibString& nested : {
		ibString(wxT("(SELECT S.Number AS N, S.Ref AS R, ISNULL(S.Ref, S.Ref) AS C FROM Document.Sale AS S)")),
		ibString(wxT("(SELECT S.Number AS N, S.Ref AS R, CASE WHEN S.Number = 2 THEN S.Ref ELSE S.Ref END AS C FROM Document.Sale AS S)")),
		ibString(wxT("(SELECT A.Number AS N, A.Ref AS R, ISNULL(B.Ref, A.Ref) AS C "
			"FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Ref = B.Ref)")) }) {
		SCOPED_TRACE(nested.ToStdString());
		const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(
			wxT("SELECT V.N AS N, V.R AS R, V.C AS C, V.C.Number AS W FROM ") + nested + wxT(" AS V ORDER BY V.C")),
			{ wxT("N"), wxT("R"), wxT("C"), wxT("W") });
		ASSERT_EQ(read.size(), 3u);
		for (const std::map<ibString, ibValue>& row : read) {
			EXPECT_TRUE(IsReference(row.at(wxT("C")).GetClassType()));
			EXPECT_TRUE(row.at(wxT("C")).CompareValueEQ(row.at(wxT("R"))));
			EXPECT_EQ(row.at(wxT("W")).GetInteger(), row.at(wxT("N")).GetInteger());
		}

		const std::vector<std::map<ibString, ibValue>> grouped = Walked(Executed(
			wxT("SELECT V.C AS C, SUM(V.N) AS Q FROM ") + nested + wxT(" AS V GROUP BY V.C")), { wxT("C"), wxT("Q") });
		ASSERT_EQ(grouped.size(), 3u);
		for (const std::map<ibString, ibValue>& row : grouped)
			EXPECT_TRUE(IsReference(row.at(wxT("C")).GetClassType()));
	}

	// A placeholder beside the reference: each is read as it is.
	int strings = 0, references = 0;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT(
		"SELECT V.C AS C FROM (SELECT CASE WHEN S.Number = 2 THEN \"two\" ELSE S.Ref END AS C FROM Document.Sale AS S) AS V")),
		{ wxT("C") }))
		++(IsReference(row.at(wxT("C")).GetClassType()) ? references : strings);
	EXPECT_EQ(strings, 1);
	EXPECT_EQ(references, 2);
}

// ⭐ A BAD CELL IS EMPTY, A MISSING COLUMN IS REFUSED BY NAME. A date tagged as a reference is one cell's fault: it reads as
// no date, and the cells beside it and the rows after it as they are. A date the statement did not select is the
// statement's: it read as no date on every row, and an expanded balance stood at zero with nothing said (2026-12-26).
TEST_F(QueryRunFix, ABadCellIsEmptyAndAMissingColumnIsRefusedByName) {
	const auto when = sale->GetDocumentDate()->GetQueryColumn();
	const auto number = sale->GetDocumentNumber()->GetQueryColumn();
	const ibString table = sale->GetQueryable()->GetQueryTableName();
	db->RunQuery(wxT("%s"), wxT("UPDATE ") + table
		+ wxT(" SET ") + when->GetPhysicalName() + ibFieldSuffix(ibColumnRole::Discriminator) + ibString::Format(wxT(" = %d"), static_cast<int>(ibFieldTypes_Reference))
		+ wxT(" WHERE ") + number->GetPhysicalName() + ibFieldSuffix(ibColumnRole::Number) + wxT(" = 2"));

	const auto fieldsOf = [](const ibBackendQueryColumn& column, std::vector<ibQueryProjItem>& items) {
		for (const ibString& field : ColumnFieldNames(column))
			items.push_back({ ibCol(field), field });
	};
	std::vector<ibQueryProjItem> both, numberAlone;
	fieldsOf(*when, both);
	fieldsOf(*number, both);
	fieldsOf(*number, numberAlone);

	ibDatabaseQueryBuilder read;
	ibQueryResult rows = read.ExecuteIR(ibQueryIR(ibProject(ibScan(table), std::move(both))));
	int count = 0;
	while (rows.Next()) {
		ibValue at, no;
		when->ReadValue(when->GetPhysicalName(), cfg.get(), at, rows);
		number->ReadValue(number->GetPhysicalName(), cfg.get(), no, rows);
		EXPECT_EQ(at.IsEmpty(), no.GetInteger() == 2) << no.GetInteger();
		if (no.GetInteger() != 2)
			EXPECT_TRUE(at.GetDate() == ibDateTime(2025, 7, no.GetInteger(), 10, 0, 0)) << no.GetInteger();
		++count;
	}
	EXPECT_EQ(count, 3);

	ibDatabaseQueryBuilder narrow;
	ibQueryResult numbers = narrow.ExecuteIR(ibQueryIR(ibProject(ibScan(table), std::move(numberAlone))));
	ASSERT_TRUE(numbers.Next());
	ibValue at;
	try {
		when->ReadValue(when->GetPhysicalName(), cfg.get(), at, numbers);
		FAIL() << "a column nobody selected was read";
	}
	catch (const ibCoreException& err) {
		EXPECT_NE(err.GetErrorDescription().Find(when->GetName()), ibNOT_FOUND) << err.GetErrorDescription().ToStdString();
	}
}

// A walk inside a CASE branch on the joined side of a LEFT JOIN is read through the rows one level down, and the select
// that carries it publishes it under the name it is read by (#742: "Column unknown Q_SUB0.OUT_…"); a joined nested query
// the same.
TEST_F(QueryRunFix, AWalkInACaseOnTheJoinedSideIsRead) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibString& joined : { ibString(wxT("Document.Sale")), ibString(wxT("(SELECT S.Ref AS Ref FROM Document.Sale AS S)")) }) {
		const std::vector<std::map<ibString, ibValue>> read = Walked(Executed(
			wxT("SELECT A.Number AS N, CASE WHEN TRUE THEN B.Ref.Number ELSE 0 END AS M FROM Document.Sale AS A LEFT JOIN ")
			+ joined + wxT(" AS B ON A.Ref = B.Ref")), { wxT("N"), wxT("M") });
		ASSERT_EQ(read.size(), 3u) << joined;
		for (const std::map<ibString, ibValue>& row : read)
			EXPECT_EQ(row.at(wxT("M")).GetInteger(), row.at(wxT("N")).GetInteger()) << joined;
	}
}

// A grouped query keyed by an expression through a walk reads its rows one level down; a sort that walks on from another
// key - `ORDER BY S.Ref.Number` from the key S.Ref - walks on from that key there too, with TOTALS as well (#741: "ORDER BY
// 'q_rows.q_carried2' needs that path among the GROUP BY keys").
TEST_F(QueryRunFix, ASortWalkingOnFromAKeyBesideAKeyComputedThroughAWalk) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString grouped = wxT(
		"SELECT BEGINOFPERIOD(S.Ref.Date, Day) AS D, S.Ref AS R, SUM(S.Number) AS Q FROM Document.Sale AS S "
		"GROUP BY BEGINOFPERIOD(S.Ref.Date, Day), S.Ref ORDER BY S.Ref.Number DESC");
	std::vector<int> order;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(grouped), { wxT("Q") }))
		order.push_back(row.at(wxT("Q")).GetInteger());
	EXPECT_EQ(order, (std::vector<int>{ 3, 2, 1 }));

	std::set<int> headed;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(grouped + wxT(" TOTALS SUM(Q) BY R")), { wxT("Q") },
	         ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroups)))
		headed.insert(row.at(wxT("Q")).GetInteger());
	EXPECT_EQ(headed, (std::set<int>{ 1, 2, 3 }));
}

// A CASE's condition takes a value computed where it stands on the left of IN, LIKE and BETWEEN as it does on the left of a
// comparison - over one table, over a join, over a walk and beside a grouping ("'SUBSTRING(…)' is not a field, and this
// condition reads one").
TEST_F(QueryRunFix, ACaseAsksInLikeAndBetweenOfAComputedValue) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto marked = [&](const ibString& condition, const ibString& from, const ibString& tail = ibString()) {
		std::set<int> out;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT("SELECT S.Number AS N, CASE WHEN ") + condition
		         + wxT(" THEN 1 ELSE 0 END AS M FROM ") + from + tail), { wxT("N"), wxT("M") }))
			if (row.at(wxT("M")).GetInteger() == 1)
				out.insert(row.at(wxT("N")).GetInteger());
		return out;
	};
	const ibString one    = wxT("Document.Sale AS S");
	const ibString joined = wxT("Document.Sale AS S LEFT JOIN Document.Sale AS B ON S.Ref = B.Ref");
	const std::set<int> last = { 2, 3 };
	for (const ibString& from : { one, joined }) {
		EXPECT_EQ(marked(wxT("S.Number + 1 IN (3, 4)"), from), last) << from;
		EXPECT_EQ(marked(wxT("S.Number + 1 NOT IN (2)"), from), last) << from;
		EXPECT_EQ(marked(wxT("S.Number + 1 BETWEEN 3 AND 9"), from), last) << from;
		EXPECT_EQ(marked(wxT("CASE WHEN S.Number > 1 THEN \"big\" ELSE \"small\" END LIKE \"b%\""), from), last) << from;
	}
	EXPECT_EQ(marked(wxT("S.Ref.Number + 1 IN (3, 4)"), one), last) << "through a walk";
	EXPECT_EQ(marked(wxT("S.Number + 1 IN (3, 4)"), one, wxT(" GROUP BY S.Number")), last) << "grouped";
	EXPECT_EQ(marked(wxT("S.Number + 1 IN (SELECT B.Number FROM Document.Sale AS B)"), one), (std::set<int>{ 1, 2 })) << "a select's values";
}

// A key covers what it walks into, inside an expression as well as standing alone: a CASE, a function and a HAVING read
// `S.Ref.Number` under `GROUP BY S.Ref`, and the groups stay the ones the key makes ("'q_carried0' is neither grouped nor
// aggregated").
TEST_F(QueryRunFix, AnExpressionWalksOnFromTheKeyItIsGroupedBy) {
	const ibSourceMetaDataScope application(cfg.get());
	std::map<int, ibString> sizes;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT(
	         "SELECT S.Ref AS R, S.Ref.Number AS N, CASE WHEN S.Ref.Number > 1 THEN \"big\" ELSE \"small\" END AS K, SUM(S.Number) AS Q "
	         "FROM Document.Sale AS S GROUP BY S.Ref")), { wxT("N"), wxT("K"), wxT("Q") })) {
		EXPECT_EQ(row.at(wxT("Q")).GetInteger(), row.at(wxT("N")).GetInteger());
		sizes[row.at(wxT("N")).GetInteger()] = row.at(wxT("K")).GetString();
	}
	EXPECT_EQ(sizes, (std::map<int, ibString>{ { 1, wxT("small") }, { 2, wxT("big") }, { 3, wxT("big") } }));

	const std::vector<std::map<ibString, ibValue>> days = Walked(Executed(wxT(
		"SELECT S.Ref AS R, BEGINOFPERIOD(S.Ref.Date, Day) AS D, COUNT(*) AS Q FROM Document.Sale AS S GROUP BY S.Ref "
		"HAVING CASE WHEN S.Ref.Number > 1 THEN 1 ELSE 0 END = 1 AND COUNT(*) = 1")), { wxT("Q") });
	EXPECT_EQ(days.size(), 2u);
}

// A union whose first branch leaves a column NULL - `NULL AS R`, "this branch has none" - is typed by the branch that
// fills it: grouped by that column, each reference is a group of its own beside the empty one, as a report's grouping
// over the same union is (#738: one empty group summing every row).
TEST_F(QueryRunFix, AUnionColumnTheFirstBranchLeavesNullIsTypedByTheOneThatFillsIt) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString unioned = wxT(
		"(SELECT S.Number AS N, NULL AS R FROM Document.Sale AS S WHERE S.Number = 1 "
		"UNION ALL SELECT S.Number, S.Ref FROM Document.Sale AS S WHERE S.Number > 1) AS U");
	std::set<int> sums;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(
	         wxT("SELECT U.R AS R, SUM(U.N) AS N FROM ") + unioned + wxT(" GROUP BY U.R")), { wxT("R"), wxT("N") })) {
		const int sum = row.at(wxT("N")).GetInteger();
		sums.insert(sum);
		if (sum > 1)
			EXPECT_FALSE(row.at(wxT("R")).IsEmpty()) << "the reference of the sale numbered " << sum;
	}
	EXPECT_EQ(sums, (std::set<int>{ 1, 2, 3 })) << "one group per reference, and the empty one";

	std::set<int> headed;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(
	         wxT("SELECT U.R AS R, U.N AS N FROM ") + unioned + wxT(" TOTALS SUM(N) BY R")), { wxT("N") },
	         ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroups)))
		headed.insert(row.at(wxT("N")).GetInteger());
	EXPECT_EQ(headed, (std::set<int>{ 1, 2, 3 }));
}

// A composition over several data sets: a package names its selections with ONTO and relates them in a LINK section, and
// the composer reads what the link produces - each sale beside the large one it meets, none where it meets none. A set
// may fold its rows and read a temporary table an INTO statement prepared, as the documentation's example does (#735:
// rendered and parsed in QueryComposerPackage, read here).
TEST_F(QueryRunFix, AComposerReadsTheDataSetsALinkRelates) {
	const ibSourceMetaDataScope application(cfg.get());
	ibDataDBComposer composer;
	composer.SetMetaData(cfg.get());
	composer.FromText(wxT(
		"SELECT S.Ref AS Ref, S.Number AS Number INTO Picked FROM Document.Sale AS S WHERE S.Number > 1\n;\n"
		"SELECT S.Ref AS Ref, S.Number AS N ONTO Sales FROM Document.Sale AS S\n;\n"
		"SELECT P.Ref AS Ref, SUM(P.Number) AS M ONTO Large FROM Picked AS P GROUP BY P.Ref\n;\n"
		"LINK Sales LEFT JOIN Large ON Sales.Ref = Large.Ref"));
	composer.Select(wxT("Sales.N")).Select(wxT("Large.M"));

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	bool hasTotals = false;
	ibDataQueryResult rows = ibMakeEmptyQueryResult(nullptr);
	ASSERT_NO_THROW(rows = composer.Execute(schema, hasTotals)) << composer.RenderText();
	const auto read = [&](const wxChar* name) {
		for (const ibQueryLowering::ibQueryOutputColumn& oc : schema)
			if (oc.m_name.EndsWith(name))
				return oc.m_byAlias ? rows.GetColumn(oc.m_alias) : rows.GetValue(oc.m_col);
		ADD_FAILURE() << "no output " << ibString(name) << " in " << composer.RenderText();
		return ibValue();
	};
	std::map<int, ibValue> large;
	while (rows.Next())
		large[read(wxT("N")).GetInteger()] = read(wxT("M"));
	ASSERT_EQ(large.size(), 3u) << composer.RenderText();
	EXPECT_TRUE(large[1].IsEmpty()) << "the sale numbered 1 meets no large one";
	EXPECT_EQ(large[2].GetInteger(), 2);
	EXPECT_EQ(large[3].GetInteger(), 3);
}

// TOTALS BY one key, unloaded by groups: a two-level tree. A heading row per value of the key carries the key and the
// sum of what stands under it; the records are the rows under their heading, each with its own values, and nothing under
// them. 1 is small, 2 and 3 are big (#697).
TEST_F(QueryRunFix, TotalsByOneKeyUnloadByGroupsAsATwoLevelTree) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibValue tree = UnloadedBy(Executed(wxT(
		"SELECT CASE WHEN S.Number > 1 THEN \"big\" ELSE \"small\" END AS K, S.Number AS Q FROM Document.Sale AS S "
		"ORDER BY Q TOTALS SUM(Q) BY K")), ibSelectKind::ibSelectKind_ByGroups);
	ASSERT_TRUE(ibValuePtr<ibValueModelTree>(tree) != nullptr) << "a grouped unload is a value tree";

	std::map<ibString, ibValue> heading;
	for (const ibValue& row : RowsUnder(tree)) {
		EXPECT_EQ(LevelOf(row), 0);
		heading[Field(row, wxT("K")).GetString()] = row;
	}
	ASSERT_EQ(heading.size(), 2u) << "one heading per value of the key";
	ASSERT_EQ(RowsUnder(tree).size(), 2u);
	EXPECT_EQ(Field(heading[wxT("big")], wxT("Q")).GetInteger(), 5) << "the heading carries the sum under it";
	EXPECT_EQ(Field(heading[wxT("small")], wxT("Q")).GetInteger(), 1);

	const std::vector<ibValue> big = RowsUnder(heading[wxT("big")]);
	ASSERT_EQ(big.size(), 2u) << "the records stand under their heading";
	EXPECT_EQ(Field(big[0], wxT("Q")).GetInteger(), 2);
	EXPECT_EQ(Field(big[1], wxT("Q")).GetInteger(), 3);
	for (const ibValue& record : big) {
		EXPECT_EQ(LevelOf(record), 1);
		EXPECT_EQ(Field(record, wxT("K")).GetString(), ibString(wxT("big")));
		EXPECT_EQ(Field(Field(record, wxT("Parent")), wxT("K")).GetString(), ibString(wxT("big")));
		EXPECT_TRUE(RowsUnder(record).empty()) << "a record is a leaf";
	}
	// `little`, not `small`: Windows' rpcndr.h defines small as char.
	const std::vector<ibValue> little = RowsUnder(heading[wxT("small")]);
	ASSERT_EQ(little.size(), 1u);
	EXPECT_EQ(Field(little[0], wxT("Q")).GetInteger(), 1);
}

// BY OVERALL first: the grand total is the one top row, and the headings of the key stand under it.
TEST_F(QueryRunFix, TotalsByOverallUnloadUnderOneTopRow) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibValue tree = UnloadedBy(Executed(wxT(
		"SELECT CASE WHEN S.Number > 1 THEN \"big\" ELSE \"small\" END AS K, S.Number AS Q FROM Document.Sale AS S "
		"TOTALS SUM(Q) BY OVERALL, K")), ibSelectKind::ibSelectKind_ByGroups);
	const std::vector<ibValue> top = RowsUnder(tree);
	ASSERT_EQ(top.size(), 1u) << "the grand total is the top row";
	EXPECT_EQ(Field(top[0], wxT("Q")).GetInteger(), 6);
	const std::vector<ibValue> headings = RowsUnder(top[0]);
	ASSERT_EQ(headings.size(), 2u);
	int records = 0;
	for (const ibValue& row : headings) {
		EXPECT_EQ(LevelOf(row), 1);
		for (const ibValue& record : RowsUnder(row)) {
			EXPECT_EQ(LevelOf(record), 2);
			++records;
		}
	}
	EXPECT_EQ(records, 3);
}

// Without TOTALS there is nothing to group by: unloaded by groups, the records stand at the top, nothing under them, each
// holding what Unload() gives it — a reference too (#842: every field of them was empty, as the walk by groups read them).
TEST_F(QueryRunFix, WithoutTotalsAGroupedUnloadIsTheRecordsAtTheTop) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString text = wxT("SELECT S.Ref AS R, S.Number AS Q FROM Document.Sale AS S ORDER BY Q");
	for (const ibSelectKind kind : { ibSelectKind::ibSelectKind_ByGroups, ibSelectKind::ibSelectKind_ByGroupsHierarchy }) {
		const ibValue tree = UnloadedBy(Executed(text), kind);
		ASSERT_TRUE(ibValuePtr<ibValueModelTree>(tree) != nullptr);
		const std::vector<ibValue> top = RowsUnder(tree);
		ASSERT_EQ(top.size(), 3u);
		for (size_t i = 0; i < top.size(); ++i) {
			EXPECT_TRUE(RowsUnder(top[i]).empty());
			EXPECT_EQ(Field(top[i], wxT("Q")).GetInteger(), static_cast<int>(i) + 1);
			ibValueReferenceDataObject* ref = nullptr;
			EXPECT_TRUE(Field(top[i], wxT("R")).ConvertToValue(ref) && ref != nullptr && !ref->IsEmpty())
				<< "the record's reference, as Unload() reads it";
		}

		// …and walked by groups, the same records with the same fields.
		const std::vector<std::map<ibString, ibValue>> walked = Walked(Executed(text), { wxT("R"), wxT("Q") },
			ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(kind));
		ASSERT_EQ(walked.size(), 3u);
		EXPECT_EQ(walked[2].at(wxT("Q")).GetInteger(), 3);
		EXPECT_FALSE(walked[0].at(wxT("R")).IsEmpty());
	}
}

// IsEmpty() LOOKS AT THE FIRST ROW AND LOSES NONE: what is read after it is every row, walked as it lies, by the levels of its
// totals or unloaded. Of a query that found nothing it is true, and it is said the same once the rows are read.
TEST_F(QueryRunFix, IsEmptyLosesNoRow) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto isEmpty = [](const ibValue& result) {
		ibValueQueryResult* rows = nullptr;
		ibValue empty;
		EXPECT_TRUE(result.ConvertToValue(rows) && rows != nullptr && rows->CallAsFunc(rows->FindMethod(wxT("IsEmpty")), empty, nullptr, 0));
		return empty.GetBoolean();
	};
	const ibString text = wxT("SELECT S.Ref AS R, S.Number AS Q FROM Document.Sale AS S");

	const ibValue walked = Executed(text + wxT(" ORDER BY Q"));
	EXPECT_FALSE(isEmpty(walked));
	EXPECT_FALSE(isEmpty(walked)) << "asked twice";
	const std::vector<std::map<ibString, ibValue>> rows = Walked(walked, { wxT("Q") });
	ASSERT_EQ(rows.size(), 3u);
	EXPECT_EQ(rows[0].at(wxT("Q")).GetInteger(), 1);
	EXPECT_FALSE(isEmpty(walked)) << "the rows are read by now";

	const ibValue unloaded = Executed(text);
	EXPECT_FALSE(isEmpty(unloaded));
	const ibValuePtr<ibValueModelTable> table = Unloaded(unloaded);
	ASSERT_TRUE(table != nullptr);
	EXPECT_EQ(table->GetRowCount(), 3);

	const ibValue grouped = Executed(text + wxT(" TOTALS COUNT(R) BY Q"));
	EXPECT_FALSE(isEmpty(grouped));
	EXPECT_EQ(RowsUnder(UnloadedBy(grouped, ibSelectKind::ibSelectKind_ByGroups)).size(), 3u);

	const ibValue none = Executed(text + wxT(" WHERE S.Number > 100"));
	EXPECT_TRUE(isEmpty(none));
	EXPECT_TRUE(Walked(none, { wxT("Q") }).empty());
}

// A table handed in as a parameter is held by the query that reads it, not by the thread: once the query and its result
// are let go, so is the table. A worker kept the last table bound under each name until it ended, and a server stopping
// let the table's references go after the application was gone, and fell (#882).
TEST_F(QueryRunFix, ATableHandedInIsLetGoWithItsQuery) {
	struct ibGoneTable : ibValueModelTable {
		explicit ibGoneTable(bool& gone) : m_gone(gone) {}
		~ibGoneTable() override { m_gone = true; }
		bool& m_gone;
	};
	const ibSourceMetaDataScope application(cfg.get());
	bool gone = false;
	{
		ibValue table(new ibGoneTable(gone));
		ibValueModelTable* const rows = table.ConvertToType<ibValueModelTable>();
		ASSERT_NE(rows, nullptr);
		ASSERT_NE(rows->GetColumnCollection()->AddColumn(wxT("N"), ibTypeDescription(), wxT("N")), nullptr);
		for (const double n : { 1.0, 2.0 }) {
			ibValue row;
			ASSERT_TRUE(table.CallAsFunc(table.FindMethod(wxT("Add")), row, nullptr, 0));
			row.SetPropVal(row.FindProp(wxT("N")), ibValue(n));
		}
		const ibValue result = Executed(wxT("SELECT T.N AS N FROM &Goods AS T"), { { wxT("Goods"), table } });
		const std::vector<std::map<ibString, ibValue>> read = Walked(result, { wxT("N") });
		ASSERT_EQ(read.size(), 2u);
		EXPECT_EQ(read[1].at(wxT("N")).GetInteger(), 2);
	}
	EXPECT_TRUE(gone) << "the table outlived its query: something past the run still holds it";
}

// ISNULL(x, 0) is a column that holds x or 0, so it keeps x's decimals: the type of the literal 0, a whole number, rounded
// a quarter to nothing and 3.4 to 3. x is a nested query's field of three decimals; read alone, with 0 and with 0.0, and
// summed, as a report sums the balances of an outer join (#833).
TEST_F(QueryRunFix, IsNullKeepsTheDecimalsOfTheValueItStandsFor) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> read = UnloadedRows(
		wxT("SELECT V.N AS N, V.Q AS Q, ISNULL(V.Q, 0) AS X, ISNULL(V.Q, 0.0) AS Y "
		    "FROM (SELECT S.Number AS N, CAST(S.Number / 4 AS Number(15, 3)) AS Q FROM Document.Sale AS S) AS V"),
		{ wxT("N"), wxT("Q"), wxT("X"), wxT("Y") });
	ASSERT_EQ(read.size(), 3u);
	for (const std::map<ibString, ibValue>& row : read) {
		const ibNumber quarter = ibNumber(row.at(wxT("N")).GetInteger()) / ibNumber(4);
		EXPECT_EQ(0, row.at(wxT("Q")).GetNumber().Compare(quarter)) << row.at(wxT("Q")).GetString().ToStdString();
		EXPECT_EQ(0, row.at(wxT("X")).GetNumber().Compare(quarter)) << row.at(wxT("X")).GetString().ToStdString();
		EXPECT_EQ(0, row.at(wxT("Y")).GetNumber().Compare(quarter)) << row.at(wxT("Y")).GetString().ToStdString();
	}

	const std::vector<std::map<ibString, ibValue>> summed = UnloadedRows(
		wxT("SELECT SUM(ISNULL(V.X, 0)) AS T FROM (SELECT CAST(S.Number / 4 AS Number(15, 3)) AS X FROM Document.Sale AS S) AS V"),
		{ wxT("T") });
	ASSERT_EQ(summed.size(), 1u);
	EXPECT_EQ(0, summed.front().at(wxT("T")).GetNumber().Compare(ibNumber(3) / ibNumber(2)))
		<< summed.front().at(wxT("T")).GetString().ToStdString();
}

// A nested query over a UNION ALL reads each branch's values whole: the first branch's 0 is a whole number and the second
// branch's quarters have decimals; the column took the first branch's scale, and the quarters were rounded (#831).
TEST_F(QueryRunFix, ANestedUnionsColumnHoldsTheDecimalsOfEveryBranch) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> summed = UnloadedRows(
		wxT("SELECT SUM(U.X) AS T FROM (SELECT 0 AS X FROM Document.Sale AS A WHERE A.Number = 1 UNION ALL "
		    "SELECT CAST(S.Number / 4 AS Number(15, 3)) FROM Document.Sale AS S) AS U"), { wxT("T") });
	ASSERT_EQ(summed.size(), 1u);
	EXPECT_EQ(0, summed.front().at(wxT("T")).GetNumber().Compare(ibNumber(3) / ibNumber(2)))
		<< summed.front().at(wxT("T")).GetString().ToStdString();
}

// …and so does every branch after it, whatever the first gives: a branch after a NULL one widens the column the NULL one
// left untyped, and a date's time is a qualifier as decimals are. The column was typed by two roads, the untyped one
// filled once and the typed one widened by decimals and lengths alone: the quarters after `NULL` and `0` were rounded,
// and a time after a day's date was cut to the day.
TEST_F(QueryRunFix, EveryBranchOfANestedUnionWidensItsColumn) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> summed = UnloadedRows(
		wxT("SELECT SUM(U.X) AS T FROM (SELECT NULL AS X FROM Document.Sale AS A WHERE A.Number = 1 UNION ALL "
		    "SELECT 0 FROM Document.Sale AS B WHERE B.Number = 1 UNION ALL "
		    "SELECT CAST(S.Number / 4 AS Number(15, 3)) FROM Document.Sale AS S) AS U"), { wxT("T") });
	ASSERT_EQ(summed.size(), 1u);
	EXPECT_EQ(0, summed.front().at(wxT("T")).GetNumber().Compare(ibNumber(3) / ibNumber(2)))
		<< summed.front().at(wxT("T")).GetString().ToStdString();

	const std::vector<std::map<ibString, ibValue>> latest = UnloadedRows(
		wxT("SELECT MAX(U.D) AS T FROM (SELECT CAST(A.Date AS Date(Date)) AS D FROM Document.Sale AS A WHERE A.Number = 1 "
		    "UNION ALL SELECT S.Date FROM Document.Sale AS S) AS U"), { wxT("T") });
	ASSERT_EQ(latest.size(), 1u);
	EXPECT_EQ(ibDateTime(2025, 7, 3, 10, 0, 0), latest.front().at(wxT("T")).GetDate())
		<< latest.front().at(wxT("T")).GetString().ToStdString();
}

// In a tree unloaded by groups a column that is neither a grouping of the row (or of a level above it) nor a total is
// NULL in a group row: the overall row holds no key, a heading row no reference of a record. A script tells a heading
// from a record by it; it read the type's empty value, an empty reference (#830). The records keep their values.
TEST_F(QueryRunFix, AGroupRowOfAnUnloadedTreeIsNullOutsideItsKeysAndTotals) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibSelectKind kind : { ibSelectKind::ibSelectKind_ByGroups, ibSelectKind::ibSelectKind_ByGroupsHierarchy }) {
		const ibValue tree = UnloadedBy(Executed(wxT(
			"SELECT CASE WHEN S.Number > 1 THEN \"big\" ELSE \"small\" END AS K, S.Ref AS R, S.Number AS Q "
			"FROM Document.Sale AS S TOTALS SUM(Q) BY OVERALL, K")), kind);
		const std::vector<ibValue> top = RowsUnder(tree);
		ASSERT_EQ(top.size(), 1u);
		EXPECT_EQ(Field(top[0], wxT("K")).GetType(), ibValueTypes::TYPE_NULL) << "the overall row holds no key";
		EXPECT_EQ(Field(top[0], wxT("R")).GetType(), ibValueTypes::TYPE_NULL);
		EXPECT_EQ(Field(top[0], wxT("Q")).GetInteger(), 6) << "…and holds the total";
		for (const ibValue& heading : RowsUnder(top[0])) {
			EXPECT_NE(Field(heading, wxT("K")).GetType(), ibValueTypes::TYPE_NULL) << "a heading holds its own key";
			EXPECT_EQ(Field(heading, wxT("R")).GetType(), ibValueTypes::TYPE_NULL) << "…and no record's reference";
			for (const ibValue& record : RowsUnder(heading)) {
				EXPECT_NE(Field(record, wxT("R")).GetType(), ibValueTypes::TYPE_NULL) << "a record keeps its values";
				EXPECT_FALSE(Field(record, wxT("R")).IsEmpty());
			}
		}
	}
}

// …BUT WHAT A KEY FIXES, ITS HEADING HOLDS: a walk from the grouping field (`S.Ref.Number` beside `S.Ref`) is the same
// in every record of the group, and a report reads a document's date and currency off the document's heading (#903).
// A level under it holds it too; the overall row, and a field that walks from no key — a record's own date — stay NULL.
// Folded by the result (three levels) and by the server's GROUP BY (one).
TEST_F(QueryRunFix, AHeadingHoldsWhatItsKeyFixes) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibSelectKind kind : { ibSelectKind::ibSelectKind_ByGroups, ibSelectKind::ibSelectKind_ByGroupsHierarchy }) {
		const ibValue tree = UnloadedBy(Executed(wxT(
			"SELECT S.Ref AS R, S.Ref.Number AS RN, CASE WHEN S.Number > 1 THEN \"big\" ELSE \"small\" END AS K, "
			"S.Date AS D, S.Number AS Q FROM Document.Sale AS S TOTALS SUM(Q) BY OVERALL, R, K")), kind);
		const std::vector<ibValue> top = RowsUnder(tree);
		ASSERT_EQ(top.size(), 1u);
		EXPECT_EQ(Field(top[0], wxT("RN")).GetType(), ibValueTypes::TYPE_NULL) << "the overall row has no key to walk from";
		const std::vector<ibValue> headings = RowsUnder(top[0]);
		ASSERT_EQ(headings.size(), 3u);
		for (const ibValue& heading : headings) {
			EXPECT_EQ(Field(heading, wxT("RN")).GetType(), ibValueTypes::TYPE_NUMBER) << "a heading holds what its key fixes";
			EXPECT_EQ(Field(heading, wxT("RN")).GetInteger(), Field(heading, wxT("Q")).GetInteger());
			EXPECT_EQ(Field(heading, wxT("D")).GetType(), ibValueTypes::TYPE_NULL) << "…and not a record's own field";
			for (const ibValue& under : RowsUnder(heading))
				EXPECT_EQ(Field(under, wxT("RN")).GetInteger(), Field(heading, wxT("RN")).GetInteger()) << "…nor loses it below";
		}
	}
	const std::vector<ibValue> byServer = RowsUnder(UnloadedBy(Executed(wxT(
		"SELECT S.Ref AS R, S.Ref.Number AS RN, S.Number AS Q FROM Document.Sale AS S TOTALS SUM(Q) BY R")),
		ibSelectKind::ibSelectKind_ByGroups));
	ASSERT_EQ(byServer.size(), 3u);
	for (const ibValue& heading : byServer)
		EXPECT_EQ(Field(heading, wxT("RN")).GetInteger(), Field(heading, wxT("Q")).GetInteger());
}

// …and a direct unload holds what the walk reads as the tree does: a record outer-joined to nothing holds NULL on the
// side it missed. It held that side's empty reference and 0, which a script could not tell from an empty field — the
// table retypes a cell on every read, and its column did not admit NULL.
TEST_F(QueryRunFix, ADirectUnloadHoldsTheNullOfAnOuterJoin) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString text = wxT("SELECT A.Number AS N, B.Ref AS R, B.Number AS M FROM Document.Sale AS A "
		"LEFT JOIN Document.Sale AS B ON A.Number = B.Number + 1 ORDER BY N");
	const std::vector<std::map<ibString, ibValue>> read = UnloadedRows(text, { wxT("N"), wxT("R"), wxT("M") });
	ASSERT_EQ(read.size(), 3u);
	EXPECT_EQ(read[0].at(wxT("R")).GetType(), ibValueTypes::TYPE_NULL) << "the first sale follows none";
	EXPECT_EQ(read[0].at(wxT("M")).GetType(), ibValueTypes::TYPE_NULL);
	for (size_t i = 1; i < read.size(); ++i) {
		EXPECT_FALSE(read[i].at(wxT("R")).IsEmpty()) << "a sale that follows one holds its reference";
		EXPECT_EQ(read[i].at(wxT("M")).GetInteger(), static_cast<int>(i));
	}
}

// …and the same join under an alias an engine refuses as a bare identifier: the second reading of a table went into SQL
// under the author's word, so `Check` here, and a Cyrillic word on Firebird, failed the statement. It is scanned under
// a word of its own now; the author's stays the statement's.
TEST_F(QueryRunFix, ATableJoinedToItselfIsReadUnderAWordAnEngineTakes) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> read = UnloadedRows(wxT("SELECT A.Number AS N, Check.Number AS M "
		"FROM Document.Sale AS A LEFT JOIN Document.Sale AS Check ON A.Number = Check.Number + 1 ORDER BY N"),
		{ wxT("N"), wxT("M") });
	ASSERT_EQ(read.size(), 3u);
	EXPECT_EQ(read[0].at(wxT("M")).GetType(), ibValueTypes::TYPE_NULL) << "the first sale follows none";
	for (size_t i = 1; i < read.size(); ++i)
		EXPECT_EQ(read[i].at(wxT("M")).GetInteger(), static_cast<int>(i));
}

// A link may walk through a reference: the source it walks from is read one level down, and the link compares what the
// walk reaches (#836). Each sale reaches its own number through its reference, so each meets itself.
TEST_F(QueryRunFix, ALinkWalksThroughAReference) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> read = UnloadedRows(wxT("SELECT A.Number AS N, Other.Number AS M "
		"FROM Document.Sale AS A LEFT JOIN Document.Sale AS Other ON A.Ref.Number = Other.Number ORDER BY N"),
		{ wxT("N"), wxT("M") });
	ASSERT_EQ(read.size(), 3u);
	for (size_t i = 0; i < read.size(); ++i) {
		EXPECT_EQ(read[i].at(wxT("N")).GetInteger(), static_cast<int>(i + 1));
		EXPECT_EQ(read[i].at(wxT("M")).GetInteger(), static_cast<int>(i + 1));
	}
}

// A reference handed in as a parameter and selected is the reference — on its own, beside a sale's fields, and as the
// fixed value of a UNION's branch; it went out to the engine cast to a number and came back empty (#905).
TEST_F(QueryRunFix, AReferenceParameterSelectedIsTheReference) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> second = Walked(Executed(wxT(
		"SELECT S.Ref AS R FROM Document.Sale AS S WHERE S.Number = 2")), { wxT("R") });
	ASSERT_EQ(second.size(), 1u);
	const ibValue given = second[0].at(wxT("R"));
	ibValueReferenceDataObject* ref = nullptr;
	ASSERT_TRUE(given.ConvertToValue(ref) && ref != nullptr && !ref->IsEmpty());

	const std::vector<std::map<ibString, ibValue>> beside = Walked(Executed(wxT(
		"SELECT &P AS X, S.Number AS N FROM Document.Sale AS S ORDER BY N"), { { wxT("P"), given } }), { wxT("X"), wxT("N") });
	ASSERT_EQ(beside.size(), 3u);
	for (const std::map<ibString, ibValue>& row : beside)
		EXPECT_TRUE(row.at(wxT("X")).CompareValueEQ(given)) << row.at(wxT("N")).GetInteger();

	const std::vector<std::map<ibString, ibValue>> branches = Walked(Executed(wxT(
		"SELECT &P AS X, S.Number AS N FROM Document.Sale AS S WHERE S.Number = 1 "
		"UNION ALL SELECT S.Ref, S.Number FROM Document.Sale AS S WHERE S.Number = 3"), { { wxT("P"), given } }),
		{ wxT("X"), wxT("N") });
	ASSERT_EQ(branches.size(), 2u);
	for (const std::map<ibString, ibValue>& row : branches) {
		const int number = row.at(wxT("N")).GetInteger();
		ibValueReferenceDataObject* read = nullptr;
		ASSERT_TRUE(row.at(wxT("X")).ConvertToValue(read) && read != nullptr && !read->IsEmpty()) << number;
		EXPECT_EQ(row.at(wxT("X")).CompareValueEQ(given), number == 1) << number;
	}
}

// MAX and MIN of a reference are the references the order by it puts last and first, and over a group of one record its
// own; folded as a figure they came back Undefined in every group (#868).
TEST_F(QueryRunFix, TheLeastAndGreatestOfAReferenceAreReferences) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto firstOf = [](const wxChar* text) {
		const std::vector<std::map<ibString, ibValue>> rows = Walked(Executed(text), { wxT("R") });
		return rows.empty() ? ibValue() : rows.front().at(wxT("R"));
	};
	const ibValue least    = firstOf(wxT("SELECT TOP 1 S.Ref AS R FROM Document.Sale AS S ORDER BY S.Ref"));
	const ibValue greatest = firstOf(wxT("SELECT TOP 1 S.Ref AS R FROM Document.Sale AS S ORDER BY S.Ref DESC"));
	ASSERT_FALSE(least.CompareValueEQ(greatest));

	const std::vector<std::map<ibString, ibValue>> folded = Walked(Executed(wxT(
		"SELECT MIN(S.Ref) AS L, MAX(S.Ref) AS G, COUNT(*) AS C FROM Document.Sale AS S")), { wxT("L"), wxT("G"), wxT("C") });
	ASSERT_EQ(folded.size(), 1u);
	EXPECT_EQ(folded[0].at(wxT("C")).GetInteger(), 3);
	EXPECT_TRUE(folded[0].at(wxT("L")).CompareValueEQ(least));
	EXPECT_TRUE(folded[0].at(wxT("G")).CompareValueEQ(greatest));

	std::map<int, ibValue> own;
	for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT("SELECT S.Number AS N, S.Ref AS R FROM Document.Sale AS S")),
	                                                     { wxT("N"), wxT("R") }))
		own[row.at(wxT("N")).GetInteger()] = row.at(wxT("R"));
	const std::vector<std::map<ibString, ibValue>> grouped = Walked(Executed(wxT(
		"SELECT S.Number AS N, MAX(S.Ref) AS R FROM Document.Sale AS S GROUP BY S.Number")), { wxT("N"), wxT("R") });
	ASSERT_EQ(grouped.size(), 3u);
	for (const std::map<ibString, ibValue>& row : grouped) {
		const int number = row.at(wxT("N")).GetInteger();
		EXPECT_TRUE(row.at(wxT("R")).CompareValueEQ(own[number])) << number;
	}

	// …over a nested query that groups, computed in memory: the walk to the order is brought into the base in memory as
	// every other walk of the statement is, and its head is the copy's column. It ranked the rows by a table that base was
	// never given ("Table unknown").
	const std::vector<std::map<ibString, ibValue>> nested = Walked(Executed(wxT(
		"SELECT MIN(T.R) AS L, MAX(T.R) AS G FROM (SELECT S.Ref AS R, S.Number AS N FROM Document.Sale AS S GROUP BY S.Ref, S.Number) AS T")),
		{ wxT("L"), wxT("G") });
	ASSERT_EQ(nested.size(), 1u);
	EXPECT_TRUE(nested[0].at(wxT("L")).CompareValueEQ(least));
	EXPECT_TRUE(nested[0].at(wxT("G")).CompareValueEQ(greatest));
}

// ⭐ A LINE'S `Ref` IS KEPT AS ITS KEY ALONE - one field, no tag and no class beside it - and is a reference wherever a query puts it
// beside another: a branch of a union, an arm of a CASE. A union of two documents' lines gave every row an empty reference,
// ISNULL of two gave a guid's text (2026-12-26, a trade's stand).
struct QueryLinesFix : QueryRunFix {
	ibValueMetaObjectDocument*    receipt = nullptr;
	ibValueMetaObjectTableData*   lines[2] = { nullptr, nullptr };   // the sale's, the receipt's
	ibValue                       owner[2];                          // the document the one line of each is in

	void FillApplication(ibValueMetaObjectApplication* root) override {
		receipt = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(receipt, nullptr);
		receipt->SetName(wxT("Receipt"));
		for (int at = 0; at < 2; ++at) {
			lines[at] = dynamic_cast<ibValueMetaObjectTableData*>(cfg->CreateMetaObject(g_metaTableCLSID, at == 0 ? sale : receipt, false));
			ASSERT_NE(lines[at], nullptr);
			lines[at]->SetName(wxT("Goods"));
		}
	}
	void SetUp() override {
		QueryRunFix::SetUp();
		if (IsSkipped() || HasFatalFailure())
			return;
		for (int at = 0; at < 2; ++at) {
			const std::shared_ptr<const ibBackendQueryable> source = lines[at]->GetQueryable();
			db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + source->GetQueryTableName() + wxT(" (") + FieldList(*source) + wxT(")"));
			owner[at] = ibValue(ibValueReferenceDataObject::Create(cfg.get(), (at == 0 ? sale : receipt)->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
			// One field, written by the column itself: the codec writes a reference's tag first, and there is no field for it.
			const std::shared_ptr<const ibBackendQueryColumn> key = source->ResolveColumnByName(wxT("Ref"));
			ASSERT_TRUE(key != nullptr && key->IsRawColumn() && ibIsTaggedColumn(*key));
			ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), { key->GetPhysicalName() });
			int position = 1;
			key->BindValue(capture, cfg.get(), owner[at], position);
			ASSERT_EQ(capture.CapturedValues().size(), 1u);
			ibDatabaseQueryBuilder insert;
			ASSERT_GE(insert.Execute(ibInsert(source->GetQueryTableName(), { ibDmlAssign{ key->GetPhysicalName(), capture.CapturedValues()[0] } })), 0);
		}
	}
	// Each row's `D`, in the order they came.
	std::vector<ibValue> Read(const wxChar* text) const {
		std::vector<ibValue> out;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(text), { wxT("D") }))
			out.push_back(row.at(wxT("D")));
		return out;
	}
	static bool Holds(const std::vector<ibValue>& rows, const ibValue& value) {
		return std::any_of(rows.begin(), rows.end(), [&value](const ibValue& row) {
			return row.GetClassType() == value.GetClassType() && row.CompareValueEQ(value); });
	}
};

TEST_F(QueryLinesFix, AUnionOfTwoDocumentsLinesKeepsEachOnesReference) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* text : { wxT("SELECT G.Ref AS D FROM Document.Sale.Goods AS G UNION ALL SELECT G.Ref AS D FROM Document.Receipt.Goods AS G"),
	                            wxT("SELECT G.Ref AS D FROM Document.Sale.Goods AS G UNION SELECT G.Ref AS D FROM Document.Receipt.Goods AS G") }) {
		const std::vector<ibValue> rows = Read(text);
		ASSERT_EQ(rows.size(), 2u) << text;
		EXPECT_TRUE(Holds(rows, owner[0])) << text;
		EXPECT_TRUE(Holds(rows, owner[1])) << text;
	}
	// …and of one document's.
	const std::vector<ibValue> one = Read(wxT("SELECT G.Ref AS D FROM Document.Sale.Goods AS G UNION ALL SELECT G.Ref AS D FROM Document.Sale.Goods AS G"));
	ASSERT_EQ(one.size(), 2u);
	EXPECT_TRUE(Holds({ one[0] }, owner[0]) && Holds({ one[1] }, owner[0]));
}

TEST_F(QueryLinesFix, AUnionWithTheDocumentsThemselvesKeepsBoth) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* text : { wxT("SELECT S.Ref AS D FROM Document.Sale AS S UNION ALL SELECT G.Ref AS D FROM Document.Receipt.Goods AS G"),
	                            wxT("SELECT G.Ref AS D FROM Document.Receipt.Goods AS G UNION ALL SELECT S.Ref AS D FROM Document.Sale AS S") }) {
		const std::vector<ibValue> rows = Read(text);
		ASSERT_EQ(rows.size(), 4u) << text;
		EXPECT_TRUE(Holds(rows, owner[1])) << text;
		EXPECT_EQ(std::count_if(rows.begin(), rows.end(), [this](const ibValue& row) { return row.GetClassType() == owner[0].GetClassType(); }), 3) << text;
	}
}

// …and a reader over the union - a nested source, grouped or not - has them too.
TEST_F(QueryLinesFix, AReaderOverAUnionHasEveryBranchsReference) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* text : { wxT("SELECT T.D AS D FROM (SELECT G.Ref AS D FROM Document.Sale.Goods AS G UNION ALL SELECT G.Ref AS D FROM Document.Receipt.Goods AS G) AS T"),
	                            wxT("SELECT T.D AS D FROM (SELECT G.Ref AS D FROM Document.Sale.Goods AS G UNION ALL SELECT G.Ref AS D FROM Document.Receipt.Goods AS G) AS T GROUP BY T.D"),
	                            wxT("SELECT T.D AS D FROM (SELECT S.Ref AS D FROM Document.Sale AS S WHERE S.Number = 0 UNION ALL SELECT G.Ref AS D FROM Document.Sale.Goods AS G UNION ALL SELECT G.Ref AS D FROM Document.Receipt.Goods AS G) AS T") }) {
		const std::vector<ibValue> rows = Read(text);
		ASSERT_EQ(rows.size(), 2u) << text;
		EXPECT_TRUE(Holds(rows, owner[0])) << text;
		EXPECT_TRUE(Holds(rows, owner[1])) << text;
	}
}

TEST_F(QueryLinesFix, AnArmOfACaseIsTheReference) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* text : { wxT("SELECT CASE WHEN G.Ref IS NULL THEN \"none\" ELSE G.Ref END AS D FROM Document.Sale.Goods AS G"),
	                            wxT("SELECT CASE WHEN G.Ref IS NULL THEN UNDEFINED ELSE G.Ref END AS D FROM Document.Sale.Goods AS G"),
	                            wxT("SELECT CASE WHEN G.Ref IS NULL THEN S.Ref ELSE G.Ref END AS D FROM Document.Sale.Goods AS G LEFT JOIN Document.Sale AS S ON S.Ref = G.Ref") }) {
		const std::vector<ibValue> rows = Read(text);
		ASSERT_EQ(rows.size(), 1u) << text;
		EXPECT_TRUE(Holds(rows, owner[0])) << text << " gave " << rows[0].GetString();
	}
}

namespace {

// Goods in folders, and two kinds of document that name one: the sale and the receipt. A sale also names ANY document
// (Basis, the family of them). The goods: Drinks { Coffee, Tea }, Cups { Mug }, each a Kind.
struct QueryGoodsFix : QueryRunFix {
	ibValueMetaObjectRecordDataHierarchyMutableRef* goods = nullptr;
	ibValueMetaObjectDocument*                      receipt = nullptr;
	ibValueMetaObjectAttribute*                     kind = nullptr;
	ibValueMetaObjectAttribute*                     good[2] = { nullptr, nullptr };    // the sale's, the receipt's
	ibValueMetaObjectAttribute*                     basis = nullptr;
	ibValueMetaObjectAttribute*                     price = nullptr;    // the sale's: its number and a half
	ibValueMetaObjectAttribute*                     day = nullptr;      // …and its date, kept without the time
	std::map<ibString, ibValue>                     item;      // a good by its name
	std::map<ibString, ibValue>                     paper;     // a document by its name

	ibValueMetaObjectAttribute* Attribute(ibValueMetaObject* owner, const ibString& name, const ibClassId& type) {
		auto* made = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, owner, false));
		EXPECT_NE(made, nullptr);
		made->SetName(name);
		made->GetTypeDesc().SetDefaultMetaType(type);
		return made;
	}
	void FillApplication(ibValueMetaObjectApplication* root) override {
		goods = dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		receipt = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_TRUE(goods != nullptr && receipt != nullptr);
		goods->SetName(wxT("Goods"));
		receipt->SetName(wxT("Receipt"));
		receipt->GetDocumentNumber()->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
		kind = Attribute(goods, wxT("Kind"), g_valueStringCLSID);
		const ibClassId reference = reference_to_clsid(goods->GetAppMetaId(), clsid_metaclass(goods->GetClassType()));
		good[0] = Attribute(sale, wxT("Good"), reference);
		good[1] = Attribute(receipt, wxT("Good"), reference);
		const ibCtorMetaAnyKind* anyDocument = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Reference);
		ASSERT_NE(anyDocument, nullptr);
		basis = Attribute(sale, wxT("Basis"), anyDocument->GetClassType());
		price = Attribute(sale, wxT("Price"), g_valueNumberCLSID);
		price->GetTypeDesc().SetNumber(15, 2);
		day = Attribute(sale, wxT("Day"), g_valueDateCLSID);
		day->GetTypeDesc().SetDate(ibDateFractions_Date);
	}
	void SetUp() override {
		QueryRunFix::SetUp();
		if (IsSkipped() || HasFatalFailure())
			return;
		for (const ibBackendQueryable* table : { goods->GetQueryable().get(), receipt->GetQueryable().get() })
			db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + table->GetQueryTableName() + wxT(" (") + FieldList(*table) + wxT(")"));
		for (const ibString& folder : { ibString(wxT("Drinks")), ibString(wxT("Cups")) })
			NewGood(folder, ibValue(), wxT("folder"));
		NewGood(wxT("Coffee"), item[wxT("Drinks")], wxT("bean"));
		NewGood(wxT("Tea"), item[wxT("Drinks")], wxT("folder"));   // …of its folder's Kind
		NewGood(wxT("Mug"), item[wxT("Cups")], wxT("clay"));
		NewPaper(wxT("R1"), receipt, 11, item[wxT("Tea")], ibValue());
		NewPaper(wxT("S1"), sale, 21, item[wxT("Coffee")], ibValue());
		NewPaper(wxT("S2"), sale, 22, item[wxT("Coffee")], paper[wxT("R1")]);   // on a receipt of tea
		NewPaper(wxT("S3"), sale, 23, item[wxT("Mug")], paper[wxT("S1")]);      // on a sale of coffee
	}
	void NewGood(const ibString& name, const ibValue& parent, const ibString& ofKind) {
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), goods->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		ibDataQueryBuilder q;
		q.From(goods->GetQueryable());
		q.SetValue(goods->GetDataReference()->GetQueryColumn(), ref);
		q.SetValue(goods->GetDataDescription()->GetQueryColumn(), ibValue(name));
		q.SetValue(goods->GetDataParent()->GetQueryColumn(), parent.IsEmpty()
			? ibValue(ibValueReferenceDataObject::Create(cfg.get(), goods->GetAppMetaId())) : parent);
		q.SetValue(goods->GetDataIsFolder()->GetQueryColumn(), ibValue(parent.IsEmpty()));
		q.SetValue(kind->GetQueryColumn(), ibValue(ofKind));
		EXPECT_TRUE(q.Insert()) << name;
		item[name] = ref;
	}
	void NewPaper(const ibString& name, ibValueMetaObjectDocument* doc, int number, const ibValue& of, const ibValue& on) {
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), doc->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		ibDataQueryBuilder q;
		q.From(doc->GetQueryable());
		q.SetValue(doc->GetDataReference()->GetQueryColumn(), ref);
		q.SetValue(doc->GetDocumentDate()->GetQueryColumn(), ibValue(ibDateTime(2025, 8, number, 12, 0, 0)));
		q.SetValue(doc->GetDocumentNumber()->GetQueryColumn(), ibValue(ibNumber(number)));
		q.SetValue(good[doc == sale ? 0 : 1]->GetQueryColumn(), of);
		if (doc == sale && on.GetType() != ibValueTypes::TYPE_EMPTY)
			q.SetValue(basis->GetQueryColumn(), on);
		if (doc == sale) {
			q.SetValue(price->GetQueryColumn(), ibValue(ibNumber(number) + ibNumber(0.5)));
			q.SetValue(day->GetQueryColumn(), ibValue(ibDateTime(2025, 8, number)));
		}
		EXPECT_TRUE(q.Insert()) << name;
		paper[name] = ref;
	}
	// The texts `column` gives, in the order they came, one after another.
	static ibString Told(const ibString& text, const std::map<ibString, ibValue>& parameters = {}, const ibString& column = wxT("D")) {
		ibString told;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(text, parameters), { column }))
			told << (told.IsEmpty() ? wxT("") : wxT(" ")) << (row.at(column).IsNull() ? ibString(wxT("NULL")) : row.at(column).GetString());
		return told;
	}
	// How many rows a tree holds, at every depth.
	static size_t RowsIn(const ibValue& owner) {
		size_t rows = 0;
		for (const ibValue& row : RowsUnder(owner))
			rows += 1 + RowsIn(row);
		return rows;
	}
};

} // namespace

// A FIELD OF A FAMILY - any document - holds references of many types and none of the family's own id: a link over it
// was held to that id, and met no row, where the same link through a nested query met them all (#941).
TEST_F(QueryGoodsFix, ALinkOverAFieldOfAnyDocumentMeetsItsDocuments) {
	const ibSourceMetaDataScope application(cfg.get());
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S INNER JOIN Document.Receipt AS R ON S.Basis = R.Ref")), ibString(wxT("22")));
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S INNER JOIN Document.Sale AS O ON O.Ref = S.Basis")), ibString(wxT("23")));
	// …and over the groups of it.
	EXPECT_EQ(Told(wxT("SELECT G.N AS D FROM Document.Receipt AS R INNER JOIN (SELECT S.Basis AS Basis, SUM(S.Number) AS N "
		"FROM Document.Sale AS S GROUP BY S.Basis) AS G ON G.Basis = R.Ref")), ibString(wxT("22")));
}

// A link walks from a field narrowed by a CAST as the select list does: the good of the basis where it is a sale, and
// nothing where it is a receipt, which has a good of its own (#1035).
TEST_F(QueryGoodsFix, ALinkWalksFromAFieldNarrowedByACast) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString text = wxT("SELECT S.Number AS N, CAST(S.Basis AS Document.Sale).Good.Description AS Asked, G.Description AS Joined "
		"FROM Document.Sale AS S LEFT JOIN Catalog.Goods AS G ON G.Ref = CAST(S.Basis AS Document.Sale).Good WHERE S.Number > 20 ORDER BY N");
	const std::vector<std::map<ibString, ibValue>> rows = Walked(Executed(text), { wxT("N"), wxT("Asked"), wxT("Joined") });
	ASSERT_EQ(rows.size(), 3u);
	for (const std::map<ibString, ibValue>& row : rows) {
		const ibString expected = row.at(wxT("N")).GetInteger() == 23 ? wxT("Coffee") : wxT("");
		EXPECT_EQ(row.at(wxT("Asked")).GetString(), expected) << row.at(wxT("N")).GetInteger();
		EXPECT_EQ(row.at(wxT("Joined")).GetString(), expected) << row.at(wxT("N")).GetInteger();
	}
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S INNER JOIN Catalog.Goods AS G ON G.Ref = CAST(S.Basis AS Document.Sale).Good")),
		ibString(wxT("23")));
}

// A STAR IS THE FIELDS OF ITS SOURCES, whatever the statement reads beside them: a condition through a reference is
// answered under one (#1009), and what a condition or a link carries for itself is none of the star's fields.
TEST_F(QueryGoodsFix, AStarStandsBesideAWalkInAConditionOrALink) {
	const ibSourceMetaDataScope application(cfg.get());
	const long fields = ColumnsOf(wxT("SELECT * FROM Catalog.Goods AS M"));
	ASSERT_GT(fields, 0);
	const ibString where = wxT("SELECT * FROM Catalog.Goods AS M WHERE M.Kind = M.Parent.Kind");
	EXPECT_EQ(ColumnsOf(where), fields);
	EXPECT_EQ(Told(where, {}, wxT("Description")), ibString(wxT("Tea")));
	EXPECT_EQ(Told(wxT("SELECT S.Number AS N, M.Description AS D FROM Document.Receipt AS S LEFT JOIN "
		"(SELECT * FROM Catalog.Goods AS M WHERE M.Kind = M.Parent.Kind) AS M ON S.Good = M.Ref")), ibString(wxT("Tea")));
	EXPECT_EQ(ColumnsOf(wxT("SELECT M.* FROM Catalog.Goods AS M LEFT JOIN Catalog.Goods AS P ON M.Parent.Kind = P.Kind")), fields);
	EXPECT_EQ(ColumnsOf(wxT("SELECT * FROM Catalog.Goods AS M LEFT JOIN Catalog.Goods AS P ON M.Parent.Kind = P.Kind")), 2 * fields);
}

// IN HIERARCHY walks down from what is known before the read: a &parameter, a VALUE(...), several of them (#982).
TEST_F(QueryGoodsFix, InHierarchyTakesEveryValueKnownBeforeTheRead) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::map<ibString, ibValue> given = { { wxT("A"), item[wxT("Drinks")] }, { wxT("B"), item[wxT("Cups")] } };
	const auto under = [&](const ibString& operands) {
		return Told(wxT("SELECT G.Description AS D FROM Catalog.Goods AS G WHERE G.Ref IN HIERARCHY (") + operands + wxT(") ORDER BY D"), given);
	};
	EXPECT_EQ(under(wxT("&A")), ibString(wxT("Coffee Drinks Tea")));
	EXPECT_EQ(under(wxT("&A, &B")), ibString(wxT("Coffee Cups Drinks Mug Tea")));
	EXPECT_EQ(under(wxT("VALUE(Catalog.Goods.EmptyRef)")), ibString());
	EXPECT_EQ(under(wxT("VALUE(Catalog.Goods.EmptyRef), &B")), ibString(wxT("Cups Mug")));
}

// …and NOT of it keeps what stands nowhere in the walk, the row named by nobody among them - the walk taken first and its
// rows named (BuildNot): asked of a row at a time, it was walked anew for each (2026-12-31).
TEST_F(QueryGoodsFix, NotInHierarchyKeepsWhatStandsNowhereInIt) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::map<ibString, ibValue> given = { { wxT("A"), item[wxT("Drinks")] }, { wxT("B"), item[wxT("Cups")] } };
	const auto told = [&](const ibString& where) {
		return Told(wxT("SELECT G.Description AS D FROM Catalog.Goods AS G WHERE ") + where + wxT(" ORDER BY D"), given);
	};
	EXPECT_EQ(told(wxT("NOT G.Ref IN HIERARCHY (&A)")), ibString(wxT("Cups Mug")));
	EXPECT_EQ(told(wxT("G.Ref NOT IN HIERARCHY (&B)")), ibString(wxT("Coffee Drinks Tea")));
	EXPECT_EQ(told(wxT("NOT G.Parent IN HIERARCHY (&A)")), ibString(wxT("Cups Drinks Mug")));
	EXPECT_EQ(told(wxT("NOT (G.Ref IN HIERARCHY (&A) OR G.Ref IN HIERARCHY (&B))")), ibString());
	EXPECT_EQ(told(wxT("G.Ref IN HIERARCHY (&A) AND NOT G.Ref IN HIERARCHYONLY (&A)")), ibString(wxT("Drinks")));
	// …beside a field reached through a reference, which has a road of its own
	EXPECT_EQ(told(wxT("G.Parent.Description = \"Drinks\" AND NOT G.Ref IN HIERARCHY (&B)")), ibString(wxT("Coffee Tea")));
}

// TOTALS BY a reference in its HIERARCHY hold every row of a grouped statement, as they do of a plain one: several
// documents of one good were one, the rest lost with nothing said (#1033).
TEST_F(QueryGoodsFix, TotalsByAHierarchyKeepEveryRowOfAGroupedStatement) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString rows = wxT("SELECT G.Ref AS Item, S.Ref AS Doc, SUM(1) AS N FROM Catalog.Goods AS G "
		"LEFT JOIN Document.Sale AS S ON S.Good = G.Ref GROUP BY G.Ref, S.Ref");
	const long count = RowsOf(rows);
	EXPECT_EQ(count, 6);   // five goods, one of them in two sales
	const auto records = [&](const ibString& by) {
		const ibValue tree = UnloadedBy(Executed(rows + wxT(" TOTALS SUM(N) BY Item") + by), ibSelectKind::ibSelectKind_ByGroups);
		size_t found = 0;
		const std::function<void(const ibValue&)> walk = [&](const ibValue& owner) {
			for (const ibValue& row : RowsUnder(owner)) {
				if (!Field(row, wxT("Doc")).IsEmpty())
					++found;
				walk(row);
			}
		};
		walk(tree);
		return found;
	};
	EXPECT_EQ(records(wxString()), 3u);
	EXPECT_EQ(records(wxT(" HIERARCHY")), 3u);
}

// A COLUMN OF A NESTED QUERY IS KNOWN BY THE ALIAS WRITTEN FOR IT, not by the name of the column it reads: beside a column
// of the deeper one's old name the two were one (#1000).
TEST_F(QueryGoodsFix, AnOutputRenamedFromADeeperOneStandsBesideOneNamedLikeIt) {
	const ibSourceMetaDataScope application(cfg.get());
	EXPECT_EQ(Told(wxT("SELECT R.A - R.B AS D FROM (SELECT 1 AS A, P.A AS B FROM (SELECT 2 AS A FROM Document.Receipt AS C) AS P) AS R")), ibString(wxT("-1")));
	EXPECT_EQ(Told(wxT("SELECT R.A - R.B AS D FROM (SELECT 1 AS A, P.A AS B FROM Document.Receipt AS C LEFT JOIN "
		"(SELECT C2.Ref AS Ref, SUM(2) AS A FROM Document.Receipt AS C2 GROUP BY C2.Ref) AS P ON C.Ref = P.Ref) AS R")), ibString(wxT("-1")));
	EXPECT_EQ(Told(wxT("SELECT R.A AS D FROM (SELECT 1 AS A, P.A AS B FROM (SELECT 2 AS A FROM Document.Receipt AS C) AS P) AS R")), ibString(wxT("1")));
	EXPECT_EQ(Told(wxT("SELECT R.B AS D FROM (SELECT 1 AS A, P.A AS B FROM (SELECT 2 AS A FROM Document.Receipt AS C) AS P) AS R")), ibString(wxT("2")));
	// …whichever of them is written first, and where the nested one folds.
	const auto pair = [](const ibString& text) { return Told(text, {}, wxT("A")) + wxT("/") + Told(text, {}, wxT("B")); };
	const ibString deep = wxT("(SELECT 2 AS A, C.Number AS N FROM Document.Receipt AS C) AS P");
	EXPECT_EQ(pair(wxT("SELECT R.A AS A, R.B AS B FROM (SELECT P.A AS B, 1 AS A FROM ") + deep + wxT(") AS R")), ibString(wxT("1/2")));
	EXPECT_EQ(pair(wxT("SELECT R.A AS A, R.B AS B FROM (SELECT P.A AS B, SUM(P.N) AS A FROM ") + deep + wxT(" GROUP BY P.A) AS R")), ibString(wxT("11/2")));
	EXPECT_EQ(pair(wxT("SELECT R.A AS A, R.B AS B FROM (SELECT P.N AS A, P.A AS B FROM ") + deep + wxT(") AS R")), ibString(wxT("11/2")));
}

// …and in the outermost statement, whose rows are read by the names it gives.
TEST_F(QueryGoodsFix, AnOutputRenamedFromANestedOneStandsBesideOneNamedLikeIt) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto pair = [](const ibString& text) { return Told(text, {}, wxT("A")) + wxT("/") + Told(text, {}, wxT("B")); };
	const ibString deep = wxT("(SELECT 2 AS A, C.Number AS N FROM Document.Receipt AS C) AS P");
	EXPECT_EQ(pair(wxT("SELECT 1 AS A, P.A AS B FROM ") + deep), ibString(wxT("1/2")));
	EXPECT_EQ(pair(wxT("SELECT P.A AS B, 1 AS A FROM ") + deep), ibString(wxT("1/2")));
	EXPECT_EQ(pair(wxT("SELECT P.N AS A, P.A AS B FROM ") + deep), ibString(wxT("11/2")));
	EXPECT_EQ(pair(wxT("SELECT P.A AS B, SUM(P.N) AS A FROM ") + deep + wxT(" GROUP BY P.A")), ibString(wxT("11/2")));
	EXPECT_EQ(pair(wxT("SELECT P.A AS B, P.N * 2 AS A FROM ") + deep + wxT(" ORDER BY A")), ibString(wxT("22/2")));
}

// A walk of two steps from a nested query read in memory finds its tables whatever rows the query gave, none as well (#1026).
TEST_F(QueryGoodsFix, AWalkOfTwoStepsOverANestedQueryOfNoRowsIsRead) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* const nested : { wxT("SELECT S.Good AS G, SUM(S.Number) AS C FROM Document.Sale AS S WHERE S.Number > %d GROUP BY S.Good"),
			wxT("SELECT TOP 1000 S.Good AS G, SUM(S.Number) AS C FROM Document.Sale AS S WHERE S.Number > %d GROUP BY S.Good"),
			wxT("SELECT S.Good AS G, SUM(S.Number) AS C FROM Document.Sale AS S LEFT JOIN Document.Receipt AS R ON R.Good = S.Good WHERE S.Number > %d GROUP BY S.Good") }) {
		const auto walked = [&](int after) {
			return Told(wxT("SELECT N.G.Parent.Description AS D FROM (") + ibString::Format(nested, after) + wxT(") AS N ORDER BY D"));
		};
		EXPECT_EQ(walked(20), ibString(wxT("Cups Drinks"))) << nested;
		EXPECT_EQ(walked(1000), ibString()) << nested;
	}
}

// A ZERO IS A NUMBER: ten o'clock sharp and midnight are dates DATETIME builds, where it is computed as where it is a constant.
TEST_F(QueryGoodsFix, ADateIsBuiltOfZeroesToo) {
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* const at : { wxT("DATETIME(2026, 1, 1, 10, 0, 0)"), wxT("DATETIME(2026, 1, 1, 0, 0, 0)") }) {
		const ibString made = Told(wxT("SELECT ") + ibString(at) + wxT(" AS D FROM Document.Receipt AS R"));
		EXPECT_FALSE(made.IsEmpty());
		EXPECT_EQ(Told(wxT("SELECT ISNULL(S.Date, ") + ibString(at) + wxT(") AS D FROM Document.Receipt AS R LEFT JOIN Document.Sale AS S ON S.Number = 0 - R.Number")), made) << at;
	}
}

// DISTINCT over a join tells its rows apart by every output - one reached through a reference, one column under two names -
// and gives them all.
TEST_F(QueryGoodsFix, ADistinctOverAJoinGivesEveryOutput) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString joined = wxT(" FROM Document.Sale AS S LEFT JOIN Catalog.Goods AS G ON G.Ref = S.Good WHERE S.Number > 20 ORDER BY D");
	EXPECT_EQ(Told(wxT("SELECT DISTINCT S.Good.Parent AS P, G.Description AS D") + joined, {}, wxT("P")), ibString(wxT("Drinks Cups")));
	EXPECT_EQ(Told(wxT("SELECT DISTINCT G.Description AS A, G.Description AS D, 1 AS N") + joined, {}, wxT("A")), ibString(wxT("Coffee Mug")));
	EXPECT_EQ(Told(wxT("SELECT DISTINCT CAST(S.Basis AS Document.Sale).Good.Description AS D, G.Ref AS R FROM Document.Sale AS S INNER JOIN Catalog.Goods AS G "
		"ON G.Ref = CAST(S.Basis AS Document.Sale).Good")), ibString(wxT("Coffee")));
}

// AN EMPTY REFERENCE IS OF ITS TYPE: "any sale" is not "any receipt" where a field holds either - to an equality, to a list
// of values, to a group (#687).
TEST_F(QueryGoodsFix, AnEmptyReferenceIsEqualToTheOneOfItsType) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibValue anySale(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId()));
	const ibValue anyReceipt(ibValueReferenceDataObject::Create(cfg.get(), receipt->GetAppMetaId()));
	NewPaper(wxT("E1"), sale, 24, item[wxT("Tea")], anySale);
	NewPaper(wxT("E2"), sale, 25, item[wxT("Tea")], anyReceipt);
	const auto numbers = [&](const ibString& condition, const ibValue& value) {
		return Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 20 AND ") + condition + wxT(" ORDER BY D"), { { wxT("P"), value } });
	};
	EXPECT_EQ(numbers(wxT("S.Basis = &P"), anySale), ibString(wxT("24")));
	EXPECT_EQ(numbers(wxT("S.Basis = &P"), anyReceipt), ibString(wxT("25")));
	EXPECT_EQ(numbers(wxT("S.Basis IN (&P)"), anyReceipt), ibString(wxT("25")));
	EXPECT_EQ(RowsOf(wxT("SELECT S.Basis AS B, COUNT(S.Number) AS N FROM Document.Sale AS S WHERE S.Number > 23 GROUP BY S.Basis")), 2);
	EXPECT_EQ(numbers(wxT("S.Good.Parent.Parent = &P"), ibValue(ibValueReferenceDataObject::Create(cfg.get(), goods->GetAppMetaId()))),
		ibString(wxT("21 22 23 24 25"))) << "a field of one type";
}

// A MOMENT IS KEPT WHEREVER A ROW IS - in a temporary table, in a nested query read in memory under a name of its own - and
// orders the rows there: its date, then its document.
TEST_F(QueryGoodsFix, AMomentIsKeptByATableThatHoldsItsRows) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto told = [&](const ibString& text) {
		ibString rows;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(text), { wxT("P"), wxT("N") })) {
			ibValuePointInTime* moment = nullptr;
			const bool holds = row.at(wxT("P")).ConvertToValue(moment) && moment != nullptr
				&& moment->m_reference.CompareValueEQ(paper[wxT("S") + ibString::Format(wxT("%d"), row.at(wxT("N")).GetInteger() - 20)]);
			rows << (holds ? moment->m_date.Format(wxT("%d ")) : ibString(wxT("none ")));
		}
		return rows.ToStdString();
	};
	const ibString sold = wxT(" FROM Document.Sale AS S WHERE S.Number > 20");
	EXPECT_EQ(told(wxT("SELECT S.PointInTime AS P, S.Number AS N") + sold + wxT(" ORDER BY N")), "21 22 23 ");
	EXPECT_EQ(told(wxT("SELECT S.PointInTime AS P, S.Number AS N INTO X") + sold + wxT("; SELECT X.P AS P, X.N AS N FROM X ORDER BY X.P DESC")), "23 22 21 ");
	EXPECT_EQ(told(wxT("SELECT T.P AS P, T.N AS N FROM (SELECT TOP 100 S.PointInTime AS P, S.Number AS N") + sold + wxT(") AS T ORDER BY T.P DESC")), "23 22 21 ");
	EXPECT_EQ(told(wxT("SELECT S.PointInTime AS P, S.Number AS N FROM Document.Sale AS S WHERE PRESENTATION(S.Good) = \"Coffee\" ORDER BY N")), "21 22 ");
	// ...beside the date and the document it is made of, whichever of them the query takes: they share their fields.
	for (const wxChar* beside : { wxT("S.PointInTime, S.Date"), wxT("S.Date, S.PointInTime"), wxT("S.Ref, S.PointInTime"), wxT("S.PointInTime, S.Date, S.Ref") })
		EXPECT_EQ(told(wxT("SELECT T.PointInTime AS P, T.N AS N FROM (SELECT TOP 100 ") + ibString(beside) + wxT(", PRESENTATION(S.Good) AS G, S.Number AS N")
			+ sold + wxT(") AS T ORDER BY T.N")), "21 22 23 ") << ibString(beside);
}

// A QUESTION PUT TO THE VALUE - its presentation, a CAST - is answered over the row wherever it stands in an output, a
// CASE's condition as its arm; a WHERE by it reads the rows one level down, as it did.
TEST_F(QueryGoodsFix, ACasesConditionAsksTheValueAsItsArmDoes) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString sold = wxT(" FROM Document.Sale AS S WHERE S.Number > 20");
	EXPECT_EQ(Told(wxT("SELECT S.Number AS N, CASE WHEN PRESENTATION(S.Good) = \"Coffee\" THEN \"drink\" ELSE \"cup\" END AS D") + sold + wxT(" ORDER BY N")),
		ibString(wxT("drink drink cup")));
	EXPECT_EQ(Told(wxT("SELECT S.Number AS N, (PRESENTATION(S.Good) = \"Mug\") AS D") + sold + wxT(" ORDER BY N"), {}, wxT("N")), ibString(wxT("21 22 23")));
	EXPECT_EQ(Told(wxT("SELECT CASE WHEN CAST(S.Number AS Number(10, 0)) = 22 THEN 1 ELSE 0 END AS D, COUNT(S.Number) AS C") + sold
		+ wxT(" GROUP BY CASE WHEN CAST(S.Number AS Number(10, 0)) = 22 THEN 1 ELSE 0 END ORDER BY D"), {}, wxT("C")), ibString(wxT("2 1")));
	EXPECT_EQ(Told(wxT("SELECT SUM(CASE WHEN PRESENTATION(S.Good) = \"Coffee\" THEN S.Number ELSE 0 END) AS D") + sold), ibString(wxT("43")));
}

// A STRING BROUGHT TO A LENGTH IS A KEY THE ENGINE GROUPS BY, a walked one too, so a HAVING judges the engine's groups (#1004).
TEST_F(QueryGoodsFix, AHavingJudgesTheGroupsOfAStringBroughtToALength) {
	const ibSourceMetaDataScope application(cfg.get());
	EXPECT_EQ(Told(wxT("SELECT S.Good AS G, CAST(S.Good.Description AS String(50)) AS D, SUM(S.Number) AS N FROM Document.Sale AS S "
		"WHERE S.Number > 20 GROUP BY S.Good, CAST(S.Good.Description AS String(50)) HAVING SUM(S.Number) > 30")), ibString(wxT("Coffee")));
	EXPECT_EQ(Told(wxT("SELECT CAST(S.Good.Description AS String(3)) AS D, SUM(S.Number) AS N FROM Document.Sale AS S "
		"WHERE S.Number > 20 GROUP BY CAST(S.Good.Description AS String(3)) HAVING SUM(S.Number) < 30")), ibString(wxT("Mug")));
}

// UNDEFINED IN A QUERY IS THE RUNTIME'S Undefined: a column of it, and an arm of a CASE beside references (#1021).
TEST_F(QueryGoodsFix, UndefinedComesBackAsUndefined) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> rows = Walked(Executed(wxT("SELECT S.Number AS N, UNDEFINED AS U, "
		"CASE WHEN S.Basis REFS Document.Receipt THEN S.Good ELSE UNDEFINED END AS C FROM Document.Sale AS S WHERE S.Number > 20 ORDER BY N")),
		{ wxT("N"), wxT("U"), wxT("C") });
	ASSERT_EQ(rows.size(), 3u);
	for (const std::map<ibString, ibValue>& row : rows) {
		EXPECT_EQ(row.at(wxT("U")).GetType(), ibValueTypes::TYPE_EMPTY) << row.at(wxT("N")).GetInteger();
		if (row.at(wxT("N")).GetInteger() == 22)
			EXPECT_TRUE(row.at(wxT("C")).CompareValueEQ(item[wxT("Coffee")]));
		else
			EXPECT_EQ(row.at(wxT("C")).GetType(), ibValueTypes::TYPE_EMPTY) << row.at(wxT("N")).GetInteger();
	}

	// …beside a GROUP BY too, and in a branch of a union that groups: a payroll sheet tells a debt's line by it from a heading
	// not grouped by the recorder yet, which is NULL there.
	for (const wxChar* grouped : { wxT("SELECT S.Good AS G, UNDEFINED AS U, SUM(S.Number) AS N FROM Document.Sale AS S WHERE S.Number > 20 GROUP BY S.Good ORDER BY N"),
			wxT("SELECT X.G AS G, X.U AS U, X.N AS N FROM (SELECT S.Good AS G, S.Ref AS U, SUM(0) AS N FROM Document.Sale AS S GROUP BY S.Good, S.Ref UNION ALL "
				"SELECT S.Good, UNDEFINED, SUM(S.Number) FROM Document.Sale AS S WHERE S.Number > 20 GROUP BY S.Good) AS X WHERE X.N > 0 TOTALS SUM(N) BY G, U") }) {
		const std::vector<std::map<ibString, ibValue>> told = Walked(Executed(grouped), { wxT("U"), wxT("N") });
		ASSERT_EQ(told.size(), 2u) << ibString(grouped);
		for (const std::map<ibString, ibValue>& row : told)
			EXPECT_EQ(row.at(wxT("U")).GetType(), ibValueTypes::TYPE_EMPTY) << ibString(grouped);
	}

	// …whatever stands beside it, through a nested query and a union as well; and NULL stays NULL.
	const auto kinds = [&](const ibString& expr) {
		ibString told;
		for (const ibString& text : { wxT("SELECT S.Number AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20 ORDER BY N"),
				wxT("SELECT T.N AS N, T.D AS D FROM (SELECT S.Number AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20) AS T ORDER BY N"),
				wxT("SELECT S.Number AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20 "
					"UNION ALL SELECT 24, S.Good FROM Document.Sale AS S WHERE S.Number = 21 ORDER BY N"),
				wxT("SELECT T.N AS N, T.D AS D FROM (SELECT S.Number AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20 "
					"UNION ALL SELECT 24, S.Good FROM Document.Sale AS S WHERE S.Number = 21) AS T ORDER BY N") }) {
			told << (told.IsEmpty() ? wxT("") : wxT(" | "));
			for (const std::map<ibString, ibValue>& row : Walked(Executed(text), { wxT("D") })) {
				const ibValue& value = row.at(wxT("D"));
				told << (value.IsNull() ? ibString(wxT("null ")) : value.GetType() == ibValueTypes::TYPE_EMPTY ? ibString(wxT("undefined "))
					: value.IsEmpty() ? ibString(wxT("empty ")) : value.GetString() + wxT(" "));
			}
		}
		return told.ToStdString();
	};
	const auto three = [](const ibString& rows) { return (rows + wxT(" | ") + rows + wxT(" | ") + rows + wxT("Coffee  | ") + rows + wxT("Coffee ")).ToStdString(); };
	EXPECT_EQ(kinds(wxT("UNDEFINED")), three(wxT("undefined undefined undefined ")));
	EXPECT_EQ(kinds(wxT("NULL")), three(wxT("null null null ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN S.Good ELSE UNDEFINED END")), three(wxT("undefined Coffee undefined ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN S.Good ELSE NULL END")), three(wxT("null Coffee null ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN S.Good.Description ELSE UNDEFINED END")), three(wxT("undefined Coffee undefined ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN S.Number ELSE UNDEFINED END")), three(wxT("undefined 22 undefined ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN S.Number * 1.5 ELSE UNDEFINED END")), three(wxT("undefined 33 undefined ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN 7 ELSE UNDEFINED END")), three(wxT("undefined 7 undefined ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN \"seven\" ELSE UNDEFINED END")), three(wxT("undefined seven undefined ")));
	EXPECT_EQ(kinds(wxT("CASE WHEN S.Number = 22 THEN VALUE(Catalog.Goods.EmptyRef) ELSE UNDEFINED END")), three(wxT("undefined empty undefined ")));

	// A reference beside it is walked, compared and asked of as ever.
	const ibString of = wxT("(SELECT S.Number AS N, CASE WHEN S.Basis REFS Document.Receipt THEN S.Good ELSE UNDEFINED END AS C "
		"FROM Document.Sale AS S WHERE S.Number > 20) AS T");
	EXPECT_EQ(Told(wxT("SELECT T.C.Description AS D FROM ") + of + wxT(" WHERE T.C <> UNDEFINED")), ibString(wxT("Coffee")));
	EXPECT_EQ(Told(wxT("SELECT T.N AS D FROM ") + of + wxT(" WHERE T.C = UNDEFINED ORDER BY D")), ibString(wxT("21 23")));
	EXPECT_EQ(Told(wxT("SELECT T.N AS D FROM ") + of + wxT(" INNER JOIN Catalog.Goods AS G ON G.Ref = T.C")), ibString(wxT("22")));
	EXPECT_EQ(Told(wxT("SELECT COUNT(T.N) AS D FROM ") + of + wxT(" GROUP BY T.C ORDER BY D")), ibString(wxT("1 2")));
}

// A CASE answers with what its arms give though none of them is a field: references handed in as parameters, a cut text beside a
// reference, a number beside a text - selected, read a level down, grouped by, folded and compared with (Null, a letter of the
// key, that number's text, and no row at all, with nothing said).
TEST_F(QueryGoodsFix, ACaseHoldsWhatItsArmsGiveThoughNoneIsAField) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::map<ibString, ibValue> given = { { wxT("Tea"), item[wxT("Tea")] }, { wxT("Mug"), item[wxT("Mug")] }, { wxT("Paper"), paper[wxT("R1")] } };
	const auto told = [&](const ibString& expr) {
		ibString out;
		for (const ibString& text : { wxT("SELECT S.Number AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20 ORDER BY N"),
				wxT("SELECT T.N AS N, T.D AS D FROM (SELECT S.Number AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20) AS T ORDER BY N"),
				wxT("SELECT SUM(S.Number) AS N, ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number > 20 GROUP BY S.Number, ") + expr + wxT(" ORDER BY N") }) {
			out << (out.IsEmpty() ? wxT("") : wxT("| "));
			for (const std::map<ibString, ibValue>& row : Walked(Executed(text, given), { wxT("D") })) {
				const ibValue& value = row.at(wxT("D"));
				out << (value.IsNull() ? ibString(wxT("null")) : value.GetString()) << (IsReference(value.GetClassType()) ? wxT("* ") : wxT(" "));
			}
		}
		return out.ToStdString();
	};
	const auto three = [](const ibString& rows) { return (rows + wxT("| ") + rows + wxT("| ") + rows).ToStdString(); };
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN &Tea ELSE &Mug END")), three(wxT("Mug* Tea* Mug* ")));
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN &Tea END")), three(wxT("null Tea* null ")));
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN \"none\" ELSE &Mug END")), three(wxT("Mug* none Mug* ")));
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN SUBSTRING(\"none\", 1, 2) ELSE S.Good END")), three(wxT("Coffee* no Mug* ")));
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN \"none\" ELSE 5 END")), three(wxT("5 none 5 ")));
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN S.Number + 1 ELSE \"none\" END")), three(wxT("none 23 none ")));
	EXPECT_EQ(told(wxT("CASE WHEN S.Number = 22 THEN S.Number + 1 ELSE 0 END")), three(wxT("0 23 0 "))) << "one type is the field it is";

	const auto rows = [&](const ibString& condition) {
		return Walked(Executed(wxT("SELECT S.Number AS N FROM Document.Sale AS S WHERE S.Number > 20 AND ") + condition, given), { wxT("N") }).size();
	};
	EXPECT_EQ(rows(wxT("CASE WHEN S.Number = 22 THEN &Tea ELSE &Mug END = &Mug")), 2u);
	EXPECT_EQ(rows(wxT("CASE WHEN S.Number = 22 THEN &Tea ELSE &Mug END <> &Mug")), 1u);
	EXPECT_EQ(rows(wxT("CASE WHEN S.Number = 22 THEN &Tea ELSE &Paper END = &Paper")), 2u) << "of two kinds";

	// …and a fold folds it as it folds a column that holds it: by the order of its kind, which is the description.
	const auto folded = [&](const ibString& fold) {
		const std::vector<std::map<ibString, ibValue>> one = Walked(Executed(wxT("SELECT ") + fold + wxT(" AS X FROM Document.Sale AS S WHERE S.Number > 20"), given), { wxT("X") });
		return one.size() == 1 ? one[0].at(wxT("X")).GetString().ToStdString() : std::string("no one row");
	};
	EXPECT_EQ(folded(wxT("MAX(CASE WHEN S.Number = 22 THEN &Tea ELSE &Mug END)")), "Tea");
	EXPECT_EQ(folded(wxT("MIN(CASE WHEN S.Number = 22 THEN &Tea ELSE &Mug END)")), "Mug");
	EXPECT_EQ(folded(wxT("MIN(CASE WHEN S.Number = 22 THEN &Tea ELSE S.Good END)")), "Coffee");
	EXPECT_EQ(folded(wxT("MAX(ISNULL(S.Good, &Tea))")), "Mug");
	EXPECT_EQ(folded(wxT("COUNT(DISTINCT CASE WHEN S.Number = 22 THEN &Tea ELSE &Mug END)")), "2");
	EXPECT_EQ(folded(wxT("COUNT(DISTINCT CASE WHEN S.Number = 22 THEN S.Good END)")), "1");
	EXPECT_EQ(folded(wxT("MAX(CASE WHEN S.Number = 22 THEN S.Number ELSE 0 END)")), "22") << "a number is folded where it stands";
}

// A TABLE IS WALKED BY PORTIONS PAST THE LAST REFERENCE - `SELECT FIRST n … WHERE Ref > &Last ORDER BY Ref` - and every row is met
// once: the comparison stands in the order the sort takes, the kind's. By a column of its own, through a reference another table
// holds, and backwards. By the key alone most of the rows were passed over with nothing said.
TEST_F(QueryGoodsFix, PortionsPastAReferenceMeetEveryRowOnce) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto walked = [&](const ibString& select, const ibString& from, const ibString& field, bool back = false) {
		std::vector<std::string> met;
		ibValue last;
		for (int turn = 0; turn < 40; ++turn) {
			const std::vector<std::map<ibString, ibValue>> portion = Walked(Executed(wxT("SELECT FIRST 2 ") + select + wxT(" AS R FROM ") + from
				+ (last.IsEmpty() ? wxT("") : wxT(" WHERE ") + field + (back ? wxT(" < ") : wxT(" > ")) + wxT("&Last")) + wxT(" ORDER BY ") + field
				+ (back ? wxT(" DESC") : wxT("")), { { wxT("Last"), last } }), { wxT("R") });
			if (portion.empty())
				break;
			for (const std::map<ibString, ibValue>& row : portion)
				met.push_back(row.at(wxT("R")).GetString().ToStdString());
			last = portion.back().at(wxT("R"));
		}
		return met;
	};
	const auto whole = [&](const ibString& from, bool back = false) {
		std::vector<std::string> all;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(wxT("SELECT G.Ref AS R FROM ") + from + wxT(" AS G ORDER BY G.Ref") + (back ? wxT(" DESC") : wxT(""))), { wxT("R") }))
			all.push_back(row.at(wxT("R")).GetString().ToStdString());
		return all;
	};
	EXPECT_GT(whole(wxT("Catalog.Goods")).size(), 3u);
	EXPECT_EQ(walked(wxT("G.Ref"), wxT("Catalog.Goods AS G"), wxT("G.Ref")), whole(wxT("Catalog.Goods")));
	EXPECT_EQ(walked(wxT("G.Ref"), wxT("Catalog.Goods AS G"), wxT("G.Ref"), true), whole(wxT("Catalog.Goods"), true));
	EXPECT_EQ(walked(wxT("G.Ref"), wxT("Document.Sale AS G"), wxT("G.Ref")), whole(wxT("Document.Sale")));

	// …through a reference: the goods sold, each once, past the last one met, and what names none first of all.
	EXPECT_EQ(walked(wxT("DISTINCT S.Good"), wxT("Document.Sale AS S"), wxT("S.Good")), (std::vector<std::string>{ "", "Coffee", "Mug" }));
	EXPECT_EQ(Walked(Executed(wxT("SELECT S.Number AS N FROM Document.Sale AS S WHERE S.Number > 20 AND S.Good BETWEEN &From AND &To"),
		{ { wxT("From"), item[wxT("Coffee")] }, { wxT("To"), item[wxT("Mug")] } }), { wxT("N") }).size(), 3u);
	EXPECT_EQ(Walked(Executed(wxT("SELECT S.Number AS N FROM Document.Sale AS S LEFT JOIN Catalog.Goods AS G ON G.Ref = S.Good WHERE S.Number > 20 AND S.Good > &From"),
		{ { wxT("From"), item[wxT("Coffee")] } }), { wxT("N") }).size(), 1u) << "over a join";
}

// DOCUMENTS ARE COMPARED BY THEIR MOMENT, whatever kinds they are — the date, then the kind, then the key — in memory as the base
// sorts them.
// The kind led in memory: every sale stood before every receipt, whenever each was made (2026-12-31).
TEST_F(QueryGoodsFix, DocumentsOfTwoKindsAreComparedByTheirMoment) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<ibValue> byDate = { paper[wxT("R1")], paper[wxT("S1")], paper[wxT("S2")], paper[wxT("S3")] };
	for (const ibValue& one : byDate)
		EXPECT_FALSE(one.GetString().IsEmpty());   // told what it says, its date with it: a comparison asks a session's batch, and there is none here
	for (size_t i = 0; i < byDate.size(); ++i)
		for (size_t j = 0; j < byDate.size(); ++j)
			EXPECT_EQ(byDate[i].CompareValueLS(byDate[j]) < 0, i < j) << i << " and " << j;

	const std::vector<std::map<ibString, ibValue>> sorted = Walked(Executed(wxT("SELECT S.Basis AS B FROM Document.Sale AS S "
		"WHERE S.Number > 21 ORDER BY S.Basis")), { wxT("B") });
	ASSERT_EQ(sorted.size(), 2u);
	EXPECT_TRUE(sorted[0].at(wxT("B")).CompareValueEQ(paper[wxT("R1")]));
	EXPECT_TRUE(sorted[1].at(wxT("B")).CompareValueEQ(paper[wxT("S1")]));
}

// A WALK THAT REACHED NOTHING IS NULL, WHOEVER READS IT: selected, compared, folded, grouped by, asked by ISNULL, beside a join, a level
// down and over rows handed in. A selection padded it with the field's empty value and the others did not: one field was `= ""`
// and IS NULL at once (2026-12-31).
TEST_F(QueryGoodsFix, AWalkThatReachedNothingIsNullWhoeverReadsIt) {
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	const ibSourceMetaDataScope application(cfg.get());
	const ibString from = wxT(" FROM Catalog.Goods AS G"), roots = wxT(" WHERE G.Parent = VALUE(Catalog.Goods.EmptyRef)");
	EXPECT_EQ(Told(wxT("SELECT G.Parent.Description AS D") + from + roots), ibString(wxT("NULL NULL")));
	EXPECT_EQ(Told(wxT("SELECT G.Parent.Description AS D") + from + wxT(" LEFT JOIN Catalog.Goods AS J ON J.Ref = G.Ref") + roots), ibString(wxT("NULL NULL")));
	EXPECT_EQ(Told(wxT("SELECT T.D AS D FROM (SELECT G.Parent.Description AS D") + from + roots + wxT(") AS T")), ibString(wxT("NULL NULL")));
	EXPECT_EQ(Told(wxT("SELECT ISNULL(G.Parent.Description, \"none\") AS D") + from + roots), ibString(wxT("none none")));
	EXPECT_EQ(Told(wxT("SELECT CASE WHEN G.Parent.Description = \"\" THEN \"empty\" ELSE \"other\" END AS D") + from + roots), ibString(wxT("other other")));
	EXPECT_EQ(Told(wxT("SELECT G.Parent.Description AS D") + from + roots + wxT(" GROUP BY G.Parent.Description")), ibString(wxT("NULL")));
	EXPECT_EQ(Told(wxT("SELECT MAX(G.Parent.Description) AS D") + from + roots), ibString(wxT("NULL")));
	EXPECT_EQ(RowsOf(wxT("SELECT G.Ref AS R") + from + roots + wxT(" AND G.Parent.Description = \"\"")), 0);
	EXPECT_EQ(RowsOf(wxT("SELECT G.Ref AS R") + from + roots + wxT(" AND G.Parent.Description IS NULL")), 2);
	// …and in rows copied into the base in memory, where a NULL was written as the field's empty value: a condition carried a level down
	// under a grouping found no row it finds without one.
	const ibString unknown = wxT(" WHERE CASE WHEN J.Parent.Description = \"x\" THEN 1 WHEN NOT (J.Parent.Description = \"x\") THEN 2 ELSE 3 END = 3");
	const ibString beside = wxT(" LEFT JOIN Catalog.Goods AS J ON J.Ref = G.Ref");
	EXPECT_EQ(RowsOf(wxT("SELECT G.Ref AS R") + from + beside + unknown), 2);
	EXPECT_EQ(RowsOf(wxT("SELECT G.Ref AS R, COUNT(*) AS N") + from + beside + unknown + wxT(" GROUP BY G.Ref")), 2);
	// …of a kind that has no such field, and of no document at all: the sales by what they are based on.
	EXPECT_EQ(Told(wxT("SELECT S.Basis.Price AS D FROM Document.Sale AS S WHERE S.Number > 20 ORDER BY S.Number")), ibString(wxT("NULL NULL 21.5")));

	// Rows handed in, whose every reference is empty: the tables further on are named by the statement all the same.
	ibValue table;
	ibValue answer = Executed(wxT("SELECT G.Ref AS Ref, G.Parent AS Parent") + from + roots);
	ASSERT_TRUE(answer.CallAsFunc(answer.FindMethod(wxT("Unload")), table, nullptr, 0));
	EXPECT_EQ(Told(wxT("SELECT T.Parent.Parent.Description AS D FROM &T AS T"), { { wxT("T"), table } }), ibString(wxT("NULL NULL")));
}

// ⭐ A TABLE A QUERY UNLOADED ANSWERS THE NEXT ONE AS THE QUERY DID: NULL stands beside the type of each of its columns, and a text was
// taken for a value of two types - a plus over it counted, and answered 0.
TEST_F(QueryGoodsFix, AnUnloadedTableHandedInIsReadByItsColumnsOwnTypes) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString fields = wxT("SELECT S.Description + \"!\" AS D, S.Parent.Description + \"!\" AS W FROM ");
	ibValue table;
	ibValue answer = Executed(wxT("SELECT G.Description AS Description, G.Parent AS Parent FROM Catalog.Goods AS G"));
	ASSERT_TRUE(answer.CallAsFunc(answer.FindMethod(wxT("Unload")), table, nullptr, 0));
	for (const wxChar* column : { wxT("D"), wxT("W") }) {
		const ibString base = Told(fields + wxT("Catalog.Goods AS S ORDER BY S.Description"), {}, column);
		EXPECT_FALSE(base.IsEmpty()) << column;
		EXPECT_EQ(Told(fields + wxT("&T AS S ORDER BY S.Description"), { { wxT("T"), table } }, column), base) << column;
	}
}

// A LIST'S HEADING OF NO VALUE OPENS ONTO THE ROWS THAT HAVE NONE, and the one of an empty value onto those that hold it: the scope of a
// NULL key is IS NULL, through one reference and in a filter's line alike.
TEST_F(QueryGoodsFix, AHeadingOfNoValueHoldsTheRowsThatHaveNone) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto opened = [&](const ibValue& key, bool asLine) {
		ibDataDBComposer composer;
		composer.SetMetaData(cfg.get());
		composer.FromText(wxT("SELECT G.Ref AS Ref, G.Parent AS Parent FROM Catalog.Goods AS G"), { wxT("Ref") });
		composer.Select(wxT("Ref"));
		if (asLine)
			composer.UserSettings().m_filter.Append(wxT("Parent.Description"), ibComparisonKind_Equal, ibStoreValue(key));
		else
			composer.ScopeTo(wxT("Parent.Description"), wxT("="), key);
		std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
		bool hasTotals = false;
		ibDataQueryResult rows = composer.Execute(schema, hasTotals);
		int count = 0;
		while (rows.Next())
			++count;
		return count;
	};
	for (const bool asLine : { false, true }) {
		EXPECT_EQ(opened(ibValue(ibValueTypes::TYPE_NULL), asLine), 2) << asLine;
		EXPECT_EQ(opened(ibValue(ibString()), asLine), 0) << asLine;
	}
}

// A VALUE KEEPS ITS DECIMALS BESIDE A WHOLE NUMBER, whichever stands first and however far down it is read: 8137.5 beside a count of
// days came up from a nested query as 8138 (2026-12-31). …And a day beside a moment, its time.
TEST_F(QueryGoodsFix, AValueKeepsItsDecimalsBesideAWholeNumber) {
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	const ibSourceMetaDataScope application(cfg.get());
	const ibString sold = wxT(" FROM Document.Sale AS S WHERE S.Number > 20"), prices = wxT("21.5 22.5 23.5");
	for (const ibString& expr : { ibString(wxT("CASE WHEN S.Number = 0 THEN S.Number ELSE S.Price END")), ibString(wxT("ISNULL(S.Price, S.Number)")),
			ibString(wxT("CASE WHEN S.Number = 0 THEN 1 ELSE S.Price END")) }) {
		EXPECT_EQ(Told(wxT("SELECT ") + expr + wxT(" AS D") + sold + wxT(" ORDER BY D")), prices) << expr;
		EXPECT_EQ(Told(wxT("SELECT T.D AS D FROM (SELECT ") + expr + wxT(" AS D") + sold + wxT(") AS T ORDER BY D")), prices) << expr;
		EXPECT_EQ(Told(wxT("SELECT ") + expr + wxT(" AS D INTO Kept") + sold + wxT("; SELECT K.D AS D FROM Kept AS K ORDER BY D")), prices) << expr;
	}
	EXPECT_EQ(Told(wxT("SELECT T.D AS D FROM (SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number = 21 "
		"UNION ALL SELECT S.Price FROM Document.Sale AS S WHERE S.Number > 21) AS T ORDER BY D")), ibString(wxT("21 22.5 23.5")));
}

// A SELECT INSIDE AN EXPRESSION IS READ BY THE SAME RULES WHEREVER IT STANDS: a comparison of two walks in `IN (SELECT …)` was answered
// in a WHERE and refused in a CASE among the fields.
TEST_F(QueryGoodsFix, ASelectInsideAnExpressionIsReadAlikeInEveryClause) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString in = wxT("S.Ref IN (SELECT Z.Ref FROM Document.Sale AS Z WHERE Z.Good.Parent.Description > Z.Good.Description)");   // Drinks > Coffee, Cups < Mug
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 20 AND ") + in + wxT(" ORDER BY D")), ibString(wxT("21 22")));
	EXPECT_EQ(Told(wxT("SELECT S.Number AS N, CASE WHEN ") + in + wxT(" THEN 1 ELSE 2 END AS D FROM Document.Sale AS S WHERE S.Number > 20 ORDER BY N")),
		ibString(wxT("1 1 2")));
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 20 ORDER BY CASE WHEN ") + in + wxT(" THEN 2 ELSE 1 END, D")),
		ibString(wxT("23 21 22")));
}

// A DAY IN AN EXPRESSION IS THE MOMENT IT BEGINS: its end is the last second of it, and it stands in a CASE beside a date and time.
// The end came out as the beginning, and what happened that day was out of it; Firebird refused the CASE (2026-12-31).
TEST_F(QueryGoodsFix, ADayInAnExpressionIsTheMomentItBegins) {
	const ibSourceMetaDataScope application(cfg.get());
	const auto one = [&](const ibString& expr) {
		const std::vector<std::map<ibString, ibValue>> rows = Walked(Executed(wxT("SELECT ") + expr + wxT(" AS D FROM Document.Sale AS S WHERE S.Number = 21")), { wxT("D") });
		return rows.size() == 1 ? rows[0].at(wxT("D")).GetDate() : ibDateTime();
	};
	EXPECT_EQ(one(wxT("ENDOFPERIOD(S.Day, Day)")), ibDateTime(2025, 8, 21, 23, 59, 59));
	EXPECT_EQ(one(wxT("ENDOFPERIOD(DATEADD(S.Day, Day, 1), Day)")), ibDateTime(2025, 8, 22, 23, 59, 59));
	// …and its answer says it has a time: a table's column of the field's own type cut it to midnight.
	for (const wxChar* moved : { wxT("ENDOFPERIOD(S.Day, Day)"), wxT("DATEADD(S.Day, Hour, 5)") }) {
		std::vector<ibQueryLowering::ibQueryOutputColumn> described;
		ibQueryLowering::DescribeOutput(*ibQueryParser().Parse(ibString(wxT("SELECT ")) + moved + wxT(" AS D FROM Document.Sale AS S")), {}, described);
		ASSERT_EQ(described.size(), 1u);
		EXPECT_EQ(described[0].m_type.GetDateFraction(), ibDateFractions::ibDateFractions_DateTime);
	}
	EXPECT_EQ(one(wxT("CASE WHEN S.Number = 0 THEN S.Day ELSE S.Date END")), ibDateTime(2025, 8, 21, 12, 0, 0));
	EXPECT_EQ(one(wxT("ISNULL(S.Day, S.Date)")), ibDateTime(2025, 8, 21));
	EXPECT_EQ(RowsOf(wxT("SELECT S.Ref AS R FROM Document.Sale AS S WHERE S.Number > 20 AND S.Date <= ENDOFPERIOD(S.Day, Day)")), 3);
	// A constant moved, and the empty date moved back: the first day there is, and no refusal of the whole query.
	EXPECT_EQ(one(wxT("DATEADD(DATETIME(2026, 3, 1), Month, 1)")), ibDateTime(2026, 4, 1));
	EXPECT_EQ(one(wxT("DATEADD(DATETIME(1, 1, 1), Day, -1)")), ibDateTime());
	EXPECT_EQ(one(wxT("DATEADD(DATETIME(1, 1, 1), Month, 1)")), ibDateTime(1, 2, 1));
}

namespace {

// …and a sale carries a mark: a text or a good, or nothing at all.
struct QueryMarkFix : QueryGoodsFix {
	ibValueMetaObjectAttribute* mark = nullptr;
	void FillApplication(ibValueMetaObjectApplication* root) override {
		QueryGoodsFix::FillApplication(root);
		mark = Attribute(sale, wxT("Mark"), g_valueStringCLSID);
		mark->GetTypeDesc().AppendMetaType(reference_to_clsid(goods->GetAppMetaId(), clsid_metaclass(goods->GetClassType())));
	}
	void NewMarked(int number, const ibValue& on, const ibValue& marked) {
		ibDataQueryBuilder q;
		q.From(sale->GetQueryable());
		q.SetValue(sale->GetDataReference()->GetQueryColumn(), ibValue(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId(), ibGuid(ibGuid::newGuid()))));
		q.SetValue(sale->GetDocumentDate()->GetQueryColumn(), ibValue(ibDateTime(2025, 9, number - 30, 12, 0, 0)));
		q.SetValue(sale->GetDocumentNumber()->GetQueryColumn(), ibValue(ibNumber(number)));
		q.SetValue(good[0]->GetQueryColumn(), item[wxT("Coffee")]);
		q.SetValue(basis->GetQueryColumn(), on);
		q.SetValue(mark->GetQueryColumn(), marked);
		EXPECT_TRUE(q.Insert()) << number;
	}
};

} // namespace

// ⭐ UNDEFINED IS A VALUE, AND EQUAL TO ITSELF between two columns as beside a constant: written with a NULL key it met no row,
// its own among them, while `= UNDEFINED` found it and a UNION laid two such rows into one. An empty reference of a type is
// another value, of any other type and of UNDEFINED alike.
TEST_F(QueryMarkFix, UndefinedMeetsItselfBetweenTwoColumns) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibValue noReceipt(ibValueReferenceDataObject::Create(cfg.get(), receipt->GetAppMetaId()));
	const ibValue noSale(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId()));
	const ibValue noGood(ibValueReferenceDataObject::Create(cfg.get(), goods->GetAppMetaId()));
	NewMarked(31, ibValue(), ibValue());
	NewMarked(32, noReceipt, ibValue(ibString(wxT("x"))));
	NewMarked(33, noSale, ibValue(ibString()));
	NewMarked(34, paper[wxT("R1")], noGood);
	NewMarked(35, paper[wxT("S1")], item[wxT("Tea")]);

	const ibString all = wxT("31 32 33 34 35");
	for (const ibString& field : { ibString(wxT("Basis")), ibString(wxT("Mark")) }) {
		const ibString own = wxT("S.") + field + wxT(" = O.") + field;
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S INNER JOIN Document.Sale AS O ON ") + own
			+ wxT(" WHERE S.Number > 30 AND O.Number > 30 ORDER BY D")), all) << field;
		EXPECT_EQ(Told(wxT("SELECT O.Number AS D FROM Document.Sale AS S LEFT JOIN Document.Sale AS O ON S.Number = O.Number AND ") + own
			+ wxT(" WHERE S.Number > 30 ORDER BY S.Number")), all) << field;
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND S.") + field + wxT(" = S.") + field + wxT(" ORDER BY D")), all) << field;
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S INNER JOIN Document.Sale AS O ON S.Number < O.Number AND ") + own
			+ wxT(" WHERE S.Number > 30 ORDER BY D")), ibString()) << field;
		const ibString later = wxT("(SELECT O.") + field + wxT(" FROM Document.Sale AS O WHERE O.Number > 32)");
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND S.") + field + wxT(" IN ") + later + wxT(" ORDER BY D")),
			ibString(wxT("33 34 35"))) << field;
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND NOT S.") + field + wxT(" IN ") + later + wxT(" ORDER BY D")),
			ibString(wxT("31 32"))) << field;
		// …a value, so no NULL, and asked for by its name.
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND S.") + field + wxT(" IS NULL")), ibString()) << field;
		EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND S.") + field + wxT(" = UNDEFINED")), ibString(wxT("31"))) << field;
	}
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND S.Basis = VALUE(Document.Receipt.EmptyRef)")), ibString(wxT("32")));
	EXPECT_EQ(Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 AND S.Mark = VALUE(Catalog.Goods.EmptyRef)")), ibString(wxT("34")));
}

// ⭐ TWO REFERENCES ARE PUT IN ORDER AS A SORT PUTS THEM, field against field as field against a parameter: documents by their dates,
// goods by their descriptions, an empty reference before every other. Compared by the bare keys they stood in no order at all, and
// half the pairs were missing with nothing said. (Nine documents entered against their dates: keys are random, and few of them
// agree with the dates by luck.)
TEST_F(QueryMarkFix, TwoReferencesAreComparedAsTheyAreSorted) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibValue noSale(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId()));
	for (int number = 39; number >= 31; --number)
		NewMarked(number, number == 35 ? noSale : paper[number % 2 ? wxT("S1") : wxT("S3")], item[number < 35 ? wxT("Tea") : wxT("Mug")]);

	const ibString sales = wxT(" FROM Document.Sale AS A "), other = wxT("Document.Sale AS B"), late = wxT("(SELECT S.Ref AS Ref, S.Number AS Number FROM Document.Sale AS S WHERE S.Number > 30)");
	const ibString counted = wxT("SELECT COUNT(*) AS D FROM ") + late + wxT(" AS A ");
	const auto one = [](int rows) { return ibString::Format(wxT("%d"), rows); };
	// Of nine, 36 pairs stand one before the other - whichever clause says it, and whichever way round.
	EXPECT_EQ(Told(counted + wxT("INNER JOIN ") + late + wxT(" AS B ON B.Ref < A.Ref")), one(36));
	EXPECT_EQ(Told(counted + wxT("INNER JOIN ") + late + wxT(" AS B ON B.Ref <= A.Ref")), one(45));
	EXPECT_EQ(Told(counted + wxT("INNER JOIN ") + late + wxT(" AS B ON A.Ref > B.Ref AND A.Number >= B.Number")), one(36));
	EXPECT_EQ(Told(counted + wxT("INNER JOIN ") + late + wxT(" AS B ON A.Ref > B.Ref AND A.Number <= B.Number")), one(0));
	EXPECT_EQ(Told(counted + wxT(", ") + late + wxT(" AS B WHERE B.Ref < A.Ref")), one(36));
	EXPECT_EQ(Told(counted + wxT(", ") + late + wxT(" AS B WHERE NOT B.Ref >= A.Ref")), one(36));
	EXPECT_EQ(Told(wxT("SELECT SUM(CASE WHEN B.Ref < A.Ref THEN 1 ELSE 0 END) AS D FROM ") + late + wxT(" AS A, ") + late + wxT(" AS B")), one(36));
	// …an outer join keeps the first of them, which nothing stands before.
	EXPECT_EQ(Told(counted + wxT("LEFT JOIN ") + late + wxT(" AS B ON B.Ref < A.Ref")), one(37));
	EXPECT_EQ(Told(wxT("SELECT A.Number AS D FROM ") + late + wxT(" AS A LEFT JOIN ") + late + wxT(" AS B ON B.Ref < A.Ref WHERE B.Ref IS NULL")), one(31));
	EXPECT_EQ(Told(wxT("SELECT A.Number AS D FROM ") + late + wxT(" AS A LEFT JOIN ") + late + wxT(" AS B ON A.Number <> B.Number AND A.Ref < B.Ref WHERE B.Ref IS NULL")), one(39));

	// Through a reference: every basis is dated before the sale that names it, and none is before them all.
	EXPECT_EQ(Told(wxT("SELECT A.Number AS D") + sales + wxT("WHERE A.Number > 30 AND A.Basis < A.Ref ORDER BY D")), ibString(wxT("31 32 33 34 35 36 37 38 39")));
	EXPECT_EQ(Told(wxT("SELECT A.Number AS D") + sales + wxT("WHERE A.Number > 30 AND A.Ref <= A.Basis")), ibString());
	EXPECT_EQ(Told(wxT("SELECT COUNT(*) AS D") + sales + wxT("LEFT JOIN ") + other + wxT(" ON B.Number = A.Number AND B.Basis < A.Ref WHERE A.Number > 30 AND B.Ref IS NULL")), one(0));
	EXPECT_EQ(Told(wxT("SELECT COUNT(*) AS D") + sales + wxT("LEFT JOIN ") + other + wxT(" ON B.Number = A.Number AND B.Basis > A.Ref WHERE A.Number > 30 AND B.Ref IS NULL")), one(9));
	// (S1 is dated before S3, and none before S1.)
	EXPECT_EQ(Told(wxT("SELECT A.Number AS N, B.Number AS D") + sales + wxT("INNER JOIN ") + other
		+ wxT(" ON A.Basis < B.Basis WHERE A.Number IN (31, 35) AND B.Number IN (32, 33, 35) ORDER BY N, D")), ibString(wxT("32 32 33")));

	// Goods, by what they are called.
	EXPECT_EQ(Told(wxT("SELECT B.Description AS D FROM Catalog.Goods AS A INNER JOIN Catalog.Goods AS B ON B.Ref > A.Ref WHERE A.Description = \"Cups\" ORDER BY D")),
		ibString(wxT("Drinks Mug Tea")));
	// Written out by hand it is that already, and a comparison with a parameter agrees.
	EXPECT_EQ(Told(wxT("SELECT COUNT(*) AS D") + sales + wxT(", ") + other + wxT(" WHERE A.Number > 30 AND B.Number > 30 AND (B.Date < A.Date OR (B.Date = A.Date AND B.Ref < A.Ref))")), one(36));
	EXPECT_EQ(Told(wxT("SELECT A.Number AS D") + sales + wxT("WHERE A.Ref < &S3 AND A.Number > 20 ORDER BY D"), { { wxT("S3"), paper[wxT("S3")] } }), ibString(wxT("21 22")));
}

namespace {

// …and a sale keeps an identifier another system gave it, beside a field that is one or a number.
struct QueryGuidFix : QueryGoodsFix {
	ibValueMetaObjectAttribute* key = nullptr;
	ibValueMetaObjectAttribute* mixed = nullptr;
	void FillApplication(ibValueMetaObjectApplication* root) override {
		QueryGoodsFix::FillApplication(root);
		key = Attribute(sale, wxT("Key"), g_valueGuidCLSID);
		mixed = Attribute(sale, wxT("Mixed"), g_valueGuidCLSID);
		mixed->GetTypeDesc().AppendMetaType(g_valueNumberCLSID);
	}
	void NewKeyed(int number, const ibValue& given, const ibValue& either) {
		ibDataQueryBuilder q;
		q.From(sale->GetQueryable());
		q.SetValue(sale->GetDataReference()->GetQueryColumn(), ibValue(ibValueReferenceDataObject::Create(cfg.get(), sale->GetAppMetaId(), ibGuid(ibGuid::newGuid()))));
		q.SetValue(sale->GetDocumentDate()->GetQueryColumn(), ibValue(ibDateTime(2025, 9, number - 30, 12, 0, 0)));
		q.SetValue(sale->GetDocumentNumber()->GetQueryColumn(), ibValue(ibNumber(number)));
		q.SetValue(good[0]->GetQueryColumn(), item[wxT("Coffee")]);
		q.SetValue(key->GetQueryColumn(), given);
		q.SetValue(mixed->GetQueryColumn(), either);
		EXPECT_TRUE(q.Insert()) << number;
	}
};

} // namespace

// ⭐ AN IDENTIFIER IS A FIELD'S OWN VALUE: kept as sixteen bytes, found, linked, sorted and grouped by the base, and read back the
// identifier it is. An empty one is empty, never one somebody made.
TEST_F(QueryGuidFix, AnIdentifierIsKeptFoundAndSorted) {
	const ibSourceMetaDataScope application(cfg.get());
	const wxChar* const texts[] = { wxT("30000000-0000-0000-0000-0000000000aa"), wxT("10000000-0000-0000-0000-0000000000bb"), wxT("20000000-0000-0000-0000-0000000000cc") };
	const auto guid = [](const ibString& text) { return ibValue(new ibValueGuid(ibGuid(text))); };
	const ibValue none(new ibValueGuid());
	NewKeyed(31, guid(texts[0]), guid(texts[1]));
	NewKeyed(32, guid(texts[1]), ibValue(ibNumber(7)));
	NewKeyed(33, guid(texts[2]), guid(texts[2]));
	NewKeyed(34, none, ibValue());

	const std::map<ibString, ibValue> given = { { wxT("A"), guid(texts[0]) }, { wxT("B"), guid(texts[1]) }, { wxT("None"), none } };
	const auto told = [&](const ibString& rest) { return Told(wxT("SELECT S.Number AS D FROM Document.Sale AS S WHERE S.Number > 30 ") + rest, given); };
	EXPECT_EQ(told(wxT("AND S.Key = &A")), ibString(wxT("31")));
	EXPECT_EQ(told(wxT("AND S.Key <> &A ORDER BY D")), ibString(wxT("32 33 34")));
	EXPECT_EQ(told(wxT("AND S.Key IN (&A, &B) ORDER BY D")), ibString(wxT("31 32")));
	EXPECT_EQ(told(wxT("AND S.Key = &None")), ibString(wxT("34")));
	EXPECT_EQ(told(wxT("ORDER BY S.Key")), ibString(wxT("34 32 33 31")));
	EXPECT_EQ(told(wxT("AND S.Mixed = &B")), ibString(wxT("31")));
	EXPECT_EQ(told(wxT("AND S.Mixed = 7")), ibString(wxT("32")));
	EXPECT_EQ(Told(wxT("SELECT A.Number AS D FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON A.Key = B.Mixed WHERE A.Number > 30 AND B.Number > 30 ORDER BY D")), ibString(wxT("32 33")));
	EXPECT_EQ(Told(wxT("SELECT COUNT(DISTINCT S.Key) AS D FROM Document.Sale AS S WHERE S.Number > 30")), ibString(wxT("4")));
	// Read back whole, from the base and from a table filled of it.
	for (const wxChar* text : { wxT("SELECT S.Key AS D FROM Document.Sale AS S WHERE S.Number = 31"),
			wxT("SELECT S.Key AS K INTO T FROM Document.Sale AS S WHERE S.Number = 31; SELECT T.K AS D FROM T AS T") }) {
		const std::vector<std::map<ibString, ibValue>> rows = Walked(Executed(text), { wxT("D") });
		ASSERT_EQ(rows.size(), 1u) << text;
		EXPECT_EQ(rows[0].at(wxT("D")).GetClassType(), g_valueGuidCLSID) << text;
		EXPECT_EQ(rows[0].at(wxT("D")).GetString(), ibString(texts[0])) << text;
	}

	// The empty value of the type, a text brought to it, and what a field lets be typed.
	EXPECT_TRUE(key->CreateValue().IsEmpty());
	EXPECT_EQ(key->CreateValue().GetClassType(), g_valueGuidCLSID);
	// …and whoever asks the application for a value of the type gets the empty one, where a script's `New Guid` gets one just made.
	EXPECT_TRUE(key->GetMetaData()->CreateObject(g_valueGuidCLSID).IsEmpty());
	EXPECT_FALSE(ibValue::CreateObject(g_valueGuidCLSID).IsEmpty());
	EXPECT_TRUE(key->AdjustValue(ibValue()).IsEmpty());
	EXPECT_EQ(key->AdjustValue(ibValue(ibString(texts[2]))).GetString(), ibString(texts[2]));
	EXPECT_THROW(key->AdjustValue(ibValue(ibString(wxT("no identifier")))), ibCoreException);
	ibInputMask mask;
	ASSERT_TRUE(ibInputMask::FromTypeDesc(key->GetTypeDesc(), mask));
	EXPECT_EQ(mask.Apply(texts[1]), ibString(texts[1]));
	std::vector<ibValue> found;
	EXPECT_TRUE(none.FindValue(texts[1], ibChoiceCondition(), found));
	EXPECT_FALSE(none.FindValue(wxT("zz000000-0000-0000-0000-000000000000"), ibChoiceCondition(), found));
}

// THE REFERENCE ITSELF IS A FIELD OF ANY REFERENCE, whichever document the row holds (#1034); a column of a temporary table filled
// by a CASE over references is walked as the reference it is (#1002); and a level whose key is computed to an empty reference
// is headed by that reference, not by NULL (#1032).
TEST_F(QueryGoodsFix, AComputedOrMixedReferenceIsAReferenceWhereverItIsRead) {
	const ibSourceMetaDataScope application(cfg.get());
	const std::vector<std::map<ibString, ibValue>> own = Walked(Executed(wxT("SELECT S.Number AS N, S.Basis.Ref AS R FROM Document.Sale AS S "
		"WHERE S.Number > 21 ORDER BY N")), { wxT("R") });
	ASSERT_EQ(own.size(), 2u);
	EXPECT_TRUE(own[0].at(wxT("R")).CompareValueEQ(paper[wxT("R1")]));
	EXPECT_TRUE(own[1].at(wxT("R")).CompareValueEQ(paper[wxT("S1")]));

	EXPECT_EQ(Told(wxT("SELECT S.Number AS N, CASE WHEN S.Number = 22 THEN S.Good ELSE VALUE(Catalog.Goods.EmptyRef) END AS G INTO T FROM Document.Sale AS S "
		"WHERE S.Number > 20; SELECT T.G.Description AS D FROM T WHERE T.G.Description <> \"\"")), ibString(wxT("Coffee")));

	const std::vector<ibValue> groups = RowsUnder(UnloadedBy(Executed(wxT("SELECT CASE WHEN S.Number = 22 THEN S.Good ELSE VALUE(Catalog.Goods.EmptyRef) END AS K, "
		"S.Number AS N FROM Document.Sale AS S WHERE S.Number > 20 TOTALS SUM(N) BY K")), ibSelectKind::ibSelectKind_ByGroups));
	ASSERT_EQ(groups.size(), 2u);
	for (const ibValue& group : groups) {
		EXPECT_TRUE(Field(group, wxT("K")).IsReference()) << Field(group, wxT("N")).GetInteger();
		EXPECT_EQ(Field(group, wxT("K")).IsEmpty(), Field(group, wxT("N")).GetInteger() != 22);
	}
}

// A text that runs is described: its outputs are what a dynamic list over it offers. The list offered none — and said
// nothing — for a comparison in an output whose left side is no field or whose right side is one, a condition in ON
// that names the joined table alone, a CASE standing as the WHERE; the same text ran (#731). On an OUTER join such a
// condition does not run - it filters one side, and in WHERE it would make the join inner: the description refuses it
// with that reason, the one the list's caller is told.
TEST_F(QueryRunFix, WhatRunsIsDescribed) {
	const ibString joined = wxT(" FROM Document.Sale AS S LEFT JOIN (SELECT G.Ref AS Ref, SUM(G.Number) AS Total ")
		wxT("FROM Document.Sale AS G GROUP BY G.Ref) AS T ON T.Ref = S.Ref");
	const std::vector<ibString> texts = {
		wxT("SELECT S.Number AS N, CASE WHEN 0 <> T.Total THEN TRUE ELSE FALSE END AS X") + joined,
		wxT("SELECT S.Number AS N, CASE WHEN T.Total + 1 <> 0 THEN TRUE ELSE FALSE END AS X") + joined,
		wxT("SELECT S.Number AS N, CASE WHEN ISNULL(T.Total, 0) <> 0 THEN TRUE ELSE FALSE END AS X") + joined,
		wxT("SELECT S.Number AS N, (ISNULL(T.Total, 0) <> 0) AS X") + joined,
		wxT("SELECT S.Number AS N, CASE WHEN T.Total > S.Number - 1 THEN 1 ELSE 0 END AS X") + joined,
		wxT("SELECT S.Number AS N, G.Number AS X FROM Document.Sale AS S ")
		wxT("INNER JOIN Document.Sale AS G ON G.Ref = S.Ref AND G.Number = G.Number"),
		wxT("SELECT S.Number AS N, G.Number AS X FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON G.Ref = S.Ref AND G.Number + S.Number > 1"),
		wxT("SELECT S.Number AS N, G.Number AS X FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON G.Number + S.Number > 1"),
		wxT("SELECT S.Number AS N, G.Number AS X FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON G.Number - G.Number = 0"),
		wxT("SELECT S.Number AS N, G.Number AS X FROM Document.Sale AS S LEFT JOIN Document.Sale AS G ON (TRUE = TRUE)"),
		wxT("SELECT S.Number AS N, S.Posted AS X FROM Document.Sale AS S WHERE CASE WHEN S.Posted THEN TRUE ELSE FALSE END"),
	};
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibString& text : texts) {
		const ibQuerySelectPtr select = ibQueryParser().Parse(text);
		ASSERT_NE(nullptr, select) << text;
		std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
		try {
			ibQueryLowering::DescribeOutput(*select, {}, schema);
		}
		catch (const ibCoreException& err) {
			ADD_FAILURE() << text << "\n" << err.GetErrorDescription();
		}
		std::vector<ibString> names;
		for (const ibQueryLowering::ibQueryOutputColumn& column : schema)
			names.push_back(column.m_name);
		EXPECT_EQ((std::vector<ibString>{ wxT("N"), wxT("X") }), names) << text;
		EXPECT_GE(RowsOf(text), 3) << text;
	}

	const ibString outer = wxT("SELECT S.Number AS N, G.Number AS X FROM Document.Sale AS S ")
		wxT("LEFT JOIN Document.Sale AS G ON G.Ref = S.Ref AND G.Number = G.Number");
	const ibQuerySelectPtr select = ibQueryParser().Parse(outer);
	ASSERT_NE(nullptr, select);
	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	ibString refusal;
	try {
		ibQueryLowering::DescribeOutput(*select, {}, schema);
	}
	catch (const ibCoreException& err) {
		refusal = err.GetErrorDescription();
	}
	EXPECT_NE(refusal.Find(wxT("filters ONE side")), wxNOT_FOUND) << refusal.ToStdString();
}

// ⭐ A LEFT JOIN NOTHING READS, BY THE JOINED TABLE'S KEY, IS NOT MADE (query-builder.md § 4.1). Each sale meets at most
// one row of it, and nothing of that row is read, so the rows are the same without it — and the statement sent has no
// JOIN. A composer reads its author's wide query for the few fields a reader picked, and every table joined for a field
// nobody picked was joined all the same.
TEST_F(QueryRunFix, ALeftJoinNothingReadsByItsKeyIsNotMade) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(wxT(
		"SELECT A.Number AS Number FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 0u) << sent;
}

// …but an ON by a field that is no key may meet many rows, and is made.
TEST_F(QueryRunFix, ALeftJoinByAnotherColumnIsMade) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(wxT(
		"SELECT A.Number AS Number FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON B.Number = A.Number")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// …and an INNER join filters, and is made.
TEST_F(QueryRunFix, AnInnerJoinIsMade) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(wxT(
		"SELECT A.Number AS Number FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON B.Ref = A.Ref")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// …and a field of it read anywhere in the statement keeps it: an output, a condition, a sort.
TEST_F(QueryRunFix, ALeftJoinTheStatementReadsIsMade) {
	const ibString joined = wxT(" FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref");
	for (const ibString& text : {
	         wxT("SELECT A.Number AS Number, B.Date AS Later") + joined,
	         wxT("SELECT A.Number AS Number") + joined + wxT(" WHERE B.Posted = TRUE"),
	         wxT("SELECT A.Number AS Number") + joined + wxT(" ORDER BY B.Date") }) {
		long rows = 0;
		const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(text); });
		EXPECT_EQ(rows, 3) << text;
		EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << text << "\n" << sent;
	}
}

// …and so does another join whose ON reads it: B carries C here.
TEST_F(QueryRunFix, ALeftJoinAnotherJoinReadsIsMade) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(wxT(
		"SELECT A.Number AS Number, C.Date AS Later FROM Document.Sale AS A "
		"LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref LEFT JOIN Document.Sale AS C ON C.Ref = B.Ref")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 2u) << sent;
}

// A twin is minted as a table's next reading is met, and one left out mints none: the next reading of the table still
// reads its own columns. C here holds the sale before A's, so a C read through A's columns would show A's number.
TEST_F(QueryRunFix, ALeftOutTwinDoesNotMoveTheNextOne) {
	const ibSourceMetaDataScope application(cfg.get());
	std::vector<std::map<ibString, ibValue>> read;
	const SentToDatabase sent = MeasureSent([&] { read = UnloadedRows(wxT("SELECT A.Number AS N, C.Number AS M "
		"FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref "
		"LEFT JOIN Document.Sale AS C ON A.Number = C.Number + 1 ORDER BY N"), { wxT("N"), wxT("M") }); });
	ASSERT_EQ(read.size(), 3u);
	EXPECT_EQ(read[0].at(wxT("M")).GetType(), ibValueTypes::TYPE_NULL) << "the first sale follows none";
	for (size_t i = 1; i < read.size(); ++i)
		EXPECT_EQ(read[i].at(wxT("M")).GetInteger(), static_cast<int>(i));
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// ⭐ A NESTED SOURCE LOSES THE OUTPUTS ITS READER DOES NOT NAME (query-builder.md § 4.1) — and with them what only they
// read: the sales joined for `Later`, which nobody reads here, are not joined. The rows are the inner's either way.
namespace {
const wxChar* const kSalesWithLater = wxT("SELECT A.Number AS Number, B.Date AS Later FROM Document.Sale AS A ")
                                      wxT("LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref");
}

TEST_F(QueryRunFix, ANestedSourceReadsOnlyTheOutputsItsReaderNames) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(
		ibString(wxT("SELECT T.Number AS Number FROM (")) + kSalesWithLater + wxT(") AS T")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 0u) << sent;
}

// …but one it names stays, and so does the join it reads.
TEST_F(QueryRunFix, ANestedSourceKeepsAnOutputItsReaderNames) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(
		ibString(wxT("SELECT T.Later AS Later FROM (")) + kSalesWithLater + wxT(") AS T")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// DISTINCT counts every output it has: one left out would make other rows alike, so all of them stay.
TEST_F(QueryRunFix, ANestedDistinctKeepsEveryOutput) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(wxT("SELECT T.Number AS Number FROM (SELECT DISTINCT ")
		wxT("A.Number AS Number, B.Date AS Later FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref) AS T")); });
	EXPECT_EQ(rows, 3);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// A UNION's branches line up their outputs by place: one left out of the first would be lined up against another
// branch's next, so every output stays.
TEST_F(QueryRunFix, ANestedUnionKeepsEveryOutput) {
	long rows = 0;
	const SentToDatabase sent = MeasureSent([&] { rows = RowsOf(ibString(wxT("SELECT T.Number AS Number FROM ("))
		+ kSalesWithLater + wxT(" UNION ALL SELECT S.Number, S.Date FROM Document.Sale AS S) AS T")); });
	EXPECT_EQ(rows, 6);
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// An output written with no AS is named by its place (`col1`), and keeps that name when an output before it goes.
TEST_F(QueryRunFix, AnUnnamedOutputKeepsItsNameWhenOneBeforeItGoes) {
	const ibSourceMetaDataScope application(cfg.get());
	const ibString inner = wxT("(SELECT B.Date AS Later, A.Number * 2 FROM Document.Sale AS A ")
		wxT("LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref) AS T");
	const auto twice = [](const std::vector<std::map<ibString, ibValue>>& read) {
		std::vector<int> out;
		for (const std::map<ibString, ibValue>& row : read)
			out.push_back(row.at(wxT("Twice")).GetInteger());
		return out;
	};
	// Nothing left out: this is the name it has.
	EXPECT_EQ((std::vector<int>{ 2, 4, 6 }), twice(UnloadedRows(
		wxT("SELECT T.Later AS L, T.col1 AS Twice FROM ") + inner + wxT(" ORDER BY Twice"), { wxT("Twice") })));
	std::vector<std::map<ibString, ibValue>> read;
	const SentToDatabase sent = MeasureSent([&] { read = UnloadedRows(
		wxT("SELECT T.col1 AS Twice FROM ") + inner + wxT(" ORDER BY Twice"), { wxT("Twice") }); });
	EXPECT_EQ((std::vector<int>{ 2, 4, 6 }), twice(read));
	EXPECT_EQ(Mentions(sent, wxT("JOIN")), 0u) << sent;
}

// A query with TOTALS is read one level down, its levels carried down as outputs only the totals name: B.Date is
// one, and its join stays.
TEST_F(QueryRunFix, ATotalsLevelOverAJoinedColumnKeepsIt) {
	const ibSourceMetaDataScope application(cfg.get());
	SentToDatabase sent;
	EXPECT_NO_THROW(sent = MeasureSent([&] { Executed(wxT("SELECT A.Number AS Number FROM Document.Sale AS A ")
		wxT("LEFT JOIN Document.Sale AS B ON B.Ref = A.Ref TOTALS SUM(Number) BY B.Date")); }));
	EXPECT_GE(Mentions(sent, wxT("JOIN")), 1u) << sent;
}

// ⭐ A READER'S CONDITION ON A NESTED QUERY IS STATED INSIDE IT (query-builder.md § 4.2), and answers as it did over the
// finished rows: over a join; over a fold, where a condition on a figure is one on the groups; and over a LEFT join,
// where it stays a condition after the join — in the joined table it would keep the sale that has nothing joined.
TEST_F(QueryRunFix, AReadersConditionOnANestedQueryAnswersAsOverItsRows) {
	EXPECT_EQ(RowsOf(wxT("SELECT T.Number AS Number FROM (SELECT A.Number AS Number, B.Date AS Later FROM Document.Sale AS A ")
		wxT("INNER JOIN Document.Sale AS B ON B.Ref = A.Ref) AS T WHERE T.Number > 1")), 2);
	EXPECT_EQ(RowsOf(wxT("SELECT T.Number AS Number FROM (SELECT A.Number AS Number, SUM(B.Number) AS Total FROM Document.Sale AS A ")
		wxT("INNER JOIN Document.Sale AS B ON B.Ref = A.Ref GROUP BY A.Number) AS T WHERE T.Total > 1 AND T.Number < 3")), 1);
	// the sale before A's is B: none for the first, 1 for the second, 2 for the third — and only the third has one above 1
	EXPECT_EQ(RowsOf(wxT("SELECT T.Number AS Number FROM (SELECT A.Number AS Number, B.Number AS Earlier FROM Document.Sale AS A ")
		wxT("LEFT JOIN Document.Sale AS B ON A.Number = B.Number + 1) AS T WHERE T.Earlier > 1")), 1);
}

// ⭐ A FOLD JOINED TO A TABLE IS PART OF ITS STATEMENT — the sum of a document's lines beside the document, a balance beside an item —
// and reads as it did put together in memory: with a TOP no group reaches it still is. Its keys, the reference among them and one
// under another name, its figures of every kind, the groups a HAVING keeps, the row no group meets (2026-12-27).
TEST_F(QueryRunFix, AFoldBesideATableReadsAsItDoesInMemory) {
	const wxChar* const texts[] = {
		wxT("SELECT S.Number AS N, T.Doc AS A, T.Total AS B FROM Document.Sale AS S LEFT JOIN (SELECT %sG.Ref AS Doc, SUM(G.Number) AS Total FROM Document.Sale AS G WHERE G.Number > 1 GROUP BY G.Ref) AS T ON T.Doc = S.Ref"),
		wxT("SELECT S.Number AS N, T.Last AS A, T.Rows AS B FROM Document.Sale AS S INNER JOIN (SELECT %sG.Ref AS Ref, G.Posted AS Posted, MAX(G.Date) AS Last, COUNT(*) AS Rows FROM Document.Sale AS G GROUP BY G.Ref, G.Posted) AS T ON T.Ref = S.Ref"),
		wxT("SELECT S.Number AS N, T.Total AS A, U.Total AS B FROM Document.Sale AS S LEFT JOIN (SELECT %sG.Number AS Number, SUM(G.Number) AS Total FROM Document.Sale AS G GROUP BY G.Number HAVING SUM(G.Number) > 1) AS T ON T.Number = S.Number ")
			wxT("LEFT JOIN (SELECT G.Ref AS Ref, MIN(G.Number) + 1 AS Total FROM Document.Sale AS G GROUP BY G.Ref) AS U ON U.Ref = S.Ref"),
		wxT("SELECT T.Number AS N, T.Total AS A, T.Average AS B FROM (SELECT %sG.Number AS Number, SUM(G.Number * 2) AS Total, AVG(G.Number) AS Average FROM Document.Sale AS G GROUP BY G.Number) AS T WHERE T.Total > 2"),
		// …a field of the grouping not handed on: a group is told by both, and the join gives a row for each, read or not
		wxT("SELECT S.Number AS N, S.Number AS A, S.Posted AS B FROM Document.Sale AS S LEFT JOIN (SELECT %sG.Posted AS Posted, COUNT(*) AS Rows FROM Document.Sale AS G GROUP BY G.Posted, G.Number) AS T ON T.Posted = S.Posted"),
		// …grouped by fields walked to, a number and a yes-or-no
		wxT("SELECT S.Number AS N, T.Shipped AS A, T.Total AS B FROM Document.Sale AS S LEFT JOIN (SELECT %sG.Ref.Number AS Num, G.Ref.Posted AS Shipped, SUM(G.Number) AS Total FROM Document.Sale AS G GROUP BY G.Ref.Number, G.Ref.Posted) AS T ON T.Num = S.Number"),
		wxT("SELECT T.Num AS N, T.Shipped AS A, COUNT(*) AS B FROM (SELECT %sG.Ref.Number AS Num, G.Ref.Posted AS Shipped, G.Ref.Ref AS Of, MAX(G.Date) AS Last FROM Document.Sale AS G GROUP BY G.Ref.Number, G.Ref.Posted, G.Ref.Ref) AS T GROUP BY T.Num, T.Shipped"),
	};
	const auto rows = [this](const ibString& text) {
		std::multiset<std::string> out;
		for (const std::map<ibString, ibValue>& row : Walked(Executed(text), { wxT("N"), wxT("A"), wxT("B") })) {
			std::string said;
			for (const auto& [name, value] : row)
				said += name.ToStdString() + "=" + (value.IsNull() ? std::string("NULL") : value.GetClassName().ToStdString() + " " + value.GetString().ToStdString()) + "; ";
			out.insert(said);
		}
		return out;
	};
	const ibSourceMetaDataScope application(cfg.get());
	for (const wxChar* text : texts) {
		ibString joined(text), inMemory(text);
		joined.Replace(wxT("%s"), ibString());
		inMemory.Replace(wxT("%s"), wxT("TOP 1000 "));
		const std::multiset<std::string> read = rows(joined);
		EXPECT_FALSE(read.empty()) << joined;
		EXPECT_EQ(read, rows(inMemory)) << joined;
	}
}

// …WHATEVER THE CONDITION AND WHEREVER ITS FIELD COMES FROM: the same nested query with a TOP no row reaches takes no
// condition inside, so it answers what the rows answer — and the two must be one number.
TEST_F(QueryRunFix, EveryConditionAnswersInsideANestedQueryAsOverItsRows) {
	const wxChar* const bodies[] = {
		wxT("A.Number AS N, B.Number AS M FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON B.Ref = A.Ref"),
		wxT("A.Number AS N, B.Number AS M FROM Document.Sale AS A LEFT JOIN Document.Sale AS B ON A.Number = B.Number + 1"),
		wxT("A.Number AS N, SUM(B.Number) AS M FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON B.Ref = A.Ref GROUP BY A.Number"),
		wxT("A.Number AS N, A.Number + 1 AS M FROM Document.Sale AS A INNER JOIN Document.Sale AS B ON B.Ref = A.Ref"),
		// a constant beside a figure: over groups, and in a total, whose one row stands however few are read (2026-12-23)
		wxT("2 AS N, SUM(A.Number) AS M FROM Document.Sale AS A GROUP BY A.Number"),
		wxT("2 AS N, SUM(A.Number) AS M FROM Document.Sale AS A"),
		// …and folds of one table, which the statement declares beside the table they are joined to
		wxT("A.Number AS N, SUM(A.Number) AS M FROM Document.Sale AS A GROUP BY A.Number"),
		wxT("A.Number AS N, COUNT(*) AS M FROM Document.Sale AS A WHERE A.Number < 3 GROUP BY A.Number"),
		wxT("A.Number AS N, MAX(A.Number) AS M FROM Document.Sale AS A GROUP BY A.Number HAVING SUM(A.Number) > 1"),
	};
	const wxChar* const tests[] = {
		wxT("= 2"), wxT("<> 2"), wxT("> 1"), wxT("<= 2"), wxT("IN (1, 3)"), wxT("NOT IN (1, 3)"), wxT("BETWEEN 2 AND 3"), wxT("IS NULL"),
		wxT("IS NOT NULL"),
	};
	for (const wxChar* body : bodies)
		for (const wxChar* field : { wxT("N"), wxT("M") })
			for (const wxChar* test : tests) {
				const auto rows = [&](const wxChar* top) {
					return RowsOf(ibString(wxT("SELECT T.N AS N FROM (SELECT ")) + top + body + wxT(") AS T WHERE T.") + field + wxT(" ") + test);
				};
				EXPECT_EQ(rows(wxT("")), rows(wxT("TOP 1000 "))) << body << wxT(" | ") << field << wxT(" ") << test;
				const auto joined = [&](const wxChar* top, const wxChar* kind, const wxChar* over) {
					return RowsOf(ibString(wxT("SELECT G.Number AS X FROM Document.Sale AS G ")) + kind + wxT(" JOIN (SELECT ") + top + body
						+ wxT(") AS T ON T.N = G.Number WHERE ") + over + wxT(" ") + test);
				};
				for (const wxChar* kind : { wxT("INNER"), wxT("LEFT"), wxT("RIGHT") })
					for (const wxChar* over : { wxT("G.Number"), wxT("T.M") })
						EXPECT_EQ(joined(wxT(""), kind, over), joined(wxT("TOP 1000 "), kind, over))
							<< kind << wxT(" | ") << body << wxT(" | ") << over << wxT(" ") << test;
			}
}
