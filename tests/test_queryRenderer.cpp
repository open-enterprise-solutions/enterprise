// Golden tests for the L2 query renderer (docs/private/query-language-arc.md §6, §16).
//
// Pure: no database, no connection. One IR rendered through three dictionaries
// must yield three dialect-correct SQL strings + an identical bind plan. This
// is the proof that the Dialect Dictionary closes the dialect difference and
// that there are no per-DBMS forks in the renderer.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/databaseLayer/databaseQueryBuilder.h"   // L2: IR + DDL + DML + renderer (merged)
#include "backend/databaseLayer/postgres/postgresDatabaseLayer.h"
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#ifdef OES_USE_MYSQL
#include "backend/databaseLayer/mysql/mysqlDatabaseLayer.h"   // MySQL dialect — only when the driver is built
#endif
#include "backend/query/queryException.h"   // ibBackendQueryException (AlterColumn-on-SQLite throw) — L3-L5, not the DB tier

namespace {

// SELECT * FROM Reference17 WHERE (Code_S = ?) ORDER BY Code_S ASC  [limit 50]
ibQueryIR SampleListQuery()
{
	ibQueryRelPtr rel =
		ibLimit(
			ibSort(
				ibFilter(
					ibScan(wxT("Reference17")),
					ibBinOp(ibQueryBinOp::Eq,
					        ibCol(wxT("Code_S")),
					        ibConst(ibValue(ibString(wxT("APPLE-01")))))),
				{ { ibCol(wxT("Code_S")), ibQuerySortDir::Asc } }),
			50);
	return ibQueryIR(rel);
}

std::string Sql(const ibRenderedQuery& r) { return r.m_sql.ToStdString(); }

// Each driver owns its dialect — static accessor, no instance, no DB lib.
ibDialectDictionary PgDialect()     { return ibDatabaseLayerPostgres::Dialect(); }
ibDialectDictionary FbDialect()     { return ibDatabaseLayerFirebird::Dialect(); }
ibDialectDictionary SqliteDialect() { return ibDatabaseLayerSQLite::Dialect(); }
#ifdef OES_USE_MYSQL
ibDialectDictionary MysqlDialect()  { return ibDatabaseLayerMySQL::Dialect(); }
#endif

} // namespace

TEST(QueryRenderer, Firebird_UsesFirstForPagination)
{
	ibQueryRenderer renderer(FbDialect());
	const ibRenderedQuery out = renderer.Render(SampleListQuery());

	// A string compared is a string of its own length, not the column's (ibPinnedConst): "APPLE-01" is 8.
	EXPECT_EQ(Sql(out),
		"SELECT FIRST 50 * FROM Reference17 WHERE (Code_S = (CAST(? AS VARCHAR(8)) COLLATE UNICODE)) ORDER BY Code_S ASC");

	ASSERT_EQ(out.m_params.size(), 1u);
	EXPECT_FALSE(out.m_params[0].m_external);
	EXPECT_EQ(out.m_params[0].m_value.GetString().ToStdString(), "APPLE-01");
}

TEST(QueryRenderer, Sqlite_UsesLimitForPagination)
{
	ibQueryRenderer renderer(SqliteDialect());
	const ibRenderedQuery out = renderer.Render(SampleListQuery());

	EXPECT_EQ(Sql(out),
		"SELECT * FROM Reference17 WHERE (Code_S = CAST(? AS VARCHAR(8))) ORDER BY Code_S ASC LIMIT 50");
}

TEST(QueryRenderer, Postgres_UsesDollarPlaceholders)
{
	ibQueryRenderer renderer(PgDialect());
	const ibRenderedQuery out = renderer.Render(SampleListQuery());

	EXPECT_EQ(Sql(out),
		"SELECT * FROM Reference17 WHERE (Code_S = (CAST($1 AS VARCHAR(8)) COLLATE \"und-x-icu\")) ORDER BY Code_S ASC LIMIT 50");
}

// Same IR, same bind plan regardless of dialect — only the SQL spelling differs.
TEST(QueryRenderer, BindPlanIsDialectIndependent)
{
	const ibRenderedQuery fb = ibQueryRenderer(FbDialect()).Render(SampleListQuery());
	const ibRenderedQuery pg = ibQueryRenderer(PgDialect()).Render(SampleListQuery());

	ASSERT_EQ(fb.m_params.size(), pg.m_params.size());
	ASSERT_EQ(fb.m_params.size(), 1u);
	EXPECT_EQ(fb.m_params[0].m_value.GetString().ToStdString(),
	          pg.m_params[0].m_value.GetString().ToStdString());
}

// Regression guard: the bind plan MUST follow SQL-text (placeholder) order.
// RenderExpr appends params as a side effect, and operator+ does NOT sequence
// its operands (MSVC evaluates function arguments right-to-left). Relying on
// `"(" + RenderExpr(lhs) + ... + RenderExpr(rhs) + ")"` once reversed the plan
// per BinOp — so a keyset anchor crossed its bindings (e.g. a guid bound into a
// DATE column → Firebird type-mismatch crash). A nested OR-of-AND keyset
// predicate is the exact shape that exposes it; the earlier tests only checked
// SQL text (always correct) and missed the plan order.
TEST(QueryRenderer, BindPlanFollowsPlaceholderOrder)
{
	// (col_a > :0) OR ((col_a = :0) AND (col_b >= :1))
	ibQueryExprPtr pred =
		ibBinOp(ibQueryBinOp::Or,
			ibBinOp(ibQueryBinOp::Gt, ibCol(wxT("col_a")), ibParam(0)),
			ibBinOp(ibQueryBinOp::And,
				ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("col_a")), ibParam(0)),
				ibBinOp(ibQueryBinOp::Ge, ibCol(wxT("col_b")), ibParam(1))));

	ibQueryIR ir(ibFilter(ibScan(wxT("T")), pred));
	const ibRenderedQuery out = ibQueryRenderer(FbDialect()).Render(ir);

	EXPECT_EQ(Sql(out),
		"SELECT * FROM T WHERE ((col_a > ?) OR ((col_a = ?) AND (col_b >= ?)))");

	// Three placeholders, left-to-right; external indices MUST match text order.
	ASSERT_EQ(out.m_params.size(), 3u);
	ASSERT_TRUE(out.m_params[0].m_external);
	ASSERT_TRUE(out.m_params[1].m_external);
	ASSERT_TRUE(out.m_params[2].m_external);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);   // col_a >  -> Param(0)
	EXPECT_EQ(out.m_params[1].m_externalIndex, 0);   // col_a =  -> Param(0)
	EXPECT_EQ(out.m_params[2].m_externalIndex, 1);   // col_b >= -> Param(1)
}

// Offset on a LIMIT/OFFSET dialect.
TEST(QueryRenderer, Sqlite_LimitWithOffset)
{
	ibQueryIR ir(ibLimit(ibScan(wxT("Document42")), 20, 100));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ir);
	EXPECT_EQ(Sql(out), "SELECT * FROM Document42 LIMIT 20 OFFSET 100");
}

// Firebird FIRST + SKIP.
TEST(QueryRenderer, Firebird_FirstWithSkip)
{
	ibQueryIR ir(ibLimit(ibScan(wxT("Document42")), 20, 100));
	const ibRenderedQuery out = ibQueryRenderer(FbDialect()).Render(ir);
	EXPECT_EQ(Sql(out), "SELECT FIRST 20 SKIP 100 * FROM Document42");
}

// Aggregate — a register-balance shape: dimension + SUM(resource) AS alias,
// filtered, grouped. SUM(x) is an ibFunc projection item; the group key is a column.
TEST(QueryRenderer, Aggregate_BalanceGroupBy)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibCol(wxT("recorder")), wxEmptyString },
		{ ibFunc(wxT("SUM"), { ibCol(wxT("qty_N")) }), wxT("balance") },
	};
	ibQueryRelPtr agg = ibAggregate(
		ibFilter(ibScan(wxT("Register7")),
			ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("active_B")), ibConst(ibValue(true)))),
		proj, { ibCol(wxT("recorder")) });

	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(agg));
	EXPECT_EQ(Sql(out),
		"SELECT recorder, SUM(qty_N) AS balance FROM Register7 WHERE (active_B = ?) GROUP BY recorder");
	ASSERT_EQ(out.m_params.size(), 1u);   // the active flag, bound
}

// HAVING is post-aggregation: its param follows the WHERE params in the bind plan.
TEST(QueryRenderer, Aggregate_HavingParamOrder)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibCol(wxT("recorder")), wxEmptyString },
		{ ibFunc(wxT("SUM"), { ibCol(wxT("qty_N")) }), wxT("balance") },
	};
	ibQueryRelPtr agg = ibAggregate(
		ibFilter(ibScan(wxT("Register7")),
			ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("active_B")), ibParam(0))),
		proj, { ibCol(wxT("recorder")) },
		ibBinOp(ibQueryBinOp::Gt, ibFunc(wxT("SUM"), { ibCol(wxT("qty_N")) }), ibParam(1)));

	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(agg));
	EXPECT_EQ(Sql(out),
		"SELECT recorder, SUM(qty_N) AS balance FROM Register7 WHERE (active_B = $1) "
		"GROUP BY recorder HAVING (SUM(qty_N) > $2)");
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);   // WHERE active -> Param(0), placeholder $1
	EXPECT_EQ(out.m_params[1].m_externalIndex, 1);   // HAVING SUM > -> Param(1), placeholder $2
}

// --- expression completeness: IN / IS NULL / NOT / BETWEEN / CASE -----------

TEST(QueryRenderer, In_ListBindsEachValue)
{
	ibQueryRelPtr rel = ibFilter(ibScan(wxT("Reference9")),
		ibIn(ibCol(wxT("code_S")),
			{ ibConst(ibValue(ibString(wxT("A")))), ibConst(ibValue(ibString(wxT("B")))), ibConst(ibValue(ibString(wxT("C")))) }));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out), "SELECT * FROM Reference9 WHERE (code_S IN (CAST(? AS VARCHAR(1)), CAST(? AS VARCHAR(1)), CAST(? AS VARCHAR(1))))");
	ASSERT_EQ(out.m_params.size(), 3u);
}

TEST(QueryRenderer, In_NegatedWithDollarPlaceholders)
{
	ibQueryRelPtr rel = ibFilter(ibScan(wxT("Reference9")),
		ibIn(ibCol(wxT("code_S")), { ibParam(0), ibParam(1) }, /*negated*/ true));
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out), "SELECT * FROM Reference9 WHERE (code_S NOT IN ($1, $2))");
}

TEST(QueryRenderer, In_EmptyListIsConstantFalse)
{
	ibQueryRelPtr rel = ibFilter(ibScan(wxT("Reference9")), ibIn(ibCol(wxT("code_S")), {}));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out), "SELECT * FROM Reference9 WHERE (1 = 0)");
	ASSERT_EQ(out.m_params.size(), 0u);
}

TEST(QueryRenderer, IsNull_AndIsNotNull)
{
	ibQueryRelPtr a = ibFilter(ibScan(wxT("Reference9")), ibIsNull(ibCol(wxT("parent_RRRef"))));
	EXPECT_EQ(Sql(ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(a))),
		"SELECT * FROM Reference9 WHERE (parent_RRRef IS NULL)");
	ibQueryRelPtr b = ibFilter(ibScan(wxT("Reference9")), ibIsNull(ibCol(wxT("parent_RRRef")), /*negated*/ true));
	EXPECT_EQ(Sql(ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(b))),
		"SELECT * FROM Reference9 WHERE (parent_RRRef IS NOT NULL)");
}

TEST(QueryRenderer, Not_WrapsPredicate)
{
	ibQueryRelPtr rel = ibFilter(ibScan(wxT("Reference9")),
		ibNot(ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("mark_B")), ibConst(ibValue(true)))));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out), "SELECT * FROM Reference9 WHERE (NOT (mark_B = ?))");
	ASSERT_EQ(out.m_params.size(), 1u);
}

TEST(QueryRenderer, Between_DesugarsToRangeKeepingParamOrder)
{
	ibQueryRelPtr rel = ibFilter(ibScan(wxT("Document42")),
		ibBetween(ibCol(wxT("date_D")), ibParam(0), ibParam(1)));
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out), "SELECT * FROM Document42 WHERE ((date_D >= $1) AND (date_D <= $2))");
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);
	EXPECT_EQ(out.m_params[1].m_externalIndex, 1);
}

// Searched CASE in a projection — the in-DB enum ordering (replaces the RAM
// parent-position sort). Bind plan follows WHEN/THEN/ELSE text order.
TEST(QueryRenderer, Case_EnumOrderingProjection)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibCol(wxT("guidName")), wxEmptyString },
		{ ibCase({
			{ ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("guidName")), ibParam(0)), ibConst(ibValue(0.0)) },
			{ ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("guidName")), ibParam(1)), ibConst(ibValue(1.0)) },
		}, ibConst(ibValue(99.0))), wxT("pos") },
	};
	ibQueryRelPtr rel = ibProject(ibScan(wxT("Enum9")), proj);
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out),
		"SELECT guidName, (CASE WHEN (guidName = ?) THEN ? WHEN (guidName = ?) THEN ? ELSE ? END) AS pos FROM Enum9");
	ASSERT_EQ(out.m_params.size(), 5u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);   // WHEN #1 condition
	EXPECT_EQ(out.m_params[2].m_externalIndex, 1);   // WHEN #2 condition
}

// --- subquery-as-source (derived table) ------------------------------------

// The FROM subquery's binds land BEFORE the outer WHERE's — proving the param plan
// follows SQL text position across nesting (the slice / register-compute requirement).
TEST(QueryRenderer, Subquery_AsSoleFromSourceKeepsBindOrder)
{
	ibQueryRelPtr inner = ibFilter(ibScan(wxT("Reference9")),
		ibBinOp(ibQueryBinOp::Gt, ibCol(wxT("code_S")), ibParam(0)));
	ibQueryRelPtr rel = ibFilter(ibSubquery(inner, wxT("sub")),
		ibBinOp(ibQueryBinOp::Like, ibCol(wxT("name_S")), ibParam(1)));
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out),
		"SELECT * FROM (SELECT * FROM Reference9 WHERE (code_S > $1)) AS sub WHERE (UPPER(name_S) LIKE UPPER($2))");
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);   // inner subquery param first ($1)
	EXPECT_EQ(out.m_params[1].m_externalIndex, 1);   // outer WHERE param second ($2)
}

// The slice shape: an aggregate subquery joined back to the base table. This is what
// lets the register slice's "MAX(period) GROUP BY dims" inner select move off raw SQL.
TEST(QueryRenderer, Subquery_AggregateJoinedToTable)
{
	ibQueryRelPtr inner = ibAggregate(
		ibScan(wxT("Reg7")),
		{ { ibCol(wxT("recorder")), wxEmptyString },
		  { ibFunc(wxT("MAX"), { ibCol(wxT("period_D")) }), wxEmptyString } },
		{ ibCol(wxT("recorder")) });
	ibQueryRelPtr rel = ibFilter(
		ibJoin(ibSubquery(inner, wxT("T1")), ibScan(wxT("Reg7")),
			ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("T1"), wxT("recorder")), ibCol(wxT("Reg7"), wxT("recorder")))),
		ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("active_B")), ibParam(0)));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel));
	EXPECT_EQ(Sql(out),
		"SELECT * FROM (SELECT recorder, MAX(period_D) FROM Reg7 GROUP BY recorder) AS T1 "
		"INNER JOIN Reg7 ON (T1.recorder = Reg7.recorder) WHERE (active_B = ?)");
	ASSERT_EQ(out.m_params.size(), 1u);
}

// --- A derived table is written with the columns its reader names -----------

namespace {
ibQueryProjItem Named(const ibQueryExprPtr& expr, const wchar_t* alias) { return { expr, alias }; }
ibQueryExprPtr SumOf(const wchar_t* column) { return ibFunc(wxT("SUM"), { ibCol(column) }); }
}

// …level after level, and the value an unread column bound goes with it.
TEST(QueryRenderer, UnreadColumn_IsNotWrittenAtAnyLevel)
{
	const ibQueryRelPtr sums = ibAggregate(ibScan(wxT("Moves")),
		{ Named(ibCol(wxT("item")), L"item"), Named(SumOf(L"amount"), L"amount"), Named(SumOf(L"weight"), L"weight") }, { ibCol(wxT("item")) });
	const ibQueryRelPtr figures = ibProject(ibFilter(ibSubquery(sums, wxT("s")), ibBinOp(ibQueryBinOp::Ne, ibCol(wxT("s"), wxT("amount")), ibParam(1))),
		{ Named(ibCol(wxT("s"), wxT("item")), L"item"), Named(ibBinOp(ibQueryBinOp::Mul, ibCol(wxT("s"), wxT("weight")), ibParam(0)), L"weight"),
		  Named(ibCol(wxT("s"), wxT("amount")), L"amount") });

	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(
		ibProject(ibSubquery(figures, wxT("f")), { Named(ibCol(wxT("F"), wxT("Amount")), L"") })));
	EXPECT_EQ(Sql(out),
		"SELECT F.Amount FROM (SELECT s.amount AS amount FROM (SELECT SUM(amount) AS amount FROM Moves GROUP BY item) AS s "
		"WHERE (s.amount <> $1)) AS f");
	ASSERT_EQ(out.m_params.size(), 1u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 1);

	// The tree is its owner's: read whole, it still has everything
	EXPECT_EQ(figures->m_projection.size(), 3u);
	EXPECT_EQ(sums->m_projection.size(), 3u);
}

// A UNION ALL's columns are one another's by place; a UNION compares whole rows, a DISTINCT too.
TEST(QueryRenderer, UnreadColumn_OfAUnion)
{
	const auto member = [](const wchar_t* table) {
		return ibProject(ibScan(table), { Named(ibCol(wxT("a")), L"a"), Named(ibCol(wxT("b")), table), Named(ibCol(wxT("c")), L"c") });
	};
	const auto readC = [](const ibQueryRelPtr& of) { return ibQueryIR(ibProject(ibSubquery(of, wxT("u")), { Named(ibCol(wxT("c")), L"") })); };
	ibQueryRenderer renderer{ SqliteDialect() };
	EXPECT_EQ(Sql(renderer.Render(readC(ibUnionAll(member(L"A1"), member(L"B2"))))),
		"SELECT c FROM (SELECT c AS c FROM A1 UNION ALL SELECT c AS c FROM B2) AS u");
	EXPECT_EQ(Sql(renderer.Render(readC(ibUnion(member(L"A1"), member(L"B2"))))),
		"SELECT c FROM (SELECT a AS a, b AS A1, c AS c FROM A1 UNION SELECT a AS a, b AS B2, c AS c FROM B2) AS u");
	EXPECT_EQ(Sql(renderer.Render(readC(ibDistinct(member(L"A1"))))),
		"SELECT c FROM (SELECT DISTINCT a AS a, b AS A1, c AS c FROM A1) AS u");
}

// …and what the table needs itself stays: the column it is cut by, the fold that makes it one row, a column a nested query reads.
TEST(QueryRenderer, UnreadColumn_TheTableNeeds)
{
	ibQueryRenderer renderer{ SqliteDialect() };
	const ibQueryRelPtr newest = ibLimit(ibSort(ibProject(ibScan(wxT("T")), { Named(ibCol(wxT("a")), L"a"), Named(ibCol(wxT("b")), L"b"), Named(ibCol(wxT("day")), L"d") }),
		{ { ibCol(wxT("d")), ibQuerySortDir::Desc } }), 5);
	EXPECT_EQ(Sql(renderer.Render(ibQueryIR(ibProject(ibSubquery(newest, wxT("n")), { Named(ibCol(wxT("a")), L"") })))),
		"SELECT a FROM (SELECT a AS a, day AS d FROM T ORDER BY d DESC LIMIT 5) AS n");

	const ibQueryRelPtr whole = ibProject(ibScan(wxT("T")), { Named(ibParam(0), L"one"), Named(SumOf(L"a"), L"a"), Named(SumOf(L"b"), L"b") });
	EXPECT_EQ(Sql(renderer.Render(ibQueryIR(ibProject(ibSubquery(whole, wxT("w")), { Named(ibCol(wxT("one")), L"") })))),
		"SELECT one FROM (SELECT ? AS one, SUM(a) AS a FROM T) AS w");

	const ibQueryRelPtr rows = ibProject(ibScan(wxT("T")), { Named(ibCol(wxT("a")), L"a"), Named(ibCol(wxT("b")), L"b"), Named(ibCol(wxT("c")), L"c") });
	const ibQueryRelPtr known = ibFilter(ibScan(wxT("K")), ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("K"), wxT("code")), ibCol(wxT("r"), wxT("b"))));
	EXPECT_EQ(Sql(renderer.Render(ibQueryIR(ibProject(ibFilter(ibSubquery(rows, wxT("r")), ibExists(known)), { Named(ibCol(wxT("r"), wxT("a")), L"") })))),
		"SELECT r.a FROM (SELECT a AS a, b AS b FROM T) AS r WHERE (EXISTS (SELECT * FROM K WHERE (K.code = r.b)))");
}

// --- Distinct / Union ------------------------------------------------------

TEST(QueryRenderer, Distinct_RendersAfterSelect)
{
	ibQueryRelPtr rel = ibDistinct(ibProject(ibScan(wxT("Reference9")), { { ibCol(wxT("code_S")), wxEmptyString } }));
	EXPECT_EQ(Sql(ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel))),
		"SELECT DISTINCT code_S FROM Reference9");
}

TEST(QueryRenderer, Distinct_AfterFirstInFirebird)
{
	ibQueryRelPtr rel = ibLimit(ibDistinct(ibProject(ibScan(wxT("Reference9")), { { ibCol(wxT("code_S")), wxEmptyString } })), 10);
	EXPECT_EQ(Sql(ibQueryRenderer(FbDialect()).Render(ibQueryIR(rel))),
		"SELECT FIRST 10 DISTINCT code_S FROM Reference9");
}

TEST(QueryRenderer, Union_SplicesMembersKeepingBindOrder)
{
	ibQueryRelPtr left  = ibFilter(ibScan(wxT("Reference9")), ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("code_S")), ibParam(0)));
	ibQueryRelPtr right = ibFilter(ibScan(wxT("Reference9")), ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("code_S")), ibParam(1)));
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(ibUnion(left, right)));
	EXPECT_EQ(Sql(out),
		"SELECT * FROM Reference9 WHERE (code_S = $1) UNION SELECT * FROM Reference9 WHERE (code_S = $2)");
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);
	EXPECT_EQ(out.m_params[1].m_externalIndex, 1);
}

TEST(QueryRenderer, UnionAll_OrderedViaSubqueryWrap)
{
	ibQueryRelPtr u   = ibUnionAll(ibScan(wxT("A1")), ibScan(wxT("B2")));
	ibQueryRelPtr rel = ibSort(ibSubquery(u, wxT("u")), { { ibCol(wxT("code_S")), ibQuerySortDir::Asc } });
	EXPECT_EQ(Sql(ibQueryRenderer(SqliteDialect()).Render(ibQueryIR(rel))),
		"SELECT * FROM (SELECT * FROM A1 UNION ALL SELECT * FROM B2) AS u ORDER BY code_S ASC");
}

// ===========================================================================
// DDL — one CreateTable IR, three dialects. The type-map closes the column-type
// forks (Guid: VARCHAR(36)/TEXT/UUID, boolean: SMALLINT/INTEGER/BOOLEAN,
// number: DECIMAL/NUMERIC). Firebird uses VARCHAR(36) (not CHAR(36)) so a guid
// reads back without a charset-padded CHAR tail — see firebirdDatabaseLayer.cpp.
// ===========================================================================

namespace {

ibDdlStatement SampleCreateTable()
{
	return ibCreateTable(wxT("Reference17"), {
		ibDdlColumn{ wxT("Ref"),      ibTypeGuid(),         false, true  },
		ibDdlColumn{ wxT("Code_S"),   ibTypeString(50),     true,  false },
		ibDdlColumn{ wxT("Price_N"),  ibTypeNumber(18, 2),  false, false },
		ibDdlColumn{ wxT("Active_B"), ibTypeBoolean(),      false, false },
	});
}

} // namespace

TEST(QueryDdlRenderer, Firebird_CreateTable)
{
	ibQueryRenderer r(FbDialect());
	EXPECT_EQ(r.RenderDDL(SampleCreateTable()).ToStdString(),
		"CREATE TABLE Reference17 (Ref VARCHAR(36) PRIMARY KEY, Code_S VARCHAR(50) NOT NULL COLLATE UNICODE, "
		"Price_N NUMERIC(18,2), Active_B SMALLINT)");
}

TEST(QueryDdlRenderer, Sqlite_CreateTable)
{
	ibQueryRenderer r(SqliteDialect());
	EXPECT_EQ(r.RenderDDL(SampleCreateTable()).ToStdString(),
		"CREATE TABLE Reference17 (Ref TEXT PRIMARY KEY, Code_S VARCHAR(50) NOT NULL, "
		"Price_N DECIMAL(18,2), Active_B INTEGER)");
}

TEST(QueryDdlRenderer, CompositePrimaryKeyIsOneConstraint)
{
	const ibDdlStatement table = ibCreateTable(wxT("sys_lock_key"), {
		ibDdlColumn{ wxT("namespace"), ibTypeString(128), true, true },
		ibDdlColumn{ wxT("keyHash"),   ibTypeString(64),  true, true },
	});
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(table).ToStdString(),
		"CREATE TABLE sys_lock_key (namespace VARCHAR(128) NOT NULL COLLATE UNICODE, keyHash VARCHAR(64) NOT NULL COLLATE UNICODE, "
		"PRIMARY KEY (namespace, keyHash))");
	EXPECT_EQ(ibQueryRenderer(PgDialect()).RenderDDL(table).ToStdString(),
		"CREATE TABLE sys_lock_key (namespace VARCHAR(128) NOT NULL COLLATE \"und-x-icu\", keyHash VARCHAR(64) NOT NULL COLLATE \"und-x-icu\", "
		"PRIMARY KEY (namespace, keyHash))");
	EXPECT_EQ(ibQueryRenderer(SqliteDialect()).RenderDDL(table).ToStdString(),
		"CREATE TABLE sys_lock_key (namespace VARCHAR(128) NOT NULL, keyHash VARCHAR(64) NOT NULL, "
		"PRIMARY KEY (namespace, keyHash))");
}

TEST(QueryDdlRenderer, Postgres_CreateTable)
{
	ibQueryRenderer r(PgDialect());
	EXPECT_EQ(r.RenderDDL(SampleCreateTable()).ToStdString(),
		"CREATE TABLE Reference17 (Ref UUID PRIMARY KEY, Code_S VARCHAR(50) NOT NULL COLLATE \"und-x-icu\", "
		"Price_N NUMERIC(18,2), Active_B BOOLEAN)");
}

// ⭐ A STRING COLUMN KEEPS UNICODE'S ORDER, the one the strings in memory are put in (m_stringCollateClause): said
// where the column is declared — last on Firebird, kept through a change of type on PostgreSQL (which would give the
// new type's default) — and never inside a CAST, which takes no COLLATE on either (a string the query types gets it after).
TEST(QueryDdlRenderer, AStringColumnKeepsUnicodeOrder)
{
	const ibDdlColumn name{ wxT("Name_S"), ibTypeString(20), true, false };
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(ibCreateTable(wxT("T"), { name })).ToStdString(),
		"CREATE TABLE T (Name_S VARCHAR(20) NOT NULL COLLATE UNICODE)");
	EXPECT_EQ(ibQueryRenderer(PgDialect()).RenderDDL(ibAlterColumn(wxT("T"), name)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN Name_S TYPE VARCHAR(20) COLLATE \"und-x-icu\"");
	// Firebird keeps a column's collation through a change of type, and refuses COLLATE there.
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(ibAlterColumn(wxT("T"), name)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN Name_S TYPE VARCHAR(20)");
	EXPECT_EQ(ibMapColumnType(FbDialect(), ibTypeString(20)).ToStdString(), "VARCHAR(20)");
}

TEST(QueryDdlRenderer, DropTableIfExists)
{
	ibQueryRenderer r(SqliteDialect());
	EXPECT_EQ(r.RenderDDL(ibDropTable(wxT("Document42"), /*ifExists=*/true)).ToStdString(),
		"DROP TABLE IF EXISTS Document42");
}

TEST(QueryDdlRenderer, Postgres_BlobIsBytea)
{
	ibQueryRenderer r(PgDialect());
	ibDdlStatement ddl = ibCreateTable(wxT("T"), { ibDdlColumn{ wxT("Data"), ibTypeBlob(), false, false } });
	EXPECT_EQ(r.RenderDDL(ddl).ToStdString(), "CREATE TABLE T (Data BYTEA)");
}

// ⭐ A COLUMN'S DEFAULT IS A CONSTANT OF THE IR, SPELLED BY THE DIALECT where nothing is bound (ibSqlOfValue): a boolean
// in its form, bytes through the binary template, a date as its field keeps one — at its precision, or as the text a
// bind writes where the dialect keeps dates as text — and always before NOT NULL. What a structure creates a field
// holding is the column's write of a fresh value (structureBatch.cpp); this is how each base is told it.
TEST(QueryDdlRenderer, ADefaultIsSpelledByTheDialect)
{
	const unsigned char bytes[2] = { 0x00, 0xFF };
	const ibDdlStatement table = ibCreateTable(wxT("T"), {
		ibDdlColumn{ wxT("flag_B"),    ibTypeBoolean(),               true,  false, ibConst(ibValue(false)) },
		ibDdlColumn{ wxT("key_RRRef"), ibTypeBinary(2),               false, false, ibConstBlob(bytes, sizeof(bytes)) },
		ibDdlColumn{ wxT("born_D"),    ibTypeDate(),                  true,  false, ibConst(ibValue(ibDateTime())) },
		ibDdlColumn{ wxT("day_D"),     ibTypeDate(ibDatePrec::Date),  true,  false, ibConst(ibValue(ibDateTime(2026, 11, 18, 0, 0, 0))) },
		ibDdlColumn{ wxT("note_S"),    ibTypeString(10),              true,  false, ibConst(ibValue(ibString(wxT("it's")))) },
	});
	const auto has = [&table](const ibDialectDictionary& dialect, const std::string& part) -> ::testing::AssertionResult {
		const std::string sql = ibQueryRenderer(dialect).RenderDDL(table).ToStdString();
		if (sql.find(part) != std::string::npos)
			return ::testing::AssertionSuccess();
		return ::testing::AssertionFailure() << "'" << part << "' is not in: " << sql;
	};

	EXPECT_TRUE(has(PgDialect(), "flag_B BOOLEAN DEFAULT FALSE NOT NULL"));
	EXPECT_TRUE(has(PgDialect(), "key_RRRef BYTEA DEFAULT '\\x00FF'::bytea,"));
	EXPECT_TRUE(has(PgDialect(), "born_D TIMESTAMP DEFAULT '0001-01-01 00:00:00' NOT NULL"));
	EXPECT_TRUE(has(PgDialect(), "day_D DATE DEFAULT '2026-11-18' NOT NULL"));
	EXPECT_TRUE(has(PgDialect(), "note_S VARCHAR(10) DEFAULT 'it''s' NOT NULL"));

	EXPECT_TRUE(has(FbDialect(), "flag_B SMALLINT DEFAULT 0 NOT NULL"));
	EXPECT_TRUE(has(FbDialect(), " DEFAULT X'00FF',"));
	EXPECT_TRUE(has(FbDialect(), "born_D TIMESTAMP DEFAULT '0001-01-01 00:00:00' NOT NULL"));
	EXPECT_TRUE(has(FbDialect(), "day_D DATE DEFAULT '2026-11-18' NOT NULL"));

	EXPECT_TRUE(has(SqliteDialect(), "flag_B INTEGER DEFAULT 0 NOT NULL"));
	EXPECT_TRUE(has(SqliteDialect(), " DEFAULT X'00FF',"));
	EXPECT_TRUE(has(SqliteDialect(), "day_D TEXT DEFAULT '2026-11-18 00:00:00' NOT NULL")) << "a date kept as text, as a bind writes it";
}

TEST(QueryDdlRenderer, CreateIndex)
{
	ibDdlStatement s = ibCreateIndex(wxT("Reference9"), wxT("Reference9_INDEX"), { wxT("code_S"), wxT("name_S") });
	EXPECT_EQ(ibQueryRenderer(SqliteDialect()).RenderDDL(s).ToStdString(),
		"CREATE INDEX Reference9_INDEX ON Reference9 (code_S, name_S)");
}

TEST(QueryDdlRenderer, CreateUniqueIndex)
{
	ibDdlStatement s = ibCreateIndex(wxT("Reg7"), wxT("Reg7_UX"), { wxT("recorder"), wxT("line_N") }, /*unique=*/true);
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(s).ToStdString(),
		"CREATE UNIQUE INDEX Reg7_UX ON Reg7 (recorder, line_N)");
}

// The twin a list reads backwards by: made where the engine walks an index forward only (Firebird), and
// neither made nor dropped where it walks one both ways — its CREATE and its DROP render empty there.
TEST(QueryDdlRenderer, ADescendingTwinIsMadeOnlyWhereTheEngineCannotWalkBackwards)
{
	const ibDdlStatement create = ibCreateIndex(wxT("Reg7"), wxT("Reg7_PIXD"), { wxT("period_D"), wxT("line_N") },
		/*unique=*/false, /*descending=*/true);
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(create).ToStdString(),
		"CREATE DESCENDING INDEX Reg7_PIXD ON Reg7 (period_D, line_N)");
	EXPECT_TRUE(ibQueryRenderer(PgDialect()).RenderDDL(create).IsEmpty());

	const ibDdlStatement drop = ibDropIndex(wxT("Reg7_PIXD"), wxT("Reg7"), { wxT("period_D"), wxT("line_N") },
		/*unique=*/false, /*descending=*/true);
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(drop).ToStdString(), "DROP INDEX Reg7_PIXD");
	EXPECT_TRUE(ibQueryRenderer(PgDialect()).RenderDDL(drop).IsEmpty());
}

TEST(QueryDdlRenderer, DropColumn)
{
	EXPECT_EQ(ibQueryRenderer(PgDialect()).RenderDDL(ibDropColumn(wxT("Reference9"), wxT("oldAttr_S"))).ToStdString(),
		"ALTER TABLE Reference9 DROP COLUMN oldAttr_S");
}

TEST(QueryDdlRenderer, DropIndex_StandaloneVsMysqlOnTable)
{
	EXPECT_EQ(ibQueryRenderer(SqliteDialect()).RenderDDL(ibDropIndex(wxT("Reference9_INDEX"), wxT("Reference9"))).ToStdString(),
		"DROP INDEX Reference9_INDEX");
#ifdef OES_USE_MYSQL
	EXPECT_EQ(ibQueryRenderer(MysqlDialect()).RenderDDL(ibDropIndex(wxT("Reference9_INDEX"), wxT("Reference9"))).ToStdString(),
		"DROP INDEX Reference9_INDEX ON Reference9");
#endif
}

// ALTER COLUMN (type change): PG/FB use ALTER COLUMN ... TYPE, MySQL MODIFY COLUMN;
// SQLite cannot do it in place — its empty template makes the renderer THROW.
TEST(QueryDdlRenderer, AlterColumn_TemplateShape)
{
	ibDdlColumn c{ wxT("flag_B"), ibTypeBoolean(), false, false };
	EXPECT_EQ(ibQueryRenderer(PgDialect()).RenderDDL(ibAlterColumn(wxT("Reg7"), c)).ToStdString(),
		"ALTER TABLE Reg7 ALTER COLUMN flag_B TYPE BOOLEAN");
#ifdef OES_USE_MYSQL
	EXPECT_EQ(ibQueryRenderer(MysqlDialect()).RenderDDL(ibAlterColumn(wxT("Reg7"), c)).ToStdString(),
		"ALTER TABLE Reg7 MODIFY COLUMN flag_B TINYINT");
#endif
}

// #909: Firebird keeps a column's default through a change of type and reads it as the new type when the change
// commits — a date-and-time's '0001-01-01 00:00:00' as a DATE is "conversion error from string". So its ALTER gives the
// new type's default first, in the same statement; a column with no default changes its type alone, and PostgreSQL,
// which converts the default itself, is told nothing more.
TEST(QueryDdlRenderer, AlterColumn_FirebirdGivesTheNewDefaultFirst)
{
	const ibDdlColumn day{ wxT("day_D"), ibTypeDate(ibDatePrec::Date), true, false, ibConst(ibValue(ibDateTime())) };
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(ibAlterColumn(wxT("T"), day)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN day_D SET DEFAULT '0001-01-01', ALTER COLUMN day_D TYPE DATE");
	EXPECT_EQ(ibQueryRenderer(PgDialect()).RenderDDL(ibAlterColumn(wxT("T"), day)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN day_D TYPE DATE");

	const ibDdlColumn bare{ wxT("day_D"), ibTypeDate(ibDatePrec::Date), true, false };
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(ibAlterColumn(wxT("T"), bare)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN day_D TYPE DATE");

	// …only where its text moves with the type: from a date-and-time it does, and a code made longer keeps its '' - given
	// none, as Firebird refuses SET DEFAULT on a string in that ALTER (FirebirdCodeLength).
	const ibDdlColumn moment{ wxT("day_D"), ibTypeDate(ibDatePrec::DateTime), true, false };
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(ibAlterColumn(wxT("T"), day, moment)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN day_D SET DEFAULT '0001-01-01', ALTER COLUMN day_D TYPE DATE");
	const ibDdlColumn code{ wxT("Code_S"), ibTypeString(20), true, false, ibConst(ibValue(ibString())) };
	const ibDdlColumn shorter{ wxT("Code_S"), ibTypeString(9), true, false };
	EXPECT_EQ(ibQueryRenderer(FbDialect()).RenderDDL(ibAlterColumn(wxT("T"), code, shorter)).ToStdString(),
		"ALTER TABLE T ALTER COLUMN Code_S TYPE VARCHAR(20)");
}

TEST(QueryDdlRenderer, AlterColumn_SqliteThrows)
{
	ibDdlColumn c{ wxT("flag_B"), ibTypeBoolean(), false, false };
	EXPECT_THROW(ibQueryRenderer(SqliteDialect()).RenderDDL(ibAlterColumn(wxT("Reg7"), c)),
		ibBackendQueryException);
}

// ===========================================================================
// DML — Insert / Update / Delete. Const + Param both become bound placeholders;
// the bind plan mirrors the placeholder order.
// ===========================================================================

TEST(QueryDmlRenderer, Insert_Postgres_DollarPlaceholders)
{
	ibDmlStatement ins = ibInsert(wxT("Reference17"), {
		{ wxT("Code_S"),  ibConst(ibValue(ibString(wxT("APPLE-01")))) },
		{ wxT("Price_N"), ibParam(0) },
	});
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).RenderDML(ins);

	EXPECT_EQ(Sql(out), "INSERT INTO Reference17 (Code_S, Price_N) VALUES ($1, $2)");
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_FALSE(out.m_params[0].m_external);
	EXPECT_TRUE(out.m_params[1].m_external);
	EXPECT_EQ(out.m_params[1].m_externalIndex, 0);
}

TEST(QueryDmlRenderer, Update_Sqlite_SetThenWhereOrder)
{
	ibDmlStatement upd = ibUpdate(wxT("Document42"),
		{ { wxT("Posted_B"), ibConst(ibValue(true)) } },
		ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("Ref")), ibParam(0)));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).RenderDML(upd);

	EXPECT_EQ(Sql(out), "UPDATE Document42 SET Posted_B = ? WHERE (Ref = ?)");
	ASSERT_EQ(out.m_params.size(), 2u);   // SET value first, then WHERE value
}

TEST(QueryDmlRenderer, Delete_Firebird)
{
	ibDmlStatement del = ibDelete(wxT("Document42"),
		ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("Ref")), ibParam(0)));
	const ibRenderedQuery out = ibQueryRenderer(FbDialect()).RenderDML(del);

	EXPECT_EQ(Sql(out), "DELETE FROM Document42 WHERE (Ref = ?)");
}

// A table named without an alias is referenced by its name, and a reference is spelled within the dialect's bound
// — so past it the table carries that spelling as its alias, in a FROM and as the target of a DELETE alike.
// Firebird's bound is on the whole path of nested aliases (m_maxAliasLength), which a long table name exceeds.
TEST(QueryDmlRenderer, LongTableIsAliasedAsItIsReferenced_Firebird)
{
	const ibString marks = wxT("CalculationRegister1234_Recalculation");
	const ibString spelled = ibDialectDictionary::BoundedName(marks, FbDialect().m_maxAliasLength);
	ASSERT_NE(spelled, marks);

	ibDmlStatement del = ibDelete(marks, ibBinOp(ibQueryBinOp::Eq, ibCol(marks, wxT("Ref")), ibParam(0)));
	EXPECT_EQ(Sql(ibQueryRenderer(FbDialect()).RenderDML(del)),
		(wxT("DELETE FROM ") + marks + wxT(" AS ") + spelled + wxT(" WHERE (") + spelled + wxT(".Ref = ?)")).ToStdString());

	ibQueryIR ir(ibFilter(ibScan(marks), ibBinOp(ibQueryBinOp::Eq, ibCol(marks, wxT("Ref")), ibParam(0))));
	EXPECT_EQ(Sql(ibQueryRenderer(FbDialect()).Render(ir)),
		(wxT("SELECT * FROM ") + marks + wxT(" AS ") + spelled + wxT(" WHERE (") + spelled + wxT(".Ref = ?)")).ToStdString());

	// …and a dialect with no bound renders the name as it stands.
	EXPECT_EQ(Sql(ibQueryRenderer(SqliteDialect()).RenderDML(del)),
		(wxT("DELETE FROM ") + marks + wxT(" WHERE (") + marks + wxT(".Ref = ?)")).ToStdString());
}

TEST(QueryDmlRenderer, DeleteAll_NoWhere)
{
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).RenderDML(ibDelete(wxT("Tmp")));
	EXPECT_EQ(Sql(out), "DELETE FROM Tmp");
	EXPECT_TRUE(out.m_params.empty());
}

// ===========================================================================
// JOIN — the FROM source is a tree, rendered recursively. Qualified columns
// disambiguate. (Phase 2 node; needed by L3 reference auto-joins / registers.)
// ===========================================================================

namespace {

// SELECT D.Number_S, R.Code_S FROM Document42 INNER JOIN Reference17
//   ON (Document42.Customer_R = Reference17.Ref) WHERE (Reference17.Code_S = ?)
ibQueryIR JoinQuery()
{
	ibQueryRelPtr rel =
		ibProject(
			ibFilter(
				ibJoin(ibScan(wxT("Document42")),
				       ibScan(wxT("Reference17")),
				       ibBinOp(ibQueryBinOp::Eq,
				               ibCol(wxT("Document42"), wxT("Customer_R")),
				               ibCol(wxT("Reference17"), wxT("Ref")))),
				ibBinOp(ibQueryBinOp::Eq,
				        ibCol(wxT("Reference17"), wxT("Code_S")),
				        ibParam(0))),
			{ ibQueryProjItem{ ibCol(wxT("Document42"),  wxT("Number_S")), ibString() },
			  ibQueryProjItem{ ibCol(wxT("Reference17"), wxT("Code_S")),   ibString() } });
	return ibQueryIR(rel);
}

} // namespace

TEST(QueryJoinRenderer, InnerJoin_Sqlite)
{
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(JoinQuery());
	EXPECT_EQ(Sql(out),
		"SELECT Document42.Number_S, Reference17.Code_S "
		"FROM Document42 INNER JOIN Reference17 "
		"ON (Document42.Customer_R = Reference17.Ref) "
		"WHERE (Reference17.Code_S = ?)");
}

TEST(QueryJoinRenderer, LeftJoin_Firebird)
{
	ibQueryIR ir(
		ibJoin(ibScan(wxT("A")), ibScan(wxT("B")),
		       ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("A"), wxT("k")), ibCol(wxT("B"), wxT("k"))),
		       ibQueryJoinType::Left));
	const ibRenderedQuery out = ibQueryRenderer(FbDialect()).Render(ir);
	EXPECT_EQ(Sql(out), "SELECT * FROM A LEFT JOIN B ON (A.k = B.k)");
}

// ON-predicate bind params come BEFORE the WHERE's — matching their position in
// the finished SQL (FROM ... ON, then WHERE).
TEST(QueryJoinRenderer, OnParamsPrecedeWhereParams_Postgres)
{
	ibQueryIR ir(
		ibFilter(
			ibJoin(ibScan(wxT("A")), ibScan(wxT("B")),
			       ibBinOp(ibQueryBinOp::And,
			               ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("A"), wxT("k")), ibCol(wxT("B"), wxT("k"))),
			               ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("B"), wxT("active")), ibConst(ibValue(true))))),
			ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("A"), wxT("y")), ibParam(0))));
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ir);

	EXPECT_EQ(Sql(out),
		"SELECT * FROM A INNER JOIN B "
		"ON ((A.k = B.k) AND (B.active = $1)) "
		"WHERE (A.y = $2)");
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_FALSE(out.m_params[0].m_external);   // ON's Const(true) is bound first
	EXPECT_TRUE(out.m_params[1].m_external);     // WHERE's Param second
	EXPECT_EQ(out.m_params[1].m_externalIndex, 0);
}

// Opaque blob constant — the metadata layer encodes a reference / binary key,
// L2 binds the bytes via SetParamBlob without interpreting them.
TEST(QueryRenderer, BlobConst_BindsAsOpaqueBytes)
{
	const unsigned char ref[4] = { 0x01, 0x02, 0x03, 0x04 };
	ibQueryIR ir(ibFilter(ibScan(wxT("T")),
		ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("ref_col")), ibConstBlob(ref, sizeof(ref)))));
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect()).Render(ir);

	EXPECT_EQ(Sql(out), "SELECT * FROM T WHERE (ref_col = ?)");
	ASSERT_EQ(out.m_params.size(), 1u);
	EXPECT_FALSE(out.m_params[0].m_external);
	EXPECT_TRUE(out.m_params[0].m_isBlob);
	EXPECT_EQ(out.m_params[0].m_blob.GetDataLen(), 4u);
}

// --- window functions: OVER (…) on a Func -----------------------------------
//
// A window is a MODIFIER of a call, not a node of its own (databaseQueryBuilder.h, m_over), so
// these tests pin the two halves that a caller cannot see from the IR: WHERE the clause lands in
// the text, and WHICH frame is spelled. The frame is the part worth guarding — it is the whole
// reason the enum has no "Default" member.

// NULL is the least of all in the platform's order, and an engine that puts it last is told so - but for a page by the
// fields of the table it reads, which walks its index in the engine's own order (2026-12-27: a report's group with no
// contract stood first on Firebird and last on PostgreSQL).
TEST(QueryRenderer, AnOrderSaysWhereNullStandsUnlessAPageWalksItsIndex)
{
	const auto sorted = [](const ibQueryRelPtr& rel, const ibQueryExprPtr& key, ibQuerySortDir dir) {
		std::vector<ibQuerySortKey> keys(1);
		keys[0].m_expr = key;
		keys[0].m_dir = dir;
		return ibSort(rel, keys);
	};
	const auto ordered = [&sorted](ibQuerySortDir dir) { return sorted(ibScan(wxT("T")), ibCol(wxT("code")), dir); };
	const auto sql = [](const ibDialectDictionary& dialect, const ibQueryRelPtr& rel) { return Sql(ibQueryRenderer(dialect).Render(ibQueryIR(rel))); };
	EXPECT_EQ(sql(PgDialect(), ordered(ibQuerySortDir::Asc)), "SELECT * FROM T ORDER BY code ASC NULLS FIRST");
	EXPECT_EQ(sql(PgDialect(), ordered(ibQuerySortDir::Desc)), "SELECT * FROM T ORDER BY code DESC NULLS LAST");
	EXPECT_EQ(sql(PgDialect(), ibLimit(ordered(ibQuerySortDir::Asc), 50)), "SELECT * FROM T ORDER BY code ASC LIMIT 50");

	const ibQueryRelPtr joined = ibJoin(ibScan(wxT("T")), ibScan(wxT("U"), wxT("u0")),
		ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("T"), wxT("maker")), ibCol(wxT("u0"), wxT("id"))), ibQueryJoinType::Left);
	const auto page = [&](const ibQueryExprPtr& key) { return sql(PgDialect(), ibLimit(sorted(joined, key, ibQuerySortDir::Asc), 50)); };
	EXPECT_EQ(page(ibCol(wxT("T"), wxT("code"))).find("NULLS"), std::string::npos);
	EXPECT_NE(page(ibCol(wxT("u0"), wxT("name"))).find("ORDER BY u0.name ASC NULLS FIRST LIMIT 50"), std::string::npos);
	EXPECT_EQ(sql(FbDialect(), ordered(ibQuerySortDir::Asc)), "SELECT * FROM T ORDER BY code ASC");
}

// The running balance. PARTITION BY the key, ORDER BY the period, and the frame written OUT: RANGE
// takes every row sharing this row's period, so a period holding three movements closes at one
// figure whatever order they arrive in.
TEST(QueryRenderer, Window_RunningBalanceNamesItsFrame)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibCol(wxT("wh")), wxEmptyString },
		{ ibCol(wxT("period")), wxEmptyString },
		{ ibWindowed(ibFunc(wxT("SUM"), { ibCol(wxT("qty_N")) }),
		             { { ibCol(wxT("wh")) },
		               { { ibCol(wxT("period")), ibQuerySortDir::Asc } },
		               ibQueryFrame::RangeThroughPeers }), wxT("closing") },
	};
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect())
		.Render(ibQueryIR(ibProject(ibScan(wxT("Reg7_T")), proj)));

	EXPECT_EQ(Sql(out),
		"SELECT wh, period, SUM(qty_N) OVER (PARTITION BY wh ORDER BY period ASC "
		"RANGE BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW) AS closing FROM Reg7_T");
}

// ROWS is the other explicit answer — row by row, valid only where the sort key is unique by
// construction. Same IR, one member changed, and the SQL says which one was meant.
TEST(QueryRenderer, Window_RowsFrameIsTheOtherExplicitAnswer)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibWindowed(ibFunc(wxT("SUM"), { ibCol(wxT("qty_N")) }),
		             { { ibCol(wxT("wh")) },
		               { { ibCol(wxT("line")), ibQuerySortDir::Asc } },
		               ibQueryFrame::RowsThroughCurrent }), wxT("running") },
	};
	const ibRenderedQuery out = ibQueryRenderer(FbDialect())
		.Render(ibQueryIR(ibProject(ibScan(wxT("Reg7")), proj)));

	EXPECT_EQ(Sql(out),
		"SELECT SUM(qty_N) OVER (PARTITION BY wh ORDER BY line ASC "
		"ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW) AS running FROM Reg7");
}

// …and the rows BEFORE this one, this one left out — how far the spans before a row reach, which the
// row's own span must not answer. A calculation record's pieces are the gaps such a walk finds.
TEST(QueryRenderer, Window_RowsBeforeLeavesTheCurrentRowOut)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibWindowed(ibFunc(wxT("MAX"), { ibCol(wxT("e")) }),
		             { { ibCol(wxT("rec")) },
		               { { ibCol(wxT("s")), ibQuerySortDir::Asc }, { ibCol(wxT("e")), ibQuerySortDir::Asc } },
		               ibQueryFrame::RowsBeforeCurrent }), wxT("reach") },
	};
	const ibRenderedQuery out = ibQueryRenderer(FbDialect())
		.Render(ibQueryIR(ibProject(ibScan(wxT("Spans")), proj)));

	EXPECT_EQ(Sql(out),
		"SELECT MAX(e) OVER (PARTITION BY rec ORDER BY s ASC, e ASC "
		"ROWS BETWEEN UNBOUNDED PRECEDING AND 1 PRECEDING) AS reach FROM Spans");
}

// A ranking function takes NO frame — SQL forbids one — and the descending order rides through.
// This is the shape that picks "the record nearest a moment" in one pass.
TEST(QueryRenderer, Window_RankingTakesNoFrame)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibCol(wxT("*")), wxEmptyString },
		{ ibWindowed(ibFunc(wxT("ROW_NUMBER")),
		             { { ibCol(wxT("wh")), ibCol(wxT("goods")) },
		               { { ibCol(wxT("period")), ibQuerySortDir::Desc },
		                 { ibCol(wxT("recorder")), ibQuerySortDir::Desc } },
		               ibQueryFrame::NoFrame }), wxT("rn") },
	};
	const ibRenderedQuery out = ibQueryRenderer(PgDialect())
		.Render(ibQueryIR(ibProject(ibScan(wxT("Reg9")), proj)));

	EXPECT_EQ(Sql(out),
		"SELECT *, ROW_NUMBER() OVER (PARTITION BY wh, goods "
		"ORDER BY period DESC, recorder DESC) AS rn FROM Reg9");
}

// The denominator of a share-of-total: no ORDER BY, so the function folds the whole partition. A
// frame would be about nothing here, and it is DROPPED rather than rendered — engines disagree
// about an unordered RANGE, and the disagreement would be silent.
TEST(QueryRenderer, Window_UnorderedPartitionDropsTheFrame)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibWindowed(ibFunc(wxT("SUM"), { ibCol(wxT("amount_N")) }),
		             { { ibCol(wxT("grp")) }, {}, ibQueryFrame::RangeThroughPeers }), wxT("grp_total") },
	};
	const ibRenderedQuery out = ibQueryRenderer(SqliteDialect())
		.Render(ibQueryIR(ibProject(ibScan(wxT("Sales")), proj)));

	EXPECT_EQ(Sql(out), "SELECT SUM(amount_N) OVER (PARTITION BY grp) AS grp_total FROM Sales");
}

// Binds stay in SQL-TEXT order across the clause: the call's own argument, then the partition
// expression, then the WHERE. RenderExpr appends as it goes, so a window that rendered its
// operands out of order would cross the bind plan exactly the way a BinOp once did.
TEST(QueryRenderer, Window_OperandsBindInTextOrder)
{
	std::vector<ibQueryProjItem> proj = {
		{ ibWindowed(ibFunc(wxT("SUM"), { ibFunc(wxT("COALESCE"), { ibCol(wxT("qty_N")), ibParam(0) }) }),
		             { { ibFunc(wxT("COALESCE"), { ibCol(wxT("wh")), ibParam(1) }) },
		               { { ibCol(wxT("period")), ibQuerySortDir::Asc } },
		               ibQueryFrame::RangeThroughPeers }), wxT("running") },
	};
	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ibQueryIR(
		ibProject(ibFilter(ibScan(wxT("Reg7_T")),
			ibBinOp(ibQueryBinOp::Ge, ibCol(wxT("period")), ibParam(2))), proj)));

	ASSERT_EQ(out.m_params.size(), 3u);
	EXPECT_EQ(out.m_params[0].m_externalIndex, 0);   // inside the call
	EXPECT_EQ(out.m_params[1].m_externalIndex, 1);   // inside PARTITION BY
	EXPECT_EQ(out.m_params[2].m_externalIndex, 2);   // WHERE, last in the text
	EXPECT_TRUE(out.m_sql.Contains(wxT("COALESCE(qty_N, $1)")));
	EXPECT_TRUE(out.m_sql.Contains(wxT("PARTITION BY COALESCE(wh, $2)")));
}

// An engine without window functions is REFUSED, not emulated. The default dictionary is the ANSI
// baseline — what ODBC gets, and what an MSSQL layer would derive from — so this is the live case,
// not a hypothetical one.
TEST(QueryRenderer, Window_RefusedWhereTheEngineHasNone)
{
	const ibDialectDictionary ansi;   // m_features.m_window stays false
	ASSERT_FALSE(ansi.m_features.m_window);

	std::vector<ibQueryProjItem> proj = {
		{ ibWindowed(ibFunc(wxT("SUM"), { ibCol(wxT("qty_N")) }),
		             { { ibCol(wxT("wh")) }, {}, ibQueryFrame::NoFrame }), wxT("total") },
	};
	EXPECT_THROW(ibQueryRenderer(ansi).Render(ibQueryIR(ibProject(ibScan(wxT("Reg7_T")), proj))),
	             ibBackendQueryException);
}

// ===========================================================================
//  WITH — a named query, written once and read by name (2026-08-21)
// ===========================================================================

// ⭐ The shape a PACKAGE already speaks: a statement NAMES its result and later statements read it.
// Substituting that statement's text at every mention costs a second execution the moment there are
// two mentions; `WITH Sales AS (…)` says it once and every mention is a name.
//
// The pin that matters most is the BIND ORDER: the named queries render BEFORE the main select, so
// their parameters take the first placeholders — the order the driver binds in. A CTE written after
// the select would have its values bound to the select's markers, which is silent wrong data rather
// than an error.
TEST(QueryRenderer, With_NamedQueriesComeFirstAndSoDoTheirBinds)
{
	ibQueryIR ir(
		ibFilter(ibScan(wxT("Sales")),
		         ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("Partner")), ibConst(ibValue(ibString(wxT("BETA")))))));
	ir.m_with.push_back({ wxT("Sales"),
		ibFilter(ibScan(wxT("Document_Sales")),
		         ibBinOp(ibQueryBinOp::Gt, ibCol(wxT("Amount")), ibConst(ibValue(ibNumber(100))))) });

	const ibRenderedQuery out = ibQueryRenderer(PgDialect()).Render(ir);
	const std::string sql = Sql(out);
	EXPECT_NE(sql.find("WITH "), std::string::npos) << sql;
	// The named query stands before the select that reads it…
	EXPECT_LT(sql.find("WITH "), sql.find("FROM Sales")) << sql;
	EXPECT_NE(sql.find("AS (SELECT * FROM Document_Sales"), std::string::npos) << sql;

	// …and so do its binds: the CTE's value is placeholder 1, the outer WHERE's is 2.
	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_EQ(out.m_params[0].m_value.GetString(), wxT("100"));
	EXPECT_EQ(out.m_params[1].m_value.GetString(), wxT("BETA"));
}

// TWO NAMED QUERIES, in the order they were declared — an engine reads them top to bottom, so one
// that mentions another has to come after it. The list keeps the caller's order and does not sort.
TEST(QueryRenderer, With_KeepsTheDeclaredOrder)
{
	ibQueryIR ir(ibScan(wxT("Second")));
	ir.m_with.push_back({ wxT("First"),  ibScan(wxT("A")) });
	ir.m_with.push_back({ wxT("Second"), ibScan(wxT("First")) });

	const std::string sql = Sql(ibQueryRenderer(SqliteDialect()).Render(ir));
	ASSERT_NE(sql.find("First"), std::string::npos) << sql;
	EXPECT_LT(sql.find("First"), sql.find("Second")) << sql;
	EXPECT_NE(sql.find("WITH First AS (SELECT * FROM A), Second AS (SELECT * FROM First)"), std::string::npos) << sql;
}

// AN ENGINE WITHOUT `WITH` IS REFUSED, NOT REWRITTEN. Inlining the named query as a nested source
// would be L2 answering a question about the query's SHAPE — which belongs to the tier that built
// it, the same rule the OVER clause follows. The ANSI baseline is the live case (ODBC).
TEST(QueryRenderer, With_RefusedWhereTheEngineHasNone)
{
	const ibDialectDictionary ansi;
	ASSERT_FALSE(ansi.m_features.m_cte);

	ibQueryIR ir(ibScan(wxT("Sales")));
	ir.m_with.push_back({ wxT("Sales"), ibScan(wxT("Document_Sales")) });
	EXPECT_THROW(ibQueryRenderer(ansi).Render(ir), ibBackendQueryException);
}

// …and the engines that DO have it say so — the flag is read by the renderer, and by the tier that
// decides whether a named result may travel as a CTE at all.
TEST(QueryRenderer, With_EveryProductionDialectHasIt)
{
	EXPECT_TRUE(PgDialect().m_features.m_cte);
	EXPECT_TRUE(FbDialect().m_features.m_cte);        // FB 2.1+
	EXPECT_TRUE(SqliteDialect().m_features.m_cte);    // SQLite 3.8.3+
}

// ===========================================================================
//  WITH RECURSIVE — «in hierarchy» walked by the server (2026-09-29)
// ===========================================================================

namespace {

// The shape dbTableProvider's BuildSubtreeIn builds: a recursive named query — the root, then every row whose
// parent is already in — handed along BY THE CONDITION (ibQueryExpr::m_with), and the column tested against it.
ibQueryExprPtr InSubtreeOf(const ibString& name, const ibString& column, const ibString& root, bool dropsRepeats)
{
	const ibQueryRelPtr start = ibProject(
		ibFilter(ibScan(wxT("Reference9")), ibIn(ibCol(wxT("ref_RRRef")), { ibConst(ibValue(root)) })),
		{ ibQueryProjItem{ ibCol(wxT("ref_RRRef")), wxT("k") } });
	const ibQueryRelPtr step = ibProject(
		ibJoin(ibScan(wxT("Reference9"), wxT("t")), ibScan(name, wxT("w")),
			ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("t"), wxT("parent_RRRef")), ibCol(wxT("w"), wxT("k")))),
		{ ibQueryProjItem{ ibCol(wxT("t"), wxT("ref_RRRef")), wxT("k") } });
	auto walk = std::make_shared<ibQueryCte>();
	walk->m_name      = name;
	walk->m_query     = dropsRepeats ? ibUnion(start, step) : ibUnionAll(start, step);
	walk->m_recursive = true;
	ibQueryExprPtr in = ibInQuery(ibCol(column), ibProject(ibScan(name), { ibQueryProjItem{ ibCol(wxT("k")), wxEmptyString } }));
	in->m_with = walk;
	return in;
}

} // namespace

// ⭐ THE CONDITION HANDS ITS DECLARATION ALONG and the statement declares it ahead of the select: an engine may
// not nest WITH where it is used (Firebird does not). The root binds FIRST — the WITH is written first — and the
// outer value after it; the tree is walked by UNION ALL on Firebird, the only form it takes there.
TEST(QueryRenderer, WithRecursive_TheConditionsWalkIsDeclaredFirstAndBindsFirst)
{
	ibQueryIR ir(ibFilter(ibScan(wxT("Document5")),
		ibBinOp(ibQueryBinOp::And,
			InSubtreeOf(wxT("q_t1"), wxT("item_RRRef"), wxT("ROOT"), /*dropsRepeats*/ false),
			ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("code_S")), ibConst(ibValue(ibString(wxT("OUTER"))))))));

	const ibRenderedQuery out = ibQueryRenderer(FbDialect()).Render(ir);
	const std::string sql = Sql(out);
	EXPECT_EQ(sql.find("WITH RECURSIVE q_t1 AS (SELECT "), 0u) << sql;
	EXPECT_NE(sql.find(" UNION ALL SELECT "), std::string::npos) << sql;
	EXPECT_NE(sql.find("INNER JOIN q_t1"), std::string::npos) << sql;
	EXPECT_NE(sql.find("(item_RRRef IN (SELECT k FROM q_t1))"), std::string::npos) << sql;
	EXPECT_LT(sql.find("WITH RECURSIVE"), sql.find("FROM Document5")) << sql;

	ASSERT_EQ(out.m_params.size(), 2u);
	EXPECT_EQ(out.m_params[0].m_value.GetString(), wxT("ROOT"));
	EXPECT_EQ(out.m_params[1].m_value.GetString(), wxT("OUTER"));
}

// Where the engine allows UNION in the recursive part it is used: a row already produced is dropped, which is
// what ends a corrupt parent chain that loops back on itself.
TEST(QueryRenderer, WithRecursive_UnionWhereTheEngineAllowsIt)
{
	ASSERT_TRUE(PgDialect().m_features.m_recursiveCteUnion);
	ASSERT_FALSE(FbDialect().m_features.m_recursiveCteUnion);
	ibQueryIR ir(ibFilter(ibScan(wxT("Document5")), InSubtreeOf(wxT("q_t1"), wxT("item_RRRef"), wxT("ROOT"), /*dropsRepeats*/ true)));
	const std::string sql = Sql(ibQueryRenderer(PgDialect()).Render(ir));
	EXPECT_NE(sql.find(" UNION SELECT "), std::string::npos) << sql;
	EXPECT_EQ(sql.find(" UNION ALL "), std::string::npos) << sql;
}

// TWO CONDITIONS ASKING FOR THE SAME WALK share one declaration: the name says which walk it is.
TEST(QueryRenderer, WithRecursive_OneDeclarationPerWalk)
{
	ibQueryIR ir(ibFilter(ibScan(wxT("Document5")),
		ibBinOp(ibQueryBinOp::Or,
			InSubtreeOf(wxT("q_t1"), wxT("item_RRRef"), wxT("ROOT"), false),
			InSubtreeOf(wxT("q_t1"), wxT("other_RRRef"), wxT("ROOT"), false))));
	const std::string sql = Sql(ibQueryRenderer(FbDialect()).Render(ir));
	const size_t first = sql.find("q_t1 AS (");
	ASSERT_NE(first, std::string::npos) << sql;
	EXPECT_EQ(sql.find("q_t1 AS (", first + 1), std::string::npos) << sql;
}

// THE TEXT SAYS THE PLACE OF A WALK, NOT WHERE IT STARTS: its name is made of the values it is asked from, and written out
// it gave one question a text of its own for every value - the server prepared each anew.
TEST(QueryRenderer, WithRecursive_TheTextIsTheSameWhateverItStartsFrom)
{
	const auto asked = [](const ibString& name, const ibString& root) {
		ibQueryIR ir(ibFilter(ibScan(wxT("Document5")),
			ibBinOp(ibQueryBinOp::Or,
				InSubtreeOf(name + wxT("a"), wxT("item_RRRef"), root, false),
				InSubtreeOf(name + wxT("b"), wxT("other_RRRef"), root, false))));
		return ibQueryRenderer(FbDialect()).Render(ir);
	};
	const ibRenderedQuery one = asked(wxT("q_t8aa2dec1"), wxT("ACC10")), other = asked(wxT("q_t3b628d7f"), wxT("ACC20"));
	EXPECT_EQ(Sql(one), Sql(other));
	EXPECT_EQ(Sql(one).find("8aa2dec1"), std::string::npos) << Sql(one);
	EXPECT_NE(Sql(one).find("q_t1 AS ("), std::string::npos) << Sql(one);
	EXPECT_NE(Sql(one).find("q_t2 AS ("), std::string::npos) << Sql(one);   // two walks stay two
	ASSERT_EQ(one.m_params.size(), 2u);
	EXPECT_EQ(one.m_params[0].m_value.GetString(), wxT("ACC10"));
	EXPECT_EQ(other.m_params[0].m_value.GetString(), wxT("ACC20"));
}

// A CLASS OF CHARACTERS IS NO LIKE'S: the server looked for the brackets and answered nothing.
TEST(QueryRenderer, LikeWithAClass_IsAskedBySimilarTo)
{
	const auto asked = [](const ibString& pattern) {
		return ibQueryIR(ibFilter(ibScan(wxT("Reference9")), ibBinOp(ibQueryBinOp::Like, ibCol(wxT("code_S")), ibConst(ibValue(pattern)))));
	};
	const ibRenderedQuery digits = ibQueryRenderer(FbDialect()).Render(asked(wxT("[0-9][^A-C]+%")));
	EXPECT_NE(Sql(digits).find("SIMILAR TO UPPER("), std::string::npos) << Sql(digits);
	EXPECT_NE(Sql(digits).find("ESCAPE '~'"), std::string::npos) << Sql(digits);
	ASSERT_EQ(digits.m_params.size(), 1u);
	EXPECT_EQ(digits.m_params[0].m_value.GetString(), wxT("[0-9][^A-C]~+%"));   // what means more there than here is escaped

	const std::string plain = Sql(ibQueryRenderer(FbDialect()).Render(asked(wxT("A[%"))));   // nothing closes it: itself
	EXPECT_EQ(plain.find("SIMILAR"), std::string::npos) << plain;

	ibDialectDictionary bare;
	ibQueryIR ir = asked(wxT("[0-9]"));
	EXPECT_THROW(ibQueryRenderer(bare).Render(ir), ibBackendQueryException);
}

// AN ENGINE THAT CANNOT WALK A TREE IS REFUSED, not handed text it would reject — the tier that builds the
// condition asks first (ibCanWalkTree) and reads the subtree itself there.
TEST(QueryRenderer, WithRecursive_RefusedWhereTheEngineCannotWalk)
{
	ibDialectDictionary plain;
	plain.m_features.m_cte = true;
	ASSERT_FALSE(plain.m_features.m_recursiveCte);
	ibQueryIR ir(ibFilter(ibScan(wxT("Document5")), InSubtreeOf(wxT("q_t1"), wxT("item_RRRef"), wxT("ROOT"), false)));
	EXPECT_THROW(ibQueryRenderer(plain).Render(ir), ibBackendQueryException);

	EXPECT_TRUE(PgDialect().m_features.m_recursiveCte);
	EXPECT_TRUE(FbDialect().m_features.m_recursiveCte);
	EXPECT_TRUE(SqliteDialect().m_features.m_recursiveCte);
}

// A TEMPLATE'S OPERANDS ARE BOUND WHERE ITS TEXT NAMES THEM, whatever order the dialect spells them in. Filled one after another, a date
// was bound into Firebird's count, and PostgreSQL's DATEDIFF, which writes the second date first, took one for the other (2026-12-31).
TEST(QueryRenderer, ATemplatesOperandsAreBoundWhereItsTextNamesThem)
{
	const auto bound = [](const ibDialectDictionary& dialect, const ibQueryExprPtr& expr) {
		ibQueryIR ir(ibProject(ibScan(wxT("T")), { ibQueryProjItem{ expr, wxT("x") } }));
		std::vector<int> order;
		for (const ibQueryParam& param : ibQueryRenderer(dialect).Render(ir).m_params)
			order.push_back(param.m_externalIndex);
		return order;
	};
	const ibQueryExprPtr moved = ibDateAdd(ibParam(0), ibTotalsPeriod::Day, ibParam(1));
	const ibQueryExprPtr between = ibDateDiff(ibParam(0), ibParam(1), ibTotalsPeriod::Day);
	EXPECT_EQ(bound(FbDialect(), moved), (std::vector<int>{ 1, 0, 0 }));   // the count, held to what the date has before it, and the date
	EXPECT_EQ(bound(PgDialect(), moved), (std::vector<int>{ 0, 1, 0 }));
	EXPECT_EQ(bound(SqliteDialect(), moved), (std::vector<int>{ 0, 1 }));
	EXPECT_EQ(bound(FbDialect(), between), (std::vector<int>{ 0, 1 }));
	EXPECT_EQ(bound(PgDialect(), between), (std::vector<int>{ 1, 0 }));
}
