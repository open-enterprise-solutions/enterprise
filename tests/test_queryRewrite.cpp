// L4 — optimizer rewrite pass tests (queryRewrite.{h,cpp}).
//
// Golden "AST -> AST": parse text, run ibQueryRewrite::Rewrite, assert the rewritten
// tree shape. Pure — no metadata, no database (same harness tier as the parser tests).
//
// Rule 1 — negation normalization: NOT absorbed into comparisons / node-negation
// flags / De Morgan; truthy NOT col -> col = FALSE.
// Rule 2 — FROM-subquery flattening: a plain inner projection merges into the outer
// query (one server-side SELECT instead of a RAM-materialised ibSubqueryQueryable).
// Rule 2b — the reader's conditions go down: an AND-term of the outer WHERE over a nested
// FROM's outputs moves into it, where the answer is the same (query-builder.md § 4.2).
// Rule 3 — the rows one level down: an expression the row road cannot compute where it
// stands (through a walk, or filtered / sorted over a join, or folded in a HAVING over one) is computed over them.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "core/query/queryParser.h"
#include "core/query/queryRefusal.h"
#include "core/query/queryRender.h"   // ibRenderQueryExpr - what a sort target says
#include "core/query/queryRewrite.h"

#include <algorithm>   // std::find — what the rows one level down carry

namespace {

ibQuerySelectPtr ParseAndRewrite(const ibString& text)
{
	ibQueryParser parser;
	ibQuerySelectPtr ast = parser.Parse(text);
	EXPECT_TRUE(ast != nullptr);
	return ibQueryRewrite::Rewrite(*ast);
}

} // namespace

//////////////////////////////////////////////////////////////////////
// Rule 1 — negation normalization
//////////////////////////////////////////////////////////////////////

TEST(QueryRewrite, NotCompare_BecomesInvertedCompare)
{
	auto sel = ParseAndRewrite(wxT("SELECT * FROM Catalog.Products WHERE NOT (Code = 5)"));
	ASSERT_TRUE(sel->m_where != nullptr);
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_cmp, ibQueryCompareOp::Ne);
	EXPECT_EQ(sel->m_where->m_lhs->m_path[0], wxT("Code"));
}

TEST(QueryRewrite, NotOrderedCompare_InvertsOperator)
{
	auto sel = ParseAndRewrite(wxT("SELECT * FROM Catalog.Products WHERE NOT (Price < 100)"));
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_cmp, ibQueryCompareOp::Ge);
}

TEST(QueryRewrite, DoubleNot_Eliminated)
{
	auto sel = ParseAndRewrite(wxT("SELECT * FROM Catalog.Products WHERE NOT NOT (Price < 100)"));
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_cmp, ibQueryCompareOp::Lt);
}

TEST(QueryRewrite, DeMorgan_NotOverOr_BecomesAndOfInverted)
{
	auto sel = ParseAndRewrite(wxT("SELECT * FROM Catalog.Products WHERE NOT (Code = 1 OR Price = 2)"));
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_FALSE(sel->m_where->m_isOr);   // OR -> AND
	EXPECT_EQ(sel->m_where->m_lhs->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_lhs->m_cmp, ibQueryCompareOp::Ne);
	EXPECT_EQ(sel->m_where->m_rhs->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_rhs->m_cmp, ibQueryCompareOp::Ne);
}

TEST(QueryRewrite, NotLike_TogglesNodeNegation)
{
	// A STRING LITERAL IS DOUBLE-QUOTED. `'a%'` is a DATE literal in this dialect, and it used to
	// parse here only because a failed date parse was ignored and left the value empty — the pattern
	// this test names was never actually in the query it built (the lexer says so out loud now).
	auto sel = ParseAndRewrite(wxT("SELECT * FROM Catalog.Products WHERE NOT (Name LIKE \"a%\")"));
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Like);
	EXPECT_TRUE(sel->m_where->m_negated);
}

TEST(QueryRewrite, NotTruthyColumn_BecomesEqualsFalse)
{
	auto sel = ParseAndRewrite(wxT("SELECT * FROM Catalog.Products WHERE NOT IsFolder"));
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_cmp, ibQueryCompareOp::Eq);
	EXPECT_EQ(sel->m_where->m_lhs->m_path[0], wxT("IsFolder"));
	ASSERT_EQ(sel->m_where->m_rhs->m_kind, ibQueryAstExprKind::Literal);
	ASSERT_EQ(sel->m_where->m_rhs->m_literal.GetType(), ibValueTypes::TYPE_BOOLEAN);
	EXPECT_FALSE(sel->m_where->m_rhs->m_literal.GetBoolean());
}

//////////////////////////////////////////////////////////////////////
// Rule 2 — FROM-subquery flattening
//////////////////////////////////////////////////////////////////////

TEST(QueryRewrite, FlattenSimpleSubquery_MergesFromAndWhere)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT Code, Price FROM Catalog.Products WHERE Price > 100) AS s WHERE Code = 5"));

	// FROM collapsed onto the real source
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	ASSERT_EQ(sel->m_from.m_name.size(), 2u);
	EXPECT_EQ(sel->m_from.m_name[0], wxT("Catalog"));
	EXPECT_EQ(sel->m_from.m_name[1], wxT("Products"));

	// WHERE = And(outer, inner)
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_FALSE(sel->m_where->m_isOr);
	EXPECT_EQ(sel->m_where->m_lhs->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_lhs->m_lhs->m_path[0], wxT("Code"));
	EXPECT_EQ(sel->m_where->m_rhs->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_rhs->m_lhs->m_path[0], wxT("Price"));
	EXPECT_EQ(sel->m_where->m_rhs->m_cmp, ibQueryCompareOp::Gt);
}

TEST(QueryRewrite, Flatten_SubstitutesAliasedDotWalk)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT pn FROM (SELECT Producer.Name AS pn FROM Catalog.Products) AS s WHERE pn LIKE \"a%\""));

	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);

	// projection re-expanded into the dot-walk, output name preserved via the alias
	ASSERT_EQ(sel->m_projections.size(), 1u);
	ASSERT_EQ(sel->m_projections[0].m_expr->m_path.size(), 2u);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[0], wxT("Producer"));
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[1], wxT("Name"));
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("pn"));

	// WHERE references the substituted path too
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Like);
	ASSERT_EQ(sel->m_where->m_lhs->m_path.size(), 2u);
	EXPECT_EQ(sel->m_where->m_lhs->m_path[0], wxT("Producer"));
}

TEST(QueryRewrite, Flatten_ASortByAnOutputStaysThatOutputs)
{
	// The outer's A is the nested query's B: merged, the sort is by the price — it took the nested query's own A.
	auto sel = ParseAndRewrite(
		wxT("SELECT N.A AS B, N.B AS A FROM (SELECT P.Code AS A, P.Price AS B FROM Catalog.Products AS P) AS N ORDER BY A"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	ASSERT_EQ(sel->m_orderBy.size(), 1u);
	EXPECT_EQ(ibQuerySortTarget(*sel, sel->m_orderBy[0].m_expr)->m_path.back(), wxT("Price"));
}

TEST(QueryRewrite, Flatten_ASortByAFoldStaysTheFolds)
{
	// A is the sum, though the nested query has a field A of its own.
	auto sel = ParseAndRewrite(
		wxT("SELECT N.Code, SUM(N.X) AS A FROM (SELECT Code, Price AS X, Cost AS A FROM Catalog.Products) AS N GROUP BY N.Code ORDER BY A"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	ASSERT_EQ(sel->m_orderBy.size(), 1u);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_path, (std::vector<ibString>{ wxT("A") }));
}

TEST(QueryRewrite, Flatten_ASortByAFieldCalledAsAnotherOutputStaysNested)
{
	// The code is sorted by, and the merged query's own output Code is the price: merged, the sort would be the price's.
	auto sel = ParseAndRewrite(
		wxT("SELECT N.B AS Code, N.A AS Other FROM (SELECT Code AS A, Price AS B FROM Catalog.Products) AS N ORDER BY N.A"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);
	// …the same field under its own name is no other output.
	sel = ParseAndRewrite(wxT("SELECT N.Code AS Code FROM (SELECT Code FROM Catalog.Products) AS N ORDER BY N.Code"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
}

TEST(QueryRewrite, Flatten_AWalkOnFromAnOutputCalledAsTheInnerSourceStaysNested)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT N.Unit AS P FROM (SELECT P.Unit AS Unit FROM Catalog.Products AS P) AS N ORDER BY P.Description"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);
}

TEST(QueryRewrite, Flatten_OuterStarTakesInnerProjection)
{
	auto sel = ParseAndRewrite(wxT("SELECT * FROM (SELECT Code FROM Catalog.Products) AS s"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	EXPECT_FALSE(sel->m_selectAll);
	ASSERT_EQ(sel->m_projections.size(), 1u);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[0], wxT("Code"));
}

TEST(QueryRewrite, Flatten_StripsOuterAliasQualifier)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT s.Code FROM (SELECT * FROM Catalog.Products) AS s WHERE s.Code = 1"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	ASSERT_EQ(sel->m_projections[0].m_expr->m_path.size(), 1u);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[0], wxT("Code"));
	ASSERT_EQ(sel->m_where->m_lhs->m_path.size(), 1u);
	EXPECT_EQ(sel->m_where->m_lhs->m_path[0], wxT("Code"));
}

TEST(QueryRewrite, Flatten_NestedSubqueries_CollapseBothLevels)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT Code FROM (SELECT Code FROM Catalog.Products WHERE Price > 1) AS a WHERE Code <> 0) AS b"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	ASSERT_EQ(sel->m_from.m_name.size(), 2u);
	EXPECT_EQ(sel->m_from.m_name[1], wxT("Products"));
	// WHERE = And(middle, innermost)
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_FALSE(sel->m_where->m_isOr);
	EXPECT_EQ(sel->m_where->m_lhs->m_cmp, ibQueryCompareOp::Ne);
	EXPECT_EQ(sel->m_where->m_rhs->m_cmp, ibQueryCompareOp::Gt);
}

// ⭐ A TABLE OF A REGISTER IS CUT BY WHAT IS READ OF IT (#848), so a nested query over one says how many rows there are:
// merged into a reader that leaves a field of it out, the rows would be fewer.
TEST(QueryRewrite, NoFlatten_ARegistersTableTheOuterReadsInPart)
{
	for (const wxChar* text : {
		wxT("SELECT N.Item, N.Q FROM (SELECT B.Item, B.Warehouse, B.QuantityBalance AS Q FROM AccumulationRegister.Stock.Balance() AS B) AS N"),
		wxT("SELECT COUNT(*) AS C FROM (SELECT B.Item, B.Warehouse FROM AccumulationRegister.Stock.Balance() AS B) AS N"),
		wxT("SELECT N.Item FROM (SELECT * FROM AccumulationRegister.Stock.Balance() AS B) AS N"),
		// a sort by the outer's own output is no read of the field called the same
		wxT("SELECT N.Item AS Warehouse FROM (SELECT B.Item, B.Warehouse FROM AccumulationRegister.Stock.Balance() AS B) AS N ORDER BY Warehouse") })
		EXPECT_TRUE(ParseAndRewrite(text)->m_from.m_subquery != nullptr) << ibString(text).ToStdString();
}

// …and one read whole outside, or under SELECT *, is merged as any other: the rows are the same.
TEST(QueryRewrite, Flatten_ARegistersTableTheOuterReadsWhole)
{
	for (const wxChar* text : {
		wxT("SELECT N.Q FROM (SELECT B.Item, B.Warehouse, B.QuantityBalance AS Q FROM AccumulationRegister.Stock.Balance() AS B) AS N WHERE N.Item = &Item ORDER BY N.Warehouse"),
		wxT("SELECT * FROM (SELECT B.Item, B.Warehouse FROM AccumulationRegister.Stock.Balance() AS B) AS N") })
		EXPECT_TRUE(ParseAndRewrite(text)->m_from.m_subquery == nullptr) << ibString(text).ToStdString();
}

//////////////////////////////////////////////////////////////////////
// Rule 2b — the reader's conditions go down into a nested FROM
//////////////////////////////////////////////////////////////////////

namespace {

// A nested query no flattening takes up: the join keeps it nested, so where a condition went stays visible.
const wxChar* const kJoinedGoods = wxT("(SELECT P.Code AS Code, U.Name AS Unit, P.Price AS Price FROM Catalog.Products AS P ")
                                   wxT("INNER JOIN Catalog.Units AS U ON U.Ref = P.Unit) AS T");

}

// ⭐ A REPORT'S FILTER OVER AN AUTHOR'S QUERY GOES INTO IT. The composer writes `SELECT … FROM (<author's>) AS AuthorQuery
// WHERE …`, and an author's query with a join is never flattened: the filter stood over the finished rows, and a
// balance in it was computed for every warehouse before one was picked. A term over an output is the same condition
// over the expression the output stands for, so it is stated there.
TEST(QueryRewrite, PassDown_AConditionOverAnOutputGoesIntoTheNestedQuery)
{
	auto sel = ParseAndRewrite(ibString(wxT("SELECT T.Code FROM ")) + kJoinedGoods + wxT(" WHERE T.Unit = &U"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_where == nullptr) << "nothing of the filter is left over the finished rows";
	const ibQueryAstExprPtr& inner = sel->m_from.m_subquery->m_where;
	ASSERT_TRUE(inner != nullptr);
	ASSERT_EQ(inner->m_kind, ibQueryAstExprKind::Compare);
	ASSERT_EQ(inner->m_lhs->m_path.size(), 2u);
	EXPECT_EQ(inner->m_lhs->m_path[0], wxT("U"));
	EXPECT_EQ(inner->m_lhs->m_path[1], wxT("Name"));
	EXPECT_EQ(inner->m_rhs->m_kind, ibQueryAstExprKind::Param);
}

// …a register's table among its sources included: there the condition is the table's own to compute by. Over a LEFT
// join it stands in the nested query's WHERE, after the join, as it stood outside — not in the table, which would keep
// the rows the table has none for (the lowering hands a WHERE term to no source on the side a join pads).
TEST(QueryRewrite, PassDown_AConditionOverARegistersTableGoesIntoTheNestedQuery)
{
	for (const wxChar* join : { wxT("INNER"), wxT("LEFT") }) {
		auto sel = ParseAndRewrite(ibString(wxT("SELECT Q.Item, Q.Qty FROM (SELECT G.Ref AS Item, S.Warehouse AS Warehouse, ")
			wxT("S.QuantityBalance AS Qty FROM Catalog.Goods AS G ")) + join +
			wxT(" JOIN AccumulationRegister.Stock.Balance() AS S ON S.Item = G.Ref) AS Q WHERE Q.Warehouse = &W"));
		ASSERT_TRUE(sel->m_from.m_subquery != nullptr) << join;
		EXPECT_TRUE(sel->m_where == nullptr) << join;
		const ibQuerySelect& inner = *sel->m_from.m_subquery;
		ASSERT_TRUE(inner.m_where != nullptr) << join;
		EXPECT_EQ(inner.m_where->m_lhs->m_path[0], wxT("S")) << join;
		EXPECT_EQ(inner.m_where->m_lhs->m_path[1], wxT("Warehouse")) << join;
		ASSERT_EQ(inner.m_joins.size(), 1u);
		EXPECT_TRUE(inner.m_joins[0].m_source.m_args.empty()) << "the table's own arguments are not written into";
	}
}

// Over a fold, a term over a figure is a condition on the groups and a term over a key one on the rows — the nested
// query's own rule deals them (SortConditionsByFold).
TEST(QueryRewrite, PassDown_OverAFoldAFigureGoesToHavingAndAKeyToWhere)
{
	auto sel = ParseAndRewrite(wxT("SELECT T.Code FROM (SELECT P.Code AS Code, SUM(P.Price) AS Total FROM Catalog.Products AS P ")
		wxT("GROUP BY P.Code) AS T WHERE T.Total > 100 AND T.Code = 5"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_where == nullptr);
	const ibQuerySelect& inner = *sel->m_from.m_subquery;
	ASSERT_TRUE(inner.m_having != nullptr);
	EXPECT_EQ(inner.m_having->m_lhs->m_kind, ibQueryAstExprKind::Func);
	EXPECT_EQ(inner.m_having->m_cmp, ibQueryCompareOp::Gt);
	ASSERT_TRUE(inner.m_where != nullptr);
	EXPECT_EQ(inner.m_where->m_lhs->m_path.back(), wxT("Code"));
}

// A question put to a figure is computed by no HAVING: the condition stays with the reader (2026-12-30).
TEST(QueryRewrite, PassDown_KeepsAConditionOverACastOfAFigure)
{
	auto sel = ParseAndRewrite(wxT("SELECT T.Code FROM (SELECT P.Code AS Code, CAST(SUM(P.Price) AS Number(15, 2)) AS Total FROM Catalog.Products AS P ")
		wxT("GROUP BY P.Code) AS T WHERE T.Total > 100"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_where != nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_having == nullptr);
}

// …and it goes on down, through every nested query that only passes its fields on.
TEST(QueryRewrite, PassDown_ReachesTheQueryNestedUnderTheNext)
{
	auto sel = ParseAndRewrite(wxT("SELECT A.Code FROM (SELECT M.Code AS Code, M.Unit AS Unit FROM ")
		wxT("(SELECT P.Code AS Code, U.Name AS Unit FROM Catalog.Products AS P INNER JOIN Catalog.Units AS U ON U.Ref = P.Unit) AS M) AS A ")
		wxT("WHERE A.Code = 5"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_where == nullptr);
	const ibQuerySelect& inner = *sel->m_from.m_subquery;
	ASSERT_TRUE(inner.m_where != nullptr);
	EXPECT_EQ(inner.m_where->m_lhs->m_path[0], wxT("P"));
	EXPECT_EQ(inner.m_where->m_lhs->m_path[1], wxT("Code"));
}

// What a condition below would answer differently stays where it was written: a TOP or a window decides which rows
// there are before any filter, a nested select is a scope of its own, a name the nested query does not output must go
// on failing as it does, a RIGHT join pads the nested query, and beside another table a bare name may be that table's.
TEST(QueryRewrite, PassDown_KeepsWhatAConditionBelowWouldAnswerDifferently)
{
	const ibString joined = wxT(" FROM Catalog.Products AS P INNER JOIN Catalog.Units AS U ON U.Ref = P.Unit");
	for (const ibString& text : {
	         wxT("SELECT T.Code FROM (SELECT TOP 10 P.Code AS Code") + joined + wxT(") AS T WHERE T.Code = 5"),
	         wxT("SELECT T.Code FROM (SELECT P.Code AS Code, SUM(P.Price) OVER U.Name AS Running") + joined +
	             wxT(") AS T WHERE T.Code = 5"),
	         ibString(wxT("SELECT T.Code FROM ")) + kJoinedGoods + wxT(" WHERE T.Code IN (SELECT O.Code FROM Catalog.Owners AS O)"),
	         ibString(wxT("SELECT T.Code FROM ")) + kJoinedGoods + wxT(" WHERE T.Weight > 5"),
	         ibString(wxT("SELECT T.Code FROM ")) + kJoinedGoods + wxT(" RIGHT JOIN Catalog.Owners AS O ON O.Code = T.Code ")
	             wxT("WHERE T.Code = 5"),
	         ibString(wxT("SELECT T.Code FROM ")) + kJoinedGoods + wxT(" INNER JOIN Catalog.Owners AS O ON O.Code = T.Code ")
	             wxT("WHERE Unit = \"kg\"") }) {
		auto sel = ParseAndRewrite(text);
		ASSERT_TRUE(sel->m_from.m_subquery != nullptr) << text.ToStdString();
		EXPECT_TRUE(sel->m_where != nullptr) << text.ToStdString();
		EXPECT_TRUE(sel->m_from.m_subquery->m_where == nullptr) << text.ToStdString();
	}
}

// ⭐ BESIDE THE READER'S OWN JOIN, a condition on the nested query alone is the same said before the join: an inner or a
// left join keeps every row the FROM gives. So it goes down — and into a nested query the reader joins INNER as well.
TEST(QueryRewrite, PassDown_PassesUnderTheReadersOwnJoin)
{
	for (const wxChar* join : { wxT("INNER"), wxT("LEFT") }) {
		auto sel = ParseAndRewrite(ibString(wxT("SELECT T.Code, O.Name FROM ")) + kJoinedGoods + wxT(" ") + join +
			wxT(" JOIN Catalog.Owners AS O ON O.Code = T.Code WHERE T.Unit = &U"));
		ASSERT_TRUE(sel->m_from.m_subquery != nullptr) << join;
		EXPECT_TRUE(sel->m_where == nullptr) << join;
		ASSERT_TRUE(sel->m_from.m_subquery->m_where != nullptr) << join;
		EXPECT_EQ(sel->m_from.m_subquery->m_where->m_lhs->m_path[0], wxT("U")) << join;
	}
	auto sel = ParseAndRewrite(ibString(wxT("SELECT O.Name, T.Code FROM Catalog.Owners AS O INNER JOIN ")) + kJoinedGoods +
		wxT(" ON T.Code = O.Code WHERE T.Unit = &U AND O.Name = &N"));
	ASSERT_EQ(sel->m_joins.size(), 1u);
	ASSERT_TRUE(sel->m_joins[0].m_source.m_subquery != nullptr);
	ASSERT_TRUE(sel->m_joins[0].m_source.m_subquery->m_where != nullptr);
	EXPECT_EQ(sel->m_joins[0].m_source.m_subquery->m_where->m_lhs->m_path[1], wxT("Name"));
	ASSERT_TRUE(sel->m_where != nullptr) << "the owners' own term stays the reader's";
	EXPECT_EQ(sel->m_where->m_lhs->m_path[0], wxT("O"));
}

// …and into every branch of a UNION, said over the field each branch holds at the place of the output.
TEST(QueryRewrite, PassDown_GoesIntoEveryBranchOfAUnion)
{
	auto sel = ParseAndRewrite(wxT("SELECT T.Code FROM (SELECT P.Code AS Code FROM Catalog.Products AS P ")
		wxT("INNER JOIN Catalog.Units AS U ON U.Ref = P.Unit UNION ALL SELECT O.Code FROM Catalog.Owners AS O) AS T WHERE T.Code = 5"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_where == nullptr);
	const ibQuerySelect& first = *sel->m_from.m_subquery;
	ASSERT_TRUE(first.m_where != nullptr);
	EXPECT_EQ(first.m_where->m_lhs->m_path[0], wxT("P"));
	ASSERT_EQ(first.m_unions.size(), 1u);
	ASSERT_TRUE(first.m_unions[0]->m_where != nullptr);
	EXPECT_EQ(first.m_unions[0]->m_where->m_lhs->m_path[0], wxT("O"));
	EXPECT_EQ(first.m_unions[0]->m_where->m_lhs->m_path[1], wxT("Code"));
}

// …and a term that can go goes, beside one that cannot.
TEST(QueryRewrite, PassDown_DealsTheConditionTermByTerm)
{
	auto sel = ParseAndRewrite(ibString(wxT("SELECT T.Code FROM ")) + kJoinedGoods + wxT(" WHERE T.Code = 5 AND T.Weight > 1"));
	ASSERT_TRUE(sel->m_where != nullptr);
	EXPECT_EQ(sel->m_where->m_lhs->m_path.back(), wxT("Weight"));
	ASSERT_TRUE(sel->m_from.m_subquery->m_where != nullptr);
	EXPECT_EQ(sel->m_from.m_subquery->m_where->m_lhs->m_path.back(), wxT("Code"));
}

// 🛑 A BRANCH THAT FOLDS WHOLE GIVES ITS ROW HOWEVER FEW IT READS: `Kind = "Sales"` said inside `SELECT "Stock" AS Kind,
// SUM(…) AS Total` left the stock's line standing, its total empty (2026-12-23). A test of the figure is one on that row
// and goes in; with a GROUP BY there is no row where nothing is read, and the constant's test goes in too.
TEST(QueryRewrite, PassDown_IntoATotalOnlyATestOfItsFigure)
{
	const ibString totals = wxT("(SELECT \"Stock\" AS Kind, SUM(P.Price) AS Total FROM Catalog.Products AS P ")
		wxT("UNION ALL SELECT \"Sales\", SUM(O.Price) FROM Catalog.Owners AS O) AS T");
	auto sel = ParseAndRewrite(wxT("SELECT T.Total FROM ") + totals + wxT(" WHERE T.Kind = \"Sales\""));
	EXPECT_TRUE(sel->m_where != nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_where == nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_unions[0]->m_where == nullptr);

	sel = ParseAndRewrite(wxT("SELECT T.Total FROM ") + totals + wxT(" WHERE T.Total > 5"));
	EXPECT_TRUE(sel->m_where == nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_having != nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_unions[0]->m_having != nullptr);

	ibQueryRewrite::ibAsks given;
	given.m_hasValue = [](const ibQueryAstExpr&) { return true; };
	sel = ibQueryRewrite::Rewrite(*ibQueryParser().Parse(wxT("SELECT T.Total FROM (SELECT \"Stock\" AS Kind, P.Code AS Code, ")
		wxT("SUM(P.Price) AS Total FROM Catalog.Products AS P GROUP BY P.Code) AS T WHERE T.Kind = \"Sales\"")), given);
	EXPECT_TRUE(sel->m_where == nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_where != nullptr);
}

// 🛑 A CONSTANT OUTPUT IS NO FIELD: compared with a value it goes in, while both are given; IN, BETWEEN, IS NULL read a field
// and were refused inside, and `NULL <> 5` let every row through (2026-12-23). A LIKE, refused where there is no string,
// goes into a field of the one select alone.
TEST(QueryRewrite, PassDown_AConstantOutputTakesOnlyAComparison)
{
	ibQueryRewrite::ibAsks asks;
	asks.m_hasValue = [](const ibQueryAstExpr& e) { return !(e.m_kind == ibQueryAstExprKind::Literal && e.m_literal.IsNull()); };
	const auto inside = [&asks](const wxChar* outputs, const wxChar* more, const wxChar* test) {
		const ibQuerySelectPtr sel = ibQueryRewrite::Rewrite(*ibQueryParser().Parse(ibString(wxT("SELECT T.Code FROM (SELECT P.Code AS Code, "))
			+ outputs + wxT(" AS N FROM Catalog.Products AS P INNER JOIN Catalog.Units AS U ON U.Ref = P.Unit") + more + wxT(") AS T WHERE ") + test), asks);
		EXPECT_EQ(sel->m_where == nullptr, sel->m_from.m_subquery->m_where != nullptr) << outputs << wxT(" ") << test;
		return sel->m_from.m_subquery->m_where != nullptr;
	};
	EXPECT_TRUE(inside(wxT("2"), wxT(""), wxT("T.N = 2")));
	EXPECT_TRUE(inside(wxT("2"), wxT(""), wxT("NOT (T.N <> 2 OR T.Code = 5)")));
	for (const wxChar* test : { wxT("T.N IN (1, 2)"), wxT("T.N BETWEEN 1 AND 2"), wxT("T.N IS NULL"), wxT("T.N = T.Code"), wxT("T.Code = 5 OR T.N IN (1, 2)") })
		EXPECT_FALSE(inside(wxT("2"), wxT(""), test)) << test;
	EXPECT_FALSE(inside(wxT("NULL"), wxT(""), wxT("T.N <> 5")));

	const wxChar* const owners = wxT(" UNION ALL SELECT O.Code, NULL FROM Catalog.Owners AS O");
	EXPECT_FALSE(inside(wxT("U.Name"), owners, wxT("T.N <> \"kg\"")));
	EXPECT_TRUE(inside(wxT("U.Name"), owners, wxT("T.Code <> 5")));
	EXPECT_FALSE(inside(wxT("U.Name"), owners, wxT("T.Code LIKE \"a%\"")));
	EXPECT_TRUE(inside(wxT("U.Name"), wxT(""), wxT("T.N LIKE \"a%\"")));
	EXPECT_FALSE(inside(wxT("U.Name + \"\""), wxT(""), wxT("T.N LIKE \"a%\"")));
}

// A WALK goes into the branches of a UNION only where each branch's field has what it names: `T.Ref.Kind` over goods and
// services, where services have no kind, is empty for them outside and a name nobody knows inside.
TEST(QueryRewrite, PassDown_AWalkIntoAUnionAsksEveryBranch)
{
	const ibQuerySelectPtr written = ibQueryParser().Parse(wxT("SELECT T.Ref FROM (SELECT P.Ref AS Ref FROM Catalog.Products AS P ")
		wxT("UNION ALL SELECT O.Ref FROM Catalog.Owners AS O) AS T WHERE T.Ref.Kind = &K"));
	const auto inside = [&written](const std::function<bool(const ibQuerySelect&)>& resolves) {
		ibQueryRewrite::ibAsks asks;
		asks.m_resolves = resolves;
		const ibQuerySelectPtr sel = ibQueryRewrite::Rewrite(*written, asks);
		EXPECT_EQ(sel->m_where == nullptr, sel->m_from.m_subquery->m_where != nullptr);
		return sel->m_from.m_subquery->m_where != nullptr;
	};
	EXPECT_TRUE(inside([](const ibQuerySelect&) { return true; }));
	EXPECT_FALSE(inside([](const ibQuerySelect& branch) { return branch.m_from.m_name.back() == wxT("Products"); }));
}

TEST(QueryRewrite, NoFlatten_AggregateInner)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT c FROM (SELECT SUM(Price) AS c FROM Catalog.Products) AS s"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);   // wrapped path preserved
}

TEST(QueryRewrite, NoFlatten_DistinctInner)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT DISTINCT Code FROM Catalog.Products) AS s"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);
}

TEST(QueryRewrite, NoFlatten_OutOfScopeReference)
{
	// The subquery exposes only Code; the outer WHERE names Price. Flattening would
	// silently legalize the reference against the real table — must stay wrapped (and
	// keep failing at resolution with the honest "unknown attribute" error).
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT Code FROM Catalog.Products) AS s WHERE Price > 5"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);
}

TEST(QueryRewrite, NoFlatten_OuterJoinKeepsSubquery)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT s.Code FROM (SELECT Code FROM Catalog.Products) AS s ")
		wxT("LEFT JOIN Catalog.Units AS u ON s.Code = u.Code"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);   // conservative: multi-source outer
}

//////////////////////////////////////////////////////////////////////
// The pass never mutates the cached parse
//////////////////////////////////////////////////////////////////////

TEST(QueryRewrite, OriginalAstUntouched)
{
	ibQueryParser parser;
	ibQuerySelectPtr ast = parser.Parse(
		wxT("SELECT Code FROM (SELECT Code FROM Catalog.Products) AS s WHERE NOT (Code = 5)"));
	ASSERT_TRUE(ast != nullptr);

	ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*ast);

	// rewritten: flattened + Not absorbed
	EXPECT_TRUE(rewritten->m_from.m_subquery == nullptr);
	EXPECT_EQ(rewritten->m_where->m_kind, ibQueryAstExprKind::Compare);

	// original: still the parsed shape (one parse — many executes)
	EXPECT_TRUE(ast->m_from.m_subquery != nullptr);
	EXPECT_EQ(ast->m_where->m_kind, ibQueryAstExprKind::Not);
}

TEST(QueryRewrite, NoFlatten_InnerTop)
{
	// TOP limits the inner rows; merging the subquery into the outer would lose the limit.
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT TOP 10 Code FROM Catalog.Products) AS s"));
	EXPECT_TRUE(sel->m_from.m_subquery != nullptr);
}

TEST(QueryRewrite, NoFlatten_InnerAllowed)
{
	// ALLOWED merged away would turn "show me what I may see" back into a refusal — and the query
	// would still run, which is what makes this the silent kind of wrong. (The parser refuses INTO
	// inside a source, so ALLOWED is the one of the two that can reach here.)
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT ALLOWED Code FROM Catalog.Products) AS s"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_from.m_subquery->m_allowed);
}

// …while an ALLOWED the outer says as well is the outer's, handed down, and merging keeps it.
TEST(QueryRewrite, FlattenWhenBothSayAllowed)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT ALLOWED Code FROM (SELECT Code FROM Catalog.Products) AS s"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
	EXPECT_TRUE(sel->m_allowed);
}

// ⭐ ALLOWED IS SAID ONCE, FOR THE WHOLE STATEMENT: an IN (SELECT …) and a union's branch read under it (2026-11-24 — each
// read its own word, and a closed table inside IN refused the whole query).
TEST(QueryRewrite, AllowedReachesEveryNestedRead)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT ALLOWED Code FROM Catalog.Products WHERE Ref IN (SELECT Goods FROM Document.Sale) ")
		wxT("UNION ALL SELECT Code FROM Catalog.Services"));
	ASSERT_TRUE(sel->m_where != nullptr && sel->m_where->m_subquery != nullptr);
	EXPECT_TRUE(sel->m_where->m_subquery->m_allowed);
	ASSERT_EQ(sel->m_unions.size(), 1u);
	EXPECT_TRUE(sel->m_unions.front()->m_allowed);

	// …and a statement that does not say it hands nothing down.
	auto plain = ParseAndRewrite(wxT("SELECT Code FROM Catalog.Products WHERE Ref IN (SELECT Goods FROM Document.Sale)"));
	ASSERT_TRUE(plain->m_where != nullptr && plain->m_where->m_subquery != nullptr);
	EXPECT_FALSE(plain->m_where->m_subquery->m_allowed);
}

TEST(QueryRewrite, FlattenStillHappensWithoutThoseWords)
{
	// The guard above must be about the clause, not about flattening.
	auto sel = ParseAndRewrite(
		wxT("SELECT Code FROM (SELECT Code FROM Catalog.Products) AS s"));
	EXPECT_TRUE(sel->m_from.m_subquery == nullptr);
}

TEST(QueryRewrite, CloneCarriesTheStatementWords)
{
	// The rewrite works on a deep clone; a POD field the clone forgot would be dropped from every
	// execution while the parse still showed it.
	ibQueryParser parser;
	ibQuerySelectPtr ast = parser.Parse(
		wxT("SELECT ALLOWED Code FROM Catalog.Products WHERE Code = \"1\""));
	ASSERT_TRUE(ast != nullptr);

	ibQuerySelectPtr rewritten = ibQueryRewrite::Rewrite(*ast);
	EXPECT_TRUE(rewritten->m_allowed);
}

//////////////////////////////////////////////////////////////////////
// Rule — a run of INNER joins is ordered so every link stands on
// tables already read. The author writes tables in the order they
// think of them; which one has to come first is the engine's problem.
//////////////////////////////////////////////////////////////////////

namespace {
// The name a source is known by in the FROM list — the alias where there is one.
ibString JoinedName(const ibQuerySelect& sel, size_t index)
{
	const ibQuerySource& source = sel.m_joins[index].m_source;
	if (!source.m_alias.IsEmpty())
		return source.m_alias;
	return source.m_name.empty() ? ibString() : source.m_name.back();
}
} // namespace

TEST(QueryRewrite, InnerJoinNamingALaterTable_IsMovedAfterIt)
{
	// `b` is linked to `c`, which is written after it. Both joins are INNER, so the order is the
	// engine's to choose and `c` has to be read first.
	auto sel = ParseAndRewrite(
		wxT("SELECT b.Code FROM Catalog.Products AS a ")
		wxT("INNER JOIN Catalog.Units AS b ON b.Owner = c.Ref ")
		wxT("INNER JOIN Catalog.Owners AS c ON c.Ref = a.Owner"));

	ASSERT_EQ(sel->m_joins.size(), 2u);
	EXPECT_EQ(JoinedName(*sel, 0), wxT("c"));
	EXPECT_EQ(JoinedName(*sel, 1), wxT("b"));
}

TEST(QueryRewrite, AnOuterJoinIsAFence_NothingCrossesIt)
{
	// The same shape with `c` joined LEFT. Position is meaning for an outer join — which side is
	// null-padded, and what a later link sees of the padded rows — so it does not move, and `b`
	// cannot jump over it. The query stays as written and the consistency check owns the complaint.
	auto sel = ParseAndRewrite(
		wxT("SELECT b.Code FROM Catalog.Products AS a ")
		wxT("INNER JOIN Catalog.Units AS b ON b.Owner = c.Ref ")
		wxT("LEFT JOIN Catalog.Owners AS c ON c.Ref = a.Owner"));

	ASSERT_EQ(sel->m_joins.size(), 2u);
	EXPECT_EQ(JoinedName(*sel, 0), wxT("b"));
	EXPECT_EQ(JoinedName(*sel, 1), wxT("c"));
}

TEST(QueryRewrite, ACycleIsLeftExactlyAsWritten)
{
	// `b` needs `c` and `c` needs `b`: there is no order in which both links stand on tables already
	// read. Inventing one would replace a clear complaint with a silent wrong answer.
	auto sel = ParseAndRewrite(
		wxT("SELECT b.Code FROM Catalog.Products AS a ")
		wxT("INNER JOIN Catalog.Units AS b ON b.Owner = c.Ref ")
		wxT("INNER JOIN Catalog.Owners AS c ON c.Ref = b.Owner"));

	ASSERT_EQ(sel->m_joins.size(), 2u);
	EXPECT_EQ(JoinedName(*sel, 0), wxT("b"));
	EXPECT_EQ(JoinedName(*sel, 1), wxT("c"));
}

//////////////////////////////////////////////////////////////////////
// Rule 3 — an expression the row road cannot compute reads the rows one level down
//////////////////////////////////////////////////////////////////////

namespace {
// Every path the nested rows publish, as written — the fields the statement carried down.
std::vector<ibString> CarriedDown(const ibQuerySelect& sel)
{
	std::vector<ibString> out;
	if (sel.m_from.m_subquery)
		for (const ibQueryProjection& p : sel.m_from.m_subquery->m_projections)
			if (p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Column) {
				ibString path;
				for (const ibString& segment : p.m_expr->m_path)
					path += (path.IsEmpty() ? ibString() : ibString(wxT("."))) + segment;
				out.push_back(path);
			}
	return out;
}
bool Carries(const ibQuerySelect& sel, const ibString& path)
{
	const std::vector<ibString> carried = CarriedDown(sel);
	return std::find(carried.begin(), carried.end(), path) != carried.end();
}
} // namespace

TEST(QueryRewrite, AWalkInsideAnExpression_ReadsTheRowsOneLevelDown)
{
	// `T.Item.Price` is a join, and no expression carries one: below, it is a plain field of the rows.
	auto sel = ParseAndRewrite(wxT("SELECT T.Qty * T.Item.Price AS Amount FROM Document.Sale.Goods AS T"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_EQ(sel->m_from.m_alias, wxT("q_rows"));
	EXPECT_TRUE(Carries(*sel, wxT("T.Qty")));
	EXPECT_TRUE(Carries(*sel, wxT("T.Item.Price")));
	ASSERT_EQ(sel->m_projections.size(), 1u);
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("Amount"));
	const ibQueryAstExprPtr& amount = sel->m_projections[0].m_expr;
	ASSERT_EQ(amount->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(amount->m_lhs->m_path.front(), wxT("q_rows"));   // …and the arithmetic reads the rows
	EXPECT_EQ(amount->m_rhs->m_path.front(), wxT("q_rows"));
}

TEST(QueryRewrite, AWalkInAWindow_ReadsTheRowsOneLevelDown)
{
	// What it folds, keeps apart by and is ordered by alike; a window over plain fields stays where it was written.
	for (const wxChar* window : { wxT("SUM(T.Item.Price) OVER T.Qty"), wxT("SUM(T.Qty) OVER T.Item.Price"),
	                              wxT("SUM(T.Qty) OVER (ORDER BY T.Item.Price)") }) {
		auto sel = ParseAndRewrite(ibString(wxT("SELECT ")) + window + wxT(" AS S FROM Document.Sale.Goods AS T"));
		ASSERT_TRUE(sel->m_from.m_subquery != nullptr) << wxString(window).ToStdString();
		EXPECT_TRUE(Carries(*sel, wxT("T.Item.Price"))) << wxString(window).ToStdString();
		EXPECT_TRUE(Carries(*sel, wxT("T.Qty"))) << wxString(window).ToStdString();
	}
	EXPECT_TRUE(ParseAndRewrite(wxT("SELECT SUM(T.Qty) OVER T.Item AS S FROM Document.Sale.Goods AS T"))->m_from.m_subquery == nullptr);
}

// What an ORDER BY names: an output by its alias, a walk on from one — and a source of the select before either.
TEST(QueryRewrite, SortTarget_IsWhatTheOutputWasWrittenAs)
{
	const auto target = [](const wxChar* text) {
		const ibQuerySelectPtr ast = ibQueryParser().Parse(text);
		return ibRenderQueryExpr(*ibQuerySortTarget(*ast, ast->m_orderBy.front().m_expr));
	};
	EXPECT_EQ(target(wxT("SELECT T.Unit AS U FROM Catalog.Goods AS T ORDER BY U")), wxT("T.Unit"));
	EXPECT_EQ(target(wxT("SELECT T.Unit AS U FROM Catalog.Goods AS T ORDER BY U.Description")), wxT("T.Unit.Description"));
	EXPECT_EQ(target(wxT("SELECT T.Unit AS T FROM Catalog.Goods AS T ORDER BY T.Code")), wxT("T.Code"));
	EXPECT_EQ(target(wxT("SELECT T.Unit AS U FROM Catalog.Goods AS T ORDER BY T.Code")), wxT("T.Code"));
	EXPECT_EQ(target(wxT("SELECT T.Kind AS K, SUM(T.Price) AS S FROM Catalog.Goods AS T GROUP BY T.Kind ORDER BY S")), wxT("S")) << "a fold is sorted by its name";
}

TEST(QueryRewrite, AWalkInACaseCondition_ReadsTheRowsOneLevelDown)
{
	// A CASE's WHEN is computed where it stands, not filtered on the WHERE road: its walk is a field of the rows below.
	auto sel = ParseAndRewrite(
		wxT("SELECT A.Kind AS Kind, SUM(CASE WHEN A.Employee.Position = \"Manager\" THEN A.Result ELSE 0 END) AS M ")
		wxT("FROM CalculationRegister.Accrual AS A GROUP BY A.Kind"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(Carries(*sel, wxT("A.Employee.Position")));
	EXPECT_TRUE(Carries(*sel, wxT("A.Result")));
	ASSERT_EQ(sel->m_groupBy.size(), 1u);
	EXPECT_EQ(sel->m_groupBy[0]->m_path.front(), wxT("q_rows"));       // the grouping stays up, over the rows
}

TEST(QueryRewrite, AWalkFromAKeyInsideAnExpression_IsGroupedByBesideItsKey)
{
	// The key covers what it walks into; read one level down, the walk is a field the key no longer says.
	auto sel = ParseAndRewrite(
		wxT("SELECT A.Employee AS Employee, CASE WHEN Employee.Position = \"Manager\" THEN 1 ELSE 0 END AS M, SUM(A.Result) AS S ")
		wxT("FROM CalculationRegister.Accrual AS A GROUP BY A.Employee"));
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	ASSERT_EQ(sel->m_groupBy.size(), 2u);
	EXPECT_EQ(ibRenderQueryExpr(*sel->m_groupBy[1]), ibRenderQueryExpr(*sel->m_projections[1].m_expr->m_cases.front().first->m_lhs));

	// …once, however many times it is read; and one folded, or walked from no key, is no key.
	sel = ParseAndRewrite(
		wxT("SELECT A.Employee AS Employee, A.Employee.Position AS P, CASE WHEN A.Employee.Position = \"Manager\" THEN 1 ")
		wxT("WHEN A.Employee.Position = \"Clerk\" THEN 2 ELSE 0 END AS M FROM CalculationRegister.Accrual AS A GROUP BY A.Employee"));
	EXPECT_EQ(sel->m_groupBy.size(), 2u);
	sel = ParseAndRewrite(
		wxT("SELECT A.Kind AS Kind, SUM(CASE WHEN A.Kind.Name = \"Manager\" THEN A.Result ELSE 0 END) AS M ")
		wxT("FROM CalculationRegister.Accrual AS A GROUP BY A.Kind"));
	EXPECT_EQ(sel->m_groupBy.size(), 1u);
}

TEST(QueryRewrite, AWalkInAConditionProjectedAsAValue_ReadsTheRowsOneLevelDown)
{
	auto sel = ParseAndRewrite(wxT("SELECT T.Item.Price > 10 AS Dear FROM Document.Sale.Goods AS T"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(Carries(*sel, wxT("T.Item.Price")));
}

TEST(QueryRewrite, AFoldOfAnExpressionInAHavingOverAJoin_ReadsTheRowsOneLevelDown)
{
	// The HAVING keeps its rule over a join (a projection's fold of an expression stays — see the standing ones below).
	auto sel = ParseAndRewrite(
		wxT("SELECT B.Item AS Item FROM AccumulationRegister.Stock AS B ")
		wxT("LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item WHERE B.Qty > 0 GROUP BY B.Item HAVING SUM(B.Qty * G.Price) > 100"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_TRUE(sel->m_joins.empty());
	EXPECT_EQ(sel->m_from.m_subquery->m_joins.size(), 1u);             // the join went down whole
	EXPECT_TRUE(sel->m_from.m_subquery->m_where != nullptr);           // …with the condition it could place
	EXPECT_TRUE(sel->m_where == nullptr);
	EXPECT_TRUE(Carries(*sel, wxT("B.Qty")));
	EXPECT_TRUE(Carries(*sel, wxT("G.Price")));
	ASSERT_EQ(sel->m_groupBy.size(), 1u);
	EXPECT_EQ(sel->m_groupBy[0]->m_path.front(), wxT("q_rows"));       // the grouping stays up, over the rows
}

TEST(QueryRewrite, AFoldOverACast_ReadsTheCastValueOneLevelDown)
{
	// A CAST standing as a value is answered over the row, and the fold is the statement's: the value goes down whole and
	// is folded up here as a field of the rows (#925). The fold of the field itself stays as it was written.
	auto sel = ParseAndRewrite(
		wxT("SELECT T.Ref AS R, SUM(CAST(T.Qty AS Number(15, 2))) AS B, SUM(T.Qty) AS A ")
		wxT("FROM Document.Sale.Goods AS T GROUP BY T.Ref"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	const ibQuerySelect& rows = *sel->m_from.m_subquery;
	const auto cast = std::find_if(rows.m_projections.begin(), rows.m_projections.end(),
		[](const ibQueryProjection& p) { return p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Cast; });
	ASSERT_TRUE(cast != rows.m_projections.end());   // the value cast, one level down
	EXPECT_TRUE(Carries(*sel, wxT("T.Qty")));
	EXPECT_TRUE(Carries(*sel, wxT("T.Ref")));
	ASSERT_EQ(sel->m_projections.size(), 3u);
	const ibQueryAstExprPtr& folded = sel->m_projections[1].m_expr;
	ASSERT_EQ(folded->m_kind, ibQueryAstExprKind::Func);
	ASSERT_EQ(folded->m_arg->m_kind, ibQueryAstExprKind::Column);   // …and folded up as a field of the rows
	ASSERT_EQ(folded->m_arg->m_path.size(), 2u);
	EXPECT_EQ(folded->m_arg->m_path[0], wxT("q_rows"));
	EXPECT_EQ(folded->m_arg->m_path[1], cast->m_alias);
	ASSERT_EQ(sel->m_groupBy.size(), 1u);
	EXPECT_EQ(sel->m_groupBy[0]->m_path.front(), wxT("q_rows"));
}

TEST(QueryRewrite, AFoldOverACastAnywhereInAClause_ReadsTheCastValueOneLevelDown)
{
	const wxChar* const texts[] = {
		wxT("SELECT T.Ref AS R FROM Document.Sale.Goods AS T GROUP BY T.Ref HAVING MAX(CAST(T.Qty AS Number)) > 1"),
		wxT("SELECT T.Ref AS R FROM Document.Sale.Goods AS T GROUP BY T.Ref HAVING MIN(CAST(T.Qty AS String(10))) = \"1\""),
		wxT("SELECT MAX(T.Qty) + AVG(CAST(T.Qty AS Number)) AS M FROM Document.Sale.Goods AS T"),
		wxT("SELECT SUM(CAST(T.Qty AS Number(15, 2)) * 2) AS M FROM Document.Sale.Goods AS T"),
	};
	for (const wxChar* text : texts) {
		auto sel = ParseAndRewrite(text);
		ASSERT_TRUE(sel->m_from.m_subquery != nullptr) << ibString(text).ToStdString();
		const ibQuerySelect& rows = *sel->m_from.m_subquery;
		// The argument of the fold went down whole: the cast, or the arithmetic over it.
		EXPECT_TRUE(std::any_of(rows.m_projections.begin(), rows.m_projections.end(),
			[](const ibQueryProjection& p) { return p.m_expr && p.m_expr->m_kind != ibQueryAstExprKind::Column; }))
			<< ibString(text).ToStdString();
	}
}

TEST(QueryRewrite, AComparisonComputedOverAJoin_GoesUpOverTheRows)
{
	auto sel = ParseAndRewrite(
		wxT("SELECT B.Item AS Item FROM AccumulationRegister.Stock AS B LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item ")
		wxT("WHERE B.Qty * G.Price > 100 AND B.Qty > 0"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	ASSERT_TRUE(sel->m_where != nullptr);
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);      // only the computed term went up
	EXPECT_EQ(sel->m_where->m_lhs->m_kind, ibQueryAstExprKind::Arith);
	ASSERT_TRUE(sel->m_from.m_subquery->m_where != nullptr);           // the plain one filters below
	EXPECT_EQ(sel->m_from.m_subquery->m_where->m_kind, ibQueryAstExprKind::Compare);
}

TEST(QueryRewrite, ASortByAnExpressionOverAJoin_GoesDownWhole)
{
	// A computed source sorts by fields: the expression is read back as one.
	auto sel = ParseAndRewrite(
		wxT("SELECT B.Item AS Item FROM AccumulationRegister.Stock AS B LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item ")
		wxT("ORDER BY B.Qty * G.Price DESC"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	ASSERT_EQ(sel->m_orderBy.size(), 1u);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_kind, ibQueryAstExprKind::Column);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_path.front(), wxT("q_rows"));
	EXPECT_FALSE(sel->m_orderBy[0].m_ascending);
}

TEST(QueryRewrite, ASortThroughAWalk_IsComputedOneLevelFurtherDown)
{
	// Carried down whole, the sort still reads through a walk — so the rows it is computed over go one level lower.
	auto sel = ParseAndRewrite(wxT("SELECT T.Qty AS Qty FROM Document.Sale.Goods AS T ORDER BY T.Qty * T.Item.Price"));

	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	ASSERT_EQ(sel->m_orderBy.size(), 1u);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_kind, ibQueryAstExprKind::Column);
	const ibQuerySelect& middle = *sel->m_from.m_subquery;
	ASSERT_TRUE(middle.m_from.m_subquery != nullptr);
	EXPECT_TRUE(Carries(middle, wxT("T.Item.Price")));
}

// A statement is rewritten more than once - described, and run as a nested read of another: what the rules made, they leave as it is.
// A condition lifted off the rows was passed down into them again and lifted again, a level more each time.
TEST(QueryRewrite, WhatIsRewrittenAlready_IsLeftAsItIs)
{
	const wxChar* const texts[] = {
		wxT("SELECT S.Ref AS R, S.Code AS O FROM Catalog.Goods AS S WHERE PRESENTATION(S.Ref) > \"K\""),
		wxT("SELECT S.Ref AS R, PRESENTATION(S.Ref) AS P FROM Catalog.Goods AS S WHERE PRESENTATION(S.Ref) > \"K\" AND S.Code > 1"),
		wxT("SELECT T.R AS R FROM (SELECT S.Ref AS R FROM Catalog.Goods AS S WHERE PRESENTATION(S.Ref) > \"K\") AS T WHERE T.R <> &None"),
		wxT("SELECT S.Ref AS R FROM Document.Sale AS S INNER JOIN Document.Sale AS B ON B.Ref = S.Ref WHERE PRESENTATION(S.Ref) > \"K\""),
		wxT("SELECT T.Qty AS Qty FROM Document.Sale.Goods AS T WHERE T.Qty * T.Item.Price > 10"),
		wxT("SELECT T.Qty AS Qty FROM Document.Sale.Goods AS T ORDER BY T.Qty * T.Item.Price"),
		wxT("SELECT RANK(T.Qty DESC) + 0 AS N FROM Document.Sale.Goods AS T WHERE PRESENTATION(T.Item) > \"K\""),
	};
	for (const wxChar* text : texts) {
		const ibQuerySelectPtr once = ParseAndRewrite(text);
		const ibString first = ibRenderQuery(*once);
		EXPECT_EQ(ibRenderQuery(*ibQueryRewrite::Rewrite(*once)).ToStdString(), first.ToStdString()) << ibString(text).ToStdString();
	}
}

TEST(QueryRewrite, WhatTheRowRoadComputesItself_StaysWhereItWasWritten)
{
	const wxChar* const standing[] = {
		wxT("SELECT T.Qty * T.Price AS Amount FROM Document.Sale.Goods AS T"),                         // no walk, no join
		wxT("SELECT T.Item.Price AS Price FROM Document.Sale.Goods AS T"),                              // a walk alone
		wxT("SELECT SUM(T.Item.Weight) AS W FROM Document.Sale.Goods AS T"),                            // a walk folded alone
		wxT("SELECT PRESENTATION(T.Item.Parent) AS P FROM Document.Sale.Goods AS T"),                   // a value asked
		wxT("SELECT CAST(T.Qty AS Number(15, 2)) AS Q FROM Document.Sale.Goods AS T"),                  // a value cast, not folded
		wxT("SELECT T.Qty FROM Document.Sale.Goods AS T WHERE T.Item.Kind = 1"),                        // a walk filtered
		wxT("SELECT B.Qty * G.Price AS Amount FROM AccumulationRegister.Stock AS B ")
		wxT("LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item"),                                          // computed over a join: the stitch does it
		wxT("SELECT SUM(1) AS N FROM AccumulationRegister.Stock AS B LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item"),
		wxT("SELECT B.Item AS Item, SUM(G.Price) AS P FROM AccumulationRegister.Stock AS B ")
		wxT("LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item GROUP BY B.Item"),                          // a field folded over a join
		wxT("SELECT B.Item AS Item, SUM(B.Qty * G.Price) AS Amount FROM AccumulationRegister.Stock AS B ")
		wxT("LEFT JOIN Catalog.Goods AS G ON G.Ref = B.Item WHERE B.Qty > 0 GROUP BY B.Item"),          // an expression folded over a join: the composite folds it
		wxT("SELECT T.Qty FROM Document.Sale.Goods AS T ")
		wxT("WHERE (T.Item, T.Qty * 2) IN (SELECT G.Item, G.Qty FROM Document.Sale.Goods AS G)"),       // a row: refused where it stands
	};
	for (const wxChar* text : standing) {
		auto sel = ParseAndRewrite(text);
		EXPECT_TRUE(sel->m_from.m_subquery == nullptr) << ibString(text).ToStdString();
	}
}

TEST(QueryRewrite, AlreadyOrderedJoins_AreLeftAlone)
{
	// The pass must be idempotent on a sound query — a reorder that shuffled a correct FROM would
	// change the plan under every existing query for no reason.
	auto sel = ParseAndRewrite(
		wxT("SELECT b.Code FROM Catalog.Products AS a ")
		wxT("INNER JOIN Catalog.Units AS b ON b.Owner = a.Ref ")
		wxT("INNER JOIN Catalog.Owners AS c ON c.Ref = b.Owner"));

	ASSERT_EQ(sel->m_joins.size(), 2u);
	EXPECT_EQ(JoinedName(*sel, 0), wxT("b"));
	EXPECT_EQ(JoinedName(*sel, 1), wxT("c"));
}

TEST(QueryRewrite, AnInnerJoinsFilterGoesToTheWhere)
{
	// A term of an INNER join's ON that filters one table, named by it, is a condition: it goes to the WHERE, where
	// every rule that reads a condition sees it, and the link stays in the ON.
	auto sel = ParseAndRewrite(wxT("SELECT S.Number FROM Document.Sale AS S ")
		wxT("INNER JOIN Document.Sale AS G ON G.Ref = S.Ref AND G.Number = 1"));
	ASSERT_EQ(sel->m_joins.size(), 1u);
	ASSERT_TRUE(sel->m_joins[0].m_on != nullptr);
	ASSERT_TRUE(sel->m_where != nullptr);
	EXPECT_EQ(sel->m_joins[0].m_on->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);

	const wxChar* const standing[] = {
		wxT("SELECT S.Number FROM Document.Sale AS S LEFT JOIN Document.Sale AS G ON G.Ref = S.Ref AND G.Number = 1"),   // an outer join's own
		wxT("SELECT S.Number FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON G.Ref = S.Ref AND Number = 1"),    // names no table
		wxT("SELECT S.Number FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON G.Ref = S.Ref AND G.Number = 1 ")
		wxT("FULL JOIN Document.Sale AS H ON H.Ref = S.Ref"),                                                             // padded later
	};
	for (const wxChar* text : standing) {
		auto kept = ParseAndRewrite(text);
		EXPECT_TRUE(kept->m_where == nullptr) << ibString(text).ToStdString();
	}

	// What compares no table joined with one before it links nothing: it goes too, and with no link beside it the join is TRUE.
	for (const wxChar* text : { wxT("G.Number = 1"), wxT("G.Number + S.Number > 1"), wxT("G.Number - G.Total > 1"), wxT("G.Number > S.Number + G.Total") }) {
		auto alone = ParseAndRewrite(ibString(wxT("SELECT S.Number FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON ")) + text);
		const ibQuerySelect& rows = alone->m_from.m_subquery ? *alone->m_from.m_subquery : *alone;   // read one level down, where it computes
		ASSERT_EQ(rows.m_joins.size(), 1u) << ibString(text).ToStdString();
		EXPECT_TRUE(ibQueryIsTrueLiteral(rows.m_joins[0].m_on)) << ibString(text).ToStdString();
		ASSERT_TRUE(alone->m_where != nullptr) << ibString(text).ToStdString();
		EXPECT_EQ(alone->m_where->m_kind, ibQueryAstExprKind::Compare) << ibString(text).ToStdString();
	}
	// …and what does stays, computed or not.
	auto linked = ParseAndRewrite(wxT("SELECT S.Number FROM Document.Sale AS S INNER JOIN Document.Sale AS G ON G.Number = S.Number + 1"));
	EXPECT_TRUE(linked->m_where == nullptr);
	EXPECT_EQ(linked->m_joins[0].m_on->m_kind, ibQueryAstExprKind::Compare);
}

// ⭐ WHAT A JOIN SAYS IS EQUAL CARRIES A TEST ACROSS IT, whatever the test is: the nested query takes a copy over its own
// field, and the reader keeps the term. A walk on from the field goes only where somebody says the field is there.
TEST(QueryRewrite, PassDown_ATestCrossesTheOnOfTheJoin)
{
	for (const wxChar* join : { wxT("INNER"), wxT("LEFT") })
		for (const wxChar* test : { wxT("O.Code = 5"), wxT("O.Code <> 5"), wxT("O.Code IN (1, 2)"), wxT("NOT O.Code IN (1, 2)"),
		                            wxT("O.Code BETWEEN 1 AND 5"), wxT("O.Code LIKE \"a%\""), wxT("(O.Code = 1 OR O.Code > 7)") }) {
			auto sel = ParseAndRewrite(ibString(wxT("SELECT O.Name, T.Unit FROM Catalog.Owners AS O ")) + join + wxT(" JOIN ") +
				kJoinedGoods + wxT(" ON T.Code = O.Code WHERE ") + test);
			ASSERT_EQ(sel->m_joins.size(), 1u) << test;
			ASSERT_TRUE(sel->m_joins[0].m_source.m_subquery != nullptr) << test;
			EXPECT_TRUE(sel->m_joins[0].m_source.m_subquery->m_where != nullptr) << join << wxT(": ") << test;
			EXPECT_TRUE(sel->m_where != nullptr) << "the reader keeps it: " << test;
		}

	const ibString walk = ibString(wxT("SELECT O.Name, T.Unit FROM Catalog.Owners AS O LEFT JOIN ")) + kJoinedGoods +
		wxT(" ON T.Code = O.Code WHERE O.Code.Kind = 1");
	EXPECT_TRUE(ParseAndRewrite(walk)->m_joins[0].m_source.m_subquery->m_where == nullptr);
	ibQueryRewrite::ibAsks asks;
	asks.m_resolves = [](const ibQuerySelect&) { return true; };
	const ibQuerySelectPtr walked = ibQueryRewrite::Rewrite(*ibQueryParser().Parse(walk), asks);
	ASSERT_TRUE(walked->m_joins[0].m_source.m_subquery->m_where != nullptr);
	EXPECT_EQ(walked->m_joins[0].m_source.m_subquery->m_where->m_lhs->m_path.back(), wxT("Kind"));
}

// …AND UNDER A LEFT JOIN the nested query's own field, tested for values that are not empty, narrows it as well; any other
// test of it may pass the row the join pads, and stays after the join alone.
TEST(QueryRewrite, PassDown_UnderALeftJoinOnlyWhatNoEmptyRowPasses)
{
	ibQueryRewrite::ibAsks asks;
	asks.m_hasValue = [](const ibQueryAstExpr& e) { return e.m_kind != ibQueryAstExprKind::Param; };
	const auto inside = [&asks](const wxChar* test) {
		const ibQuerySelectPtr sel = ibQueryRewrite::Rewrite(*ibQueryParser().Parse(
			ibString(wxT("SELECT O.Name FROM Catalog.Owners AS O LEFT JOIN ")) + kJoinedGoods + wxT(" ON T.Code = O.Code WHERE ") + test), asks);
		EXPECT_TRUE(sel->m_where != nullptr) << test;
		return sel->m_joins[0].m_source.m_subquery->m_where != nullptr;
	};
	EXPECT_TRUE(inside(wxT("T.Unit = \"kg\"")));
	EXPECT_TRUE(inside(wxT("T.Unit IN (\"kg\", \"l\")")));
	EXPECT_FALSE(inside(wxT("T.Unit = &Unit"))) << "a value that is not given may be the empty one";
	EXPECT_FALSE(inside(wxT("T.Unit <> \"kg\"")));
	EXPECT_FALSE(inside(wxT("NOT T.Unit IN (\"kg\")")));
	EXPECT_FALSE(inside(wxT("T.Unit IS NULL")));
}

// ⭐ A PACKAGE'S OWN STATEMENTS ARE NESTED QUERIES WRITTEN APART: a table and a named result are made under what every
// reader of them asks, through a table made from another too; and as written where a reader asks nothing, a LOCK holds
// the rows, or nobody reads them.
TEST(QueryRewrite, PassDown_IntoTheStatementsOfAPackage)
{
	const auto passed = [](const ibString& text) { return ibQueryRewrite::PassConditionsDown(ibQueryParser().ParsePackage(text)); };
	const ibString makes = wxT("SELECT P.Code AS Code, P.Unit AS Unit INTO T FROM Catalog.Products AS P;");
	const auto where = [](const ibQueryPackage& package, size_t at) { return package.m_statements[at].m_select->m_where; };

	ibQueryPackage p = passed(makes + wxT("SELECT A.Code FROM (SELECT T.Code AS Code, T.Unit AS Unit FROM T) AS A WHERE A.Unit = &U"));
	ASSERT_TRUE(where(p, 0) != nullptr);
	EXPECT_EQ(where(p, 0)->m_lhs->m_path[0], wxT("P"));
	EXPECT_EQ(where(p, 0)->m_lhs->m_path[1], wxT("Unit"));
	EXPECT_EQ(p.m_statements[0].m_select->m_intoTemp, wxT("T"));
	EXPECT_TRUE(where(p, 1) != nullptr) << "the reader is as written";

	p = passed(makes + wxT("SELECT T.Code AS Code INTO Second FROM T WHERE T.Unit = &U; SELECT Second.Code FROM Second WHERE Second.Code = 5"));
	std::vector<ibQueryAstExprPtr> first;
	ibQueryFlattenAnd(where(p, 0), first);
	EXPECT_EQ(first.size(), 2u) << "both, through the table made from it";

	p = passed(wxT("SELECT P.Code AS Code INTO T FROM Catalog.Products AS P;SELECT O.Name FROM Catalog.Owners AS O LEFT JOIN T ON T.Code = O.Code WHERE O.Code = 5"));
	EXPECT_TRUE(where(p, 0) != nullptr) << "through the ON";

	p = passed(wxT("SELECT P.Code AS Code ONTO N FROM Catalog.Products AS P;SELECT N.Code FROM N WHERE N.Code > 5"));
	EXPECT_TRUE(where(p, 0) != nullptr) << "a named result";

	// …a test of a figure is one on the groups, whoever lowers the statement
	p = passed(wxT("SELECT P.Code AS Code, SUM(P.Price) AS Total ONTO N FROM Catalog.Products AS P GROUP BY P.Code;SELECT N.Code FROM N WHERE N.Total > 5"));
	EXPECT_TRUE(where(p, 0) == nullptr);
	EXPECT_TRUE(p.m_statements[0].m_select->m_having != nullptr);

	// A table is read out of memory, where a missing value is an empty one: what an empty one would pass stays outside
	// where the maker's own LEFT JOIN may leave it missing.
	const ibString padded = wxT("SELECT P.Code AS Code, U.Name AS Unit INTO T FROM Catalog.Products AS P LEFT JOIN Catalog.Units AS U ON U.Ref = P.Unit;");
	EXPECT_TRUE(where(passed(padded + wxT("SELECT T.Code FROM T WHERE T.Unit <> \"kg\"")), 0) == nullptr);
	ibQueryRewrite::ibAsks given;
	given.m_hasValue = [](const ibQueryAstExpr&) { return true; };
	EXPECT_TRUE(where(ibQueryRewrite::PassConditionsDown(ibQueryParser().ParsePackage(padded + wxT("SELECT T.Code FROM T WHERE T.Unit = \"kg\"")), given), 0) != nullptr);

	for (const wxChar* readers : { wxT("SELECT T.Code FROM T WHERE T.Unit = &U; SELECT T.Code FROM T"),
	                               wxT("SELECT T.Code FROM T WHERE T.Unit = &U UNION ALL SELECT T.Code FROM T"),
	                               wxT("SELECT O.Name FROM Catalog.Owners AS O RIGHT JOIN T ON T.Code = O.Code WHERE O.Code = 5"),
	                               wxT("SELECT TOP 5 A.Code FROM (SELECT TOP 5 T.Code AS Code FROM T) AS A WHERE A.Code = 5"),
	                               wxT("SELECT O.Name FROM Catalog.Owners AS O WHERE O.Code = 5") })
		EXPECT_TRUE(where(passed(makes + readers), 0) == nullptr) << readers;
}

// THE LINKS OF A PACKAGE MADE A TREE, whatever order they are written in; a second link of one pair is ANDed into the
// first; a name the package does not declare is refused.
TEST(QueryRewrite, PlacePackageLinks_MakesOneTreeOfTheSet)
{
	const auto link = [](const wxChar* left, const wxChar* right) {
		ibQueryPackageLink made;
		made.m_left = left;
		made.m_right = right;
		made.m_on = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		made.m_on->m_path = { left, wxT("Item") };
		return made;
	};
	const std::vector<ibString> declared{ wxT("A"), wxT("B"), wxT("C"), wxT("D") };

	const auto tree = ibQueryRewrite::PlacePackageLinks({ link(wxT("A"), wxT("B")), link(wxT("C"), wxT("D")), link(wxT("B"), wxT("C")) }, declared);
	EXPECT_EQ(tree.m_head, wxT("A"));
	ASSERT_EQ(tree.m_steps.size(), 3u) << "the chain whole";

	const auto twice = ibQueryRewrite::PlacePackageLinks({ link(wxT("A"), wxT("B")), link(wxT("B"), wxT("A")) }, declared);
	ASSERT_EQ(twice.m_steps.size(), 1u);
	EXPECT_EQ(twice.m_steps[0].m_on->m_kind, ibQueryAstExprKind::Logical);

	EXPECT_THROW(ibQueryRewrite::PlacePackageLinks({ link(wxT("A"), wxT("Other")) }, declared), ibQueryRefusal);
	EXPECT_THROW(ibQueryRewrite::PlacePackageLinks({ link(wxT("A"), wxT("B")), link(wxT("C"), wxT("D")) }, declared), ibQueryRefusal);
}
