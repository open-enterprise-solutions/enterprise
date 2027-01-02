// L4-1 text query language — parser tests (queryParser.{h,cpp}).
//
// Golden "text -> AST": pure parse, no metadata, no database. Confirms the
// recursive-descent grammar (SELECT list / FROM / JOIN / WHERE precedence /
// GROUP BY / HAVING / ORDER BY / aggregates / &params / LIKE-IN-BETWEEN-IS NULL).

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include "core/query/queryRefusal.h"   // ibQueryRefusal — what the core parser gives back for a text that does not read

#include <functional>
#include <vector>

#include "backend/backend_exception.h"
#include "core/query/queryParser.h"
// ⚠ AT THE TOP, not beside the round-trip section further down: a test up here renders an AST back
// to text (ONTO is written where INTO is), and an include that arrives 200 lines later is not
// visible to it. MSBuild does not compile tests, so this only ever fails in the CMake tree.
#include "core/query/queryRender.h"
#include "core/query/queryRewrite.h"   // ibQueryForEachCall

namespace {

ibQuerySelectPtr Parse(const ibString& text)
{
	ibQueryParser parser;
	return parser.Parse(text);
}

} // namespace

TEST(QueryL4Parser, SimpleSelectList)
{
	auto sel = Parse(wxT("SELECT Code, Name FROM Catalog.Products"));
	ASSERT_TRUE(sel != nullptr);
	EXPECT_FALSE(sel->m_selectAll);
	ASSERT_EQ(sel->m_projections.size(), 2u);
	ASSERT_EQ(sel->m_from.m_name.size(), 2u);
	EXPECT_EQ(sel->m_from.m_name[0], wxT("Catalog"));
	EXPECT_EQ(sel->m_from.m_name[1], wxT("Products"));
	EXPECT_EQ(sel->m_projections[0].m_expr->m_kind, ibQueryAstExprKind::Column);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[0], wxT("Code"));
	EXPECT_EQ(sel->m_where, nullptr);
}

TEST(QueryL4Parser, SelectStar)
{
	auto sel = Parse(wxT("SELECT * FROM Document.Orders"));
	EXPECT_TRUE(sel->m_selectAll);
	EXPECT_TRUE(sel->m_projections.empty());
}

// `T.*` is every field of one source: a star over the source its path names, beside the select's other fields, and
// written back as it was said (#707: a syntax error).
TEST(QueryL4Parser, AStarOfOneSourceStandsBesideOtherFields)
{
	auto sel = Parse(wxT("SELECT I.*, G.Code FROM Document.Orders AS I INNER JOIN Catalog.Products AS G ON I.Item = G.Ref"));
	EXPECT_FALSE(sel->m_selectAll);
	ASSERT_EQ(sel->m_projections.size(), 2u);
	EXPECT_TRUE(sel->m_projections[0].m_star);
	ASSERT_NE(sel->m_projections[0].m_expr, nullptr);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path, (std::vector<ibString>{ wxT("I") }));
	EXPECT_FALSE(sel->m_projections[1].m_star);
	EXPECT_TRUE(ibRenderQuery(*sel).Contains(wxT("I.*")));
}

// A tabular section as a nested table, `T.Section.(Field, …)`, is refused in words that say what to write instead -
// not as a name missing after a dot (#292).
TEST(QueryL4Parser, ANestedSelectionOfATabularSectionIsRefusedInWords)
{
	try {
		Parse(wxT("SELECT T.Goods.(LineNumber, Item) FROM Document.Orders AS T"));
		FAIL() << "a nested selection parsed";
	}
	catch (const ibQueryRefusal& err) {
		EXPECT_TRUE(err.GetErrorDescription().Contains(wxT("join it by Ref"))) << err.GetErrorDescription().ToStdString();
	}
}

TEST(QueryL4Parser, WherePrecedence_AndComparesWithParam)
{
	auto sel = Parse(wxT("SELECT * FROM Catalog.Products WHERE Code = &C AND Price >= 100"));
	ASSERT_TRUE(sel->m_where != nullptr);
	// top node is AND
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_FALSE(sel->m_where->m_isOr);

	const ibQueryAstExprPtr& left  = sel->m_where->m_lhs;   // Code = &C
	const ibQueryAstExprPtr& right = sel->m_where->m_rhs;   // Price >= 100
	ASSERT_EQ(left->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(left->m_cmp, ibQueryCompareOp::Eq);
	EXPECT_EQ(left->m_lhs->m_kind, ibQueryAstExprKind::Column);
	EXPECT_EQ(left->m_lhs->m_path[0], wxT("Code"));
	EXPECT_EQ(left->m_rhs->m_kind, ibQueryAstExprKind::Param);
	EXPECT_EQ(left->m_rhs->m_paramName, wxT("C"));

	ASSERT_EQ(right->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(right->m_cmp, ibQueryCompareOp::Ge);
	EXPECT_EQ(right->m_rhs->m_kind, ibQueryAstExprKind::Literal);
}

TEST(QueryL4Parser, OrBindsLooserThanAnd)
{
	// a AND b OR c  ==  (a AND b) OR c
	auto sel = Parse(wxT("SELECT * FROM Catalog.X WHERE A = 1 AND B = 2 OR C = 3"));
	ASSERT_TRUE(sel->m_where != nullptr);
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_TRUE(sel->m_where->m_isOr);                              // OR at the root
	EXPECT_EQ(sel->m_where->m_lhs->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_FALSE(sel->m_where->m_lhs->m_isOr);                      // AND on the left
	EXPECT_EQ(sel->m_where->m_rhs->m_kind, ibQueryAstExprKind::Compare); // C = 3 on the right
}

TEST(QueryL4Parser, OrderByTakesAnExpression)
{
	// Sorting by a CONDITION is an ordinary thing to ask ("the one I care about first"), the lowering
	// has always carried it (OrderByExpr), and only the parser refused — "unexpected text after the
	// query", pointing at the word CASE.
	auto sel = Parse(wxT("SELECT Code FROM Catalog.Products ")
	                 wxT("ORDER BY CASE WHEN Code = \"A\" THEN 0 ELSE 1 END, Price * Qty DESC"));
	ASSERT_TRUE(sel != nullptr);
	ASSERT_EQ(sel->m_orderBy.size(), 2u);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_kind, ibQueryAstExprKind::Case);
	EXPECT_TRUE(sel->m_orderBy[0].m_ascending);
	EXPECT_EQ(sel->m_orderBy[1].m_expr->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_FALSE(sel->m_orderBy[1].m_ascending);

	// …and it survives the round trip, which is what the constructor reads back.
	const ibString written = ibRenderQuery(*sel);
	auto again = Parse(written);
	ASSERT_TRUE(again != nullptr);
	ASSERT_EQ(again->m_orderBy.size(), 2u);
	EXPECT_EQ(written, ibRenderQuery(*again));
}

TEST(QueryL4Parser, OrderByStillReadsAKeywordAsAName)
{
	// The other half of the same rule, and the reason the expression road is entered by the FIRST
	// TOKEN rather than always: an attribute called `Order` / `Count` / `Value` keeps sorting the way
	// it always has. An enumeration's own `Order` attribute is the case that put this rule here.
	auto sel = Parse(wxT("SELECT Code FROM Catalog.Products ORDER BY Order, Value DESC"));
	ASSERT_TRUE(sel != nullptr);
	ASSERT_EQ(sel->m_orderBy.size(), 2u);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_kind, ibQueryAstExprKind::Column);
	ASSERT_EQ(sel->m_orderBy[0].m_expr->m_path.size(), 1u);
	EXPECT_EQ(sel->m_orderBy[0].m_expr->m_path[0], wxT("Order"));
	EXPECT_EQ(sel->m_orderBy[1].m_expr->m_kind, ibQueryAstExprKind::Column);
	EXPECT_FALSE(sel->m_orderBy[1].m_ascending);
}

TEST(QueryL4Parser, AliasesAndDottedColumns)
{
	auto sel = Parse(wxT("SELECT p.Name AS n FROM Catalog.Products AS p ORDER BY p.Name DESC"));
	EXPECT_EQ(sel->m_from.m_alias, wxT("p"));
	ASSERT_EQ(sel->m_projections.size(), 1u);
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("n"));
	ASSERT_EQ(sel->m_projections[0].m_expr->m_path.size(), 2u);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[0], wxT("p"));
	EXPECT_EQ(sel->m_projections[0].m_expr->m_path[1], wxT("Name"));
	ASSERT_EQ(sel->m_orderBy.size(), 1u);
	EXPECT_FALSE(sel->m_orderBy[0].m_ascending);
}

TEST(QueryL4Parser, AggregateGroupByHaving)
{
	auto sel = Parse(wxT("SELECT Manufacturer, SUM(Price) AS s FROM Catalog.Products "
	                     "GROUP BY Manufacturer HAVING SUM(Price) > 100"));
	ASSERT_EQ(sel->m_projections.size(), 2u);
	const ibQueryAstExprPtr& agg = sel->m_projections[1].m_expr;
	ASSERT_EQ(agg->m_kind, ibQueryAstExprKind::Func);
	EXPECT_EQ(agg->m_func, ibQueryKeyword::Sum);
	EXPECT_EQ(agg->m_arg->m_path[0], wxT("Price"));
	EXPECT_EQ(sel->m_projections[1].m_alias, wxT("s"));
	ASSERT_EQ(sel->m_groupBy.size(), 1u);
	EXPECT_EQ(sel->m_groupBy[0]->m_path[0], wxT("Manufacturer"));
	ASSERT_TRUE(sel->m_having != nullptr);
	EXPECT_EQ(sel->m_having->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_having->m_lhs->m_kind, ibQueryAstExprKind::Func);
}

// A COLUMN MAY BE CALLED BY A WORD OF THE LANGUAGE, and so may what TOTALS makes of it: a report over `Left`, `Over` and `Rank` is
// composed into TOTALS SUM(Left) AS Left, and was refused by the parser its composer writes for (2027-01-02).
TEST(QueryL4Parser, AWordOfTheLanguageAfterAsIsANameEverywhere)
{
	auto sel = Parse(wxT("SELECT T.Left AS Left, T.Over AS Over, Rank FROM &Lines AS Order ")
		wxT("TOTALS SUM(Left) AS Left, SUM(Over) AS Over BY OVERALL, Rank AS Group"));
	ASSERT_TRUE(sel != nullptr);
	ASSERT_EQ(sel->m_projections.size(), 3u);
	EXPECT_EQ(sel->m_projections[2].m_expr->m_kind, ibQueryAstExprKind::Column);
	EXPECT_EQ(sel->m_projections[2].m_expr->m_path[0], wxT("Rank"));
	EXPECT_EQ(sel->m_from.m_alias, wxT("Order"));
	ASSERT_EQ(sel->m_totalsAggregates.size(), 2u);
	EXPECT_EQ(sel->m_totalsAggregates[0].m_alias, wxT("Left"));
	EXPECT_EQ(sel->m_totalsAggregates[1].m_alias, wxT("Over"));
	ASSERT_EQ(sel->m_totalsBy.size(), 1u);
	EXPECT_EQ(sel->m_totalsBy[0].m_alias, wxT("Group"));
}

TEST(QueryL4Parser, AnAggregateNameWithoutACallIsAColumn)
{
	// THE SAME RULE AS `OrderByStillReadsAKeywordAsAName`, ARRIVING AT THE AGGREGATES. A document
	// line that keeps its total in a field called `Sum` is the most ordinary thing in an accounting
	// base there is, and `SUM(Sum)` used to die on "expected '(' after an aggregate function"
	// pointing at the INNER word — a message about the parser's state, not about the query. The
	// branch took the word before asking whether a call followed.
	//
	// Qualifying it (`SUM(g.Sum)`) worked, which made the refusal look like a rule about
	// qualification. It was not.
	auto sel = Parse(wxT("SELECT SUM(Sum) AS s, Count FROM Document.GoodsIssue.Goods"));
	ASSERT_TRUE(sel != nullptr);
	ASSERT_EQ(sel->m_projections.size(), 2u);

	const ibQueryAstExprPtr& agg = sel->m_projections[0].m_expr;
	ASSERT_EQ(agg->m_kind, ibQueryAstExprKind::Func);
	EXPECT_EQ(agg->m_func, ibQueryKeyword::Sum);
	ASSERT_TRUE(agg->m_arg != nullptr);
	EXPECT_EQ(agg->m_arg->m_kind, ibQueryAstExprKind::Column);
	ASSERT_EQ(agg->m_arg->m_path.size(), 1u);
	EXPECT_EQ(agg->m_arg->m_path[0], wxT("Sum"));

	// …and one standing on its own in the select list, with no call anywhere near it.
	EXPECT_EQ(sel->m_projections[1].m_expr->m_kind, ibQueryAstExprKind::Column);
	EXPECT_EQ(sel->m_projections[1].m_expr->m_path[0], wxT("Count"));
}

TEST(QueryL4Parser, ValueWithoutACallIsAColumn)
{
	// …AND AT VALUE. A constant's one field is called `Value`, and `SELECT Value FROM Constant.Rate` died on
	// "expected '(' after VALUE": the branch took the word before asking whether a call followed.
	auto sel = Parse(wxT("SELECT Value, VALUE(Enum.Kind.Retail) AS k FROM Constant.Rate"));
	ASSERT_TRUE(sel != nullptr);
	ASSERT_EQ(sel->m_projections.size(), 2u);

	const ibQueryAstExprPtr& field = sel->m_projections[0].m_expr;
	EXPECT_EQ(field->m_kind, ibQueryAstExprKind::Column);
	ASSERT_EQ(field->m_path.size(), 1u);
	EXPECT_EQ(field->m_path[0], wxT("Value"));

	// …and with its bracket it is still the reference constant.
	EXPECT_EQ(sel->m_projections[1].m_expr->m_kind, ibQueryAstExprKind::Value);
}

TEST(QueryL4Parser, CountStar)
{
	auto sel = Parse(wxT("SELECT COUNT(*) AS n FROM Document.Orders"));
	const ibQueryAstExprPtr& agg = sel->m_projections[0].m_expr;
	ASSERT_EQ(agg->m_kind, ibQueryAstExprKind::Func);
	EXPECT_EQ(agg->m_func, ibQueryKeyword::Count);
	EXPECT_TRUE(agg->m_star);
}

TEST(QueryL4Parser, LikeInBetweenIsNull)
{
	auto sel = Parse(wxT("SELECT * FROM Catalog.X WHERE Name LIKE \"A%\" "
	                     "AND Code IN (\"1\", \"2\") AND Qty BETWEEN 1 AND 10 AND Ref IS NULL"));
	// the WHERE is a left-deep AND chain of 4 predicates; check each kind appears
	ASSERT_TRUE(sel->m_where != nullptr);
	// flatten the AND chain
	std::vector<ibQueryAstExprKind> kinds;
	std::function<void(const ibQueryAstExprPtr&)> walk = [&](const ibQueryAstExprPtr& n) {
		if (n->m_kind == ibQueryAstExprKind::Logical && !n->m_isOr) { walk(n->m_lhs); walk(n->m_rhs); }
		else kinds.push_back(n->m_kind);
	};
	walk(sel->m_where);
	ASSERT_EQ(kinds.size(), 4u);
	EXPECT_EQ(kinds[0], ibQueryAstExprKind::Like);
	EXPECT_EQ(kinds[1], ibQueryAstExprKind::In);
	EXPECT_EQ(kinds[2], ibQueryAstExprKind::Between);
	EXPECT_EQ(kinds[3], ibQueryAstExprKind::IsNull);
}

TEST(QueryL4Parser, NotInAndNotLike)
{
	auto sel = Parse(wxT("SELECT * FROM Catalog.X WHERE Code NOT IN (\"1\") AND Name NOT LIKE \"Z%\""));
	std::vector<ibQueryAstExprPtr> leaves;
	std::function<void(const ibQueryAstExprPtr&)> walk = [&](const ibQueryAstExprPtr& n) {
		if (n->m_kind == ibQueryAstExprKind::Logical && !n->m_isOr) { walk(n->m_lhs); walk(n->m_rhs); }
		else leaves.push_back(n);
	};
	walk(sel->m_where);
	ASSERT_EQ(leaves.size(), 2u);
	EXPECT_EQ(leaves[0]->m_kind, ibQueryAstExprKind::In);
	EXPECT_TRUE(leaves[0]->m_negated);
	EXPECT_EQ(leaves[1]->m_kind, ibQueryAstExprKind::Like);
	EXPECT_TRUE(leaves[1]->m_negated);
}

TEST(QueryL4Parser, JoinInnerAndLeft)
{
	auto sel = Parse(wxT("SELECT * FROM Document.Orders AS o "
	                     "INNER JOIN Catalog.Clients AS c ON o.Client = c.Ref "
	                     "LEFT JOIN Catalog.Stores AS s ON o.Store = s.Ref"));
	ASSERT_EQ(sel->m_joins.size(), 2u);
	EXPECT_EQ(sel->m_joins[0].m_kind, ibQueryJoinKindAst::Inner);
	EXPECT_EQ(sel->m_joins[0].m_source.m_alias, wxT("c"));
	ASSERT_TRUE(sel->m_joins[0].m_on != nullptr);
	EXPECT_EQ(sel->m_joins[0].m_on->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(sel->m_joins[1].m_kind, ibQueryJoinKindAst::Left);
}

// A join may hold joins of its own, their ON first and its own last, as the standard writes a joined table on the right
// of a join. Where the row of joins means the same, the group is laid in it after its first table; where it would not,
// the text is refused in words that say how to write it (#779).
TEST(QueryL4Parser, AJoinHoldingJoinsIsReadAsTheRowItMeans)
{
	auto inner = Parse(wxT("SELECT A.Item FROM InformationRegister.Analogues AS A "
	                       "INNER JOIN Catalog.Products AS B "
	                       "LEFT JOIN InformationRegister.Prices AS C ON B.Ref = C.Item "
	                       "ON A.Item = B.Ref"));
	ASSERT_EQ(inner->m_joins.size(), 2u);
	EXPECT_EQ(inner->m_joins[0].m_kind, ibQueryJoinKindAst::Inner);
	EXPECT_EQ(inner->m_joins[0].m_source.m_alias, wxT("B"));
	ASSERT_TRUE(inner->m_joins[0].m_on != nullptr);
	EXPECT_EQ(inner->m_joins[0].m_on->m_lhs->m_path.front(), wxT("A"));
	EXPECT_EQ(inner->m_joins[1].m_kind, ibQueryJoinKindAst::Left);
	EXPECT_EQ(inner->m_joins[1].m_source.m_alias, wxT("C"));
	ASSERT_TRUE(inner->m_joins[1].m_on != nullptr);
	EXPECT_EQ(inner->m_joins[1].m_on->m_lhs->m_path.front(), wxT("B"));

	// Under a LEFT join, a nested LEFT join whose ON compares a field of a table before it goes empty with B.
	auto left = Parse(wxT("SELECT A.Item FROM InformationRegister.Analogues AS A "
	                      "LEFT JOIN Catalog.Products AS B "
	                      "LEFT JOIN InformationRegister.Prices AS C ON B.Ref = C.Item AND C.Active "
	                      "LEFT JOIN Catalog.Units AS D ON C.Unit = D.Ref "
	                      "ON A.Item = B.Ref "
	                      "WHERE A.Item <> &Item"));
	ASSERT_EQ(left->m_joins.size(), 3u);
	EXPECT_EQ(left->m_joins[0].m_source.m_alias, wxT("B"));
	EXPECT_EQ(left->m_joins[1].m_source.m_alias, wxT("C"));
	EXPECT_EQ(left->m_joins[2].m_source.m_alias, wxT("D"));
	EXPECT_TRUE(left->m_where != nullptr);

	const auto refused = [](const wxChar* text) {
		try {
			Parse(text);
			return false;
		}
		catch (const ibQueryRefusal& err) {
			return err.GetErrorDescription().Contains(wxT("nested query"));
		}
	};
	EXPECT_TRUE(refused(wxT("SELECT A.Item FROM InformationRegister.Analogues AS A LEFT JOIN Catalog.Products AS B "
		"INNER JOIN InformationRegister.Prices AS C ON B.Ref = C.Item ON A.Item = B.Ref")))
		<< "an INNER join under a LEFT one drops a B the row could not";
	EXPECT_TRUE(refused(wxT("SELECT A.Item FROM InformationRegister.Analogues AS A LEFT JOIN Catalog.Products AS B "
		"LEFT JOIN InformationRegister.Prices AS C ON C.Active ON A.Item = B.Ref")))
		<< "an ON that reads no table before it keeps C where B is empty";
	EXPECT_TRUE(refused(wxT("SELECT A.Item FROM InformationRegister.Analogues AS A INNER JOIN Catalog.Products AS B "
		"LEFT JOIN InformationRegister.Prices AS C ON B.Ref = C.Item ON A.Item = C.Item")))
		<< "the outer ON reads a nested table the row has not joined yet";
}

TEST(QueryL4Parser, TotalsByDimensions)
{
	// TOTALS <aggregates> BY <dimension levels> — hierarchical subtotals.
	auto sel = Parse(wxT("SELECT Client, Amount FROM Document.Sales "
	                     "ORDER BY Client "
	                     "TOTALS SUM(Amount), MAX(Date) BY Client, Store Hierarchy"));
	EXPECT_TRUE(sel->m_hasTotals);
	ASSERT_EQ(sel->m_totalsAggregates.size(), 2u);
	EXPECT_EQ(sel->m_totalsAggregates[0].m_expr->m_func, ibQueryKeyword::Sum);
	EXPECT_EQ(sel->m_totalsAggregates[0].m_expr->m_arg->m_path[0], wxT("Amount"));
	EXPECT_EQ(sel->m_totalsAggregates[1].m_expr->m_func, ibQueryKeyword::Max);
	// A RESOURCE NOBODY NAMED carries no alias — the engine names it after its argument.
	EXPECT_TRUE(sel->m_totalsAggregates[0].m_alias.IsEmpty());
	ASSERT_EQ(sel->m_totalsBy.size(), 2u);
	ASSERT_EQ(sel->m_totalsBy[0].m_fields.size(), 1u);                       // a bare dimension is a level of ONE field
	EXPECT_EQ(sel->m_totalsBy[0].Head()->m_expr->m_path[0], wxT("Client"));
	EXPECT_EQ(sel->m_totalsBy[0].HeadUnfold(), ibQueryDimUnfold::Elements);  // no keyword => Elements
	EXPECT_EQ(sel->m_totalsBy[1].Head()->m_expr->m_path[0], wxT("Store"));
	EXPECT_EQ(sel->m_totalsBy[1].HeadUnfold(), ibQueryDimUnfold::Hierarchy); // explicit HIERARCHY
	EXPECT_TRUE(sel->m_totalsBy[0].m_alias.IsEmpty());                    // no name given => the column's own
}

// A DIMENSION LEVEL CAN BE NAMED. Without it, two levels over the same column answer to the same
// name and one of them wins — which is the whole reason the alias exists (ibQueryTotalDim::m_alias).
TEST(QueryL4Parser, TotalsDimensionAlias)
{
	auto sel = Parse(wxT("SELECT Client, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY Date HIERARCHY AS Period, Client AS Buyer"));
	ASSERT_EQ(sel->m_totalsBy.size(), 2u);
	EXPECT_EQ(sel->m_totalsBy[0].Head()->m_expr->m_path[0], wxT("Date"));
	EXPECT_EQ(sel->m_totalsBy[0].HeadUnfold(), ibQueryDimUnfold::Hierarchy);   // the unfold stays the dimension's
	EXPECT_EQ(sel->m_totalsBy[0].m_alias, wxT("Period"));                  // the alias is the LEVEL's
	EXPECT_EQ(sel->m_totalsBy[1].m_alias, wxT("Buyer"));

	// The bare form (no AS) reads the same way — an identifier after a dimension can only be its name.
	auto bare = Parse(wxT("SELECT Amount FROM Document.Sales TOTALS SUM(Amount) BY Client Buyer"));
	ASSERT_EQ(bare->m_totalsBy.size(), 1u);
	EXPECT_EQ(bare->m_totalsBy[0].m_alias, wxT("Buyer"));
}

// ONE LEVEL OVER SEVERAL FIELDS. The bracket is what says "together": inside it the comma separates
// FIELDS OF ONE LEVEL, outside it the comma separates LEVELS — and a report grouping by partner and
// contract at once is one heading, not two nested ones.
TEST(QueryL4Parser, TotalsLevelOverSeveralFields)
{
	auto sel = Parse(wxT("SELECT Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY (Partner, Contract) AS Party, Store"));
	ASSERT_EQ(sel->m_totalsBy.size(), 2u);                                 // TWO levels, not three

	ASSERT_EQ(sel->m_totalsBy[0].m_fields.size(), 2u);                     // the bracketed pair is ONE level
	EXPECT_EQ(sel->m_totalsBy[0].m_fields[0].m_expr->m_path[0], wxT("Partner"));
	EXPECT_EQ(sel->m_totalsBy[0].m_fields[1].m_expr->m_path[0], wxT("Contract"));
	EXPECT_EQ(sel->m_totalsBy[0].m_alias, wxT("Party"));                   // the name belongs to the LEVEL
	EXPECT_FALSE(sel->m_totalsBy[0].IsSingleField());

	ASSERT_EQ(sel->m_totalsBy[1].m_fields.size(), 1u);                     // and the plain one beside it
	EXPECT_EQ(sel->m_totalsBy[1].Head()->m_expr->m_path[0], wxT("Store"));
}

// BY … PERIODS(unit[, from, to]) — read where the unfold is read, because it says the same KIND of
// thing: how that field is read. The unit is a bare word (the lowering owns that vocabulary, the
// same one a register's Turnovers argument is read by) and both bounds are optional.
TEST(QueryL4Parser, TotalsLevelByPeriods)
{
	auto sel = Parse(wxT("SELECT Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY Date PERIODS(Month, &From, &To) AS Period, Store"));
	ASSERT_EQ(sel->m_totalsBy.size(), 2u);

	const ibQueryTotalField* head = sel->m_totalsBy[0].Head();
	ASSERT_TRUE(head != nullptr);
	EXPECT_EQ(head->m_expr->m_path[0], wxT("Date"));
	ASSERT_TRUE(head->m_periods != nullptr);
	EXPECT_EQ(head->m_periods->m_unit, wxT("Month"));
	ASSERT_TRUE(head->m_periods->m_from != nullptr);
	ASSERT_TRUE(head->m_periods->m_to   != nullptr);
	EXPECT_EQ(sel->m_totalsBy[0].m_alias, wxT("Period"));     // the level still names itself

	// …and the plain level beside it is untouched: nothing about PERIODS changes how the list reads.
	ASSERT_TRUE(sel->m_totalsBy[1].Head() != nullptr);
	EXPECT_TRUE(sel->m_totalsBy[1].Head()->m_periods == nullptr);
}

// ONE LEVEL FIELD FROM TEXT, and back. The query constructor edits a level's fields as text, so it
// reads them through the LANGUAGE and writes them through the RENDERER — the pair below is what
// keeps a form from quietly dropping what it does not recognise (it did: a hand-written PERIODS was
// invisible in the grid, and the next edit of that cell threw it away).
TEST(QueryL4Parser, TotalsFieldFromTextRoundTrips)
{
	ibQueryParser parser;

	const ibQueryTotalField plain = parser.ParseTotalsField(wxT("Store"));
	EXPECT_EQ(plain.m_unfold, ibQueryDimUnfold::Elements);
	EXPECT_TRUE(plain.m_periods == nullptr);
	EXPECT_EQ(ibRenderTotalField(plain), wxT("Store"));

	const ibQueryTotalField unfolded = parser.ParseTotalsField(wxT("Store HIERARCHY"));
	EXPECT_EQ(unfolded.m_unfold, ibQueryDimUnfold::Hierarchy);
	EXPECT_EQ(ibRenderTotalField(unfolded), wxT("Store HIERARCHY"));

	const ibQueryTotalField periodic = parser.ParseTotalsField(wxT("Period PERIODS(Month, &From, &To)"));
	ASSERT_TRUE(periodic.m_periods != nullptr);
	EXPECT_EQ(periodic.m_periods->m_unit, wxT("Month"));
	EXPECT_EQ(ibRenderTotalField(periodic), wxT("Period PERIODS(Month, &From, &To)"));

	// …and the unwritten bound stays unwritten: an empty slot means "from the data", so putting one
	// back would be the renderer answering for the author.
	const ibQueryTotalField bare = parser.ParseTotalsField(wxT("Period PERIODS(Day)"));
	EXPECT_EQ(ibRenderTotalField(bare), wxT("Period PERIODS(Day)"));

	// Text the language does not accept is refused, not half-read.
	EXPECT_THROW(parser.ParseTotalsField(wxT("Period PERIODS(Month) AND")), ibQueryRefusal);
}

// The bounds are OPTIONAL — `PERIODS(Month)` alone is the whole of it, and the series is then padded
// between the first and the last period the data holds.
TEST(QueryL4Parser, TotalsPeriodsWithoutBounds)
{
	auto sel = Parse(wxT("SELECT Amount FROM Document.Sales TOTALS SUM(Amount) BY Date PERIODS(Day)"));
	ASSERT_EQ(sel->m_totalsBy.size(), 1u);
	const ibQueryTotalField* head = sel->m_totalsBy[0].Head();
	ASSERT_TRUE(head != nullptr && head->m_periods != nullptr);
	EXPECT_EQ(head->m_periods->m_unit, wxT("Day"));
	EXPECT_TRUE(head->m_periods->m_from == nullptr);
	EXPECT_TRUE(head->m_periods->m_to   == nullptr);
}

// ONTO NAMES A RESULT — and it is the pair to INTO, not a synonym: INTO makes a temporary table and
// hands back a row count, ONTO names the result that comes back. A reader then asks for "Sales"
// instead of "the third statement", which is the one thing a position cannot survive: inserting a
// statement above it renumbers everything below.
TEST(QueryL4Parser, OntoNamesTheResult)
{
	auto sel = Parse(wxT("SELECT Client, Amount ONTO Sales FROM Document.Sales"));
	EXPECT_EQ(sel->m_ontoName, wxT("Sales"));
	EXPECT_TRUE(sel->m_intoTemp.IsEmpty());

	// Written where INTO is written, and rendered back to the same place.
	const ibString text = ibRenderQuery(*sel);
	EXPECT_TRUE(text.Contains(wxT("ONTO Sales")));
	EXPECT_EQ(Parse(text)->m_ontoName, wxT("Sales"));
}

// A QUERY RESULT LINK. A later statement READS a result an earlier one named, and it
// says so the way it says everything else: by naming it as a source and joining to it. The language
// needs nothing new for this; what it needs is that a bare name in FROM stays a bare name until
// somebody resolves it (the package does, at execution).
TEST(QueryL4Parser, AStatementCanReadANamedResult)
{
	auto package = ibQueryParser().ParsePackage(
		// ⚠ ONTO STANDS WHERE INTO STANDS — after the projection, before FROM. That is the whole
		// point of the pair, and writing it at the end is a syntax error, not a second spelling.
		wxT("SELECT Partner, Amount ONTO Sales FROM Document.Sales;")
		wxT("SELECT S.Partner FROM Sales AS S INNER JOIN Document.Plan AS P ON P.Partner = S.Partner"));
	ASSERT_EQ(package.m_statements.size(), 2u);

	const ibQuerySelectPtr first = package.m_statements[0].m_select;
	ASSERT_TRUE(first != nullptr);
	EXPECT_EQ(first->m_ontoName, wxT("Sales"));

	// The reader keeps the NAME — resolving it into that statement's own select is the package's
	// job at execution, not the parser's. A parser that resolved it would have to know what the
	// statements around it are, which is exactly the coupling this language does not have.
	const ibQuerySelectPtr second = package.m_statements[1].m_select;
	ASSERT_TRUE(second != nullptr);
	ASSERT_EQ(second->m_from.m_name.size(), 1u);
	EXPECT_EQ(second->m_from.m_name.front(), wxT("Sales"));
	EXPECT_EQ(second->m_from.m_alias, wxT("S"));
	EXPECT_TRUE(second->m_from.m_subquery == nullptr);
	ASSERT_EQ(second->m_joins.size(), 1u);
}

// THE TWO CANNOT BOTH BE WRITTEN. An INTO statement returns no result, so naming that result names
// nothing — refused with a sentence rather than by quietly ignoring one of the two words.
TEST(QueryL4Parser, IntoAndOntoTogetherAreRefused)
{
	EXPECT_THROW(Parse(wxT("SELECT Client INTO Tmp ONTO Sales FROM Document.Sales")), ibQueryRefusal);
}

// THE UNFOLD BELONGS TO THE FIELD, so a level may take one field through a hierarchy and the next
// one flat. What the ENGINE does with that combination is its own refusal (a hierarchy walks one
// parent chain) — the language reads it, which is what keeps the two answers separable.
TEST(QueryL4Parser, TotalsLevelFieldsKeepTheirOwnUnfold)
{
	auto sel = Parse(wxT("SELECT Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY (Store HIERARCHY, Partner)"));
	ASSERT_EQ(sel->m_totalsBy.size(), 1u);
	ASSERT_EQ(sel->m_totalsBy[0].m_fields.size(), 2u);
	EXPECT_EQ(sel->m_totalsBy[0].m_fields[0].m_unfold, ibQueryDimUnfold::Hierarchy);
	EXPECT_EQ(sel->m_totalsBy[0].m_fields[1].m_unfold, ibQueryDimUnfold::Elements);
}

TEST(QueryL4Parser, SyntaxErrorThrows)
{
	EXPECT_THROW(Parse(wxT("SELECT FROM Catalog.X")), ibQueryRefusal);          // empty select list
	EXPECT_THROW(Parse(wxT("SELECT Code Catalog.X")),  ibQueryRefusal);         // missing FROM
	EXPECT_THROW(Parse(wxT("SELECT Code FROM")),       ibQueryRefusal);         // missing source
}

// --- the extended grammar: arithmetic, CASE, UNION, IN-subquery, source-args, subquery source -------

TEST(QueryL4Parser, ArithmeticPrecedence)
{
	// Qty * Price + 1  ==  (Qty * Price) + 1   (* binds tighter than +)
	auto sel = Parse(wxT("SELECT Qty * Price + 1 AS total FROM Catalog.X"));
	ASSERT_EQ(sel->m_projections.size(), 1u);
	const ibQueryAstExprPtr& e = sel->m_projections[0].m_expr;
	ASSERT_EQ(e->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(e->m_arith, ibQueryArithOp::Add);                 // top is +
	EXPECT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Literal);      // ... + 1
	ASSERT_EQ(e->m_lhs->m_kind, ibQueryAstExprKind::Arith);        // (Qty * Price)
	EXPECT_EQ(e->m_lhs->m_arith, ibQueryArithOp::Mul);
	EXPECT_EQ(e->m_lhs->m_lhs->m_path[0], wxT("Qty"));
	EXPECT_EQ(e->m_lhs->m_rhs->m_path[0], wxT("Price"));
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("total"));
}

TEST(QueryL4Parser, CaseExpression)
{
	auto sel = Parse(wxT("SELECT CASE WHEN Qty > 100 THEN \"bulk\" ELSE \"unit\" END AS kind FROM Catalog.X"));
	const ibQueryAstExprPtr& e = sel->m_projections[0].m_expr;
	ASSERT_EQ(e->m_kind, ibQueryAstExprKind::Case);
	ASSERT_EQ(e->m_cases.size(), 1u);
	EXPECT_EQ(e->m_cases[0].first->m_kind, ibQueryAstExprKind::Compare);   // WHEN Qty > 100
	EXPECT_EQ(e->m_cases[0].second->m_kind, ibQueryAstExprKind::Literal);  // THEN "bulk"
	ASSERT_TRUE(e->m_else != nullptr);                                  // ELSE "unit"
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("kind"));
}

TEST(QueryL4Parser, UnionBranchesAndTrailingOrder)
{
	auto sel = Parse(wxT("SELECT Code FROM Catalog.X UNION ALL SELECT Code FROM Catalog.Y ORDER BY Code"));
	ASSERT_EQ(sel->m_unions.size(), 1u);                       // one extra branch
	EXPECT_EQ(sel->m_from.m_name[1], wxT("X"));                // first branch
	EXPECT_EQ(sel->m_unions[0]->m_from.m_name[1], wxT("Y"));   // union branch
	ASSERT_EQ(sel->m_orderBy.size(), 1u);                      // ORDER applies to the whole union
	EXPECT_TRUE(sel->m_unions[0]->m_orderBy.empty());          // not to the branch
}

TEST(QueryL4Parser, InSubquery)
{
	auto sel = Parse(wxT("SELECT * FROM Catalog.X WHERE Ref IN (SELECT Owner FROM Catalog.Y)"));
	ASSERT_TRUE(sel->m_where != nullptr);
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::In);
	EXPECT_TRUE(sel->m_where->m_list.empty());                 // no value list
	ASSERT_TRUE(sel->m_where->m_subquery != nullptr);          // a nested SELECT instead
	EXPECT_EQ(sel->m_where->m_subquery->m_from.m_name[1], wxT("Y"));
}

// A ROW BEFORE IN: `(a, b) [NOT] IN (SELECT x, y …)` — the row's fields in m_args, compared with the select's in
// their order (2026-11-14).
TEST(QueryL4Parser, RowInSubquery)
{
	auto sel = Parse(wxT("SELECT * FROM Catalog.X WHERE (Owner, Code) NOT IN (SELECT Owner, Code FROM Catalog.Y)"));
	ASSERT_TRUE(sel->m_where != nullptr);
	ASSERT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::In);
	EXPECT_TRUE(sel->m_where->m_negated);
	ASSERT_TRUE(sel->m_where->m_lhs != nullptr);
	ASSERT_EQ(sel->m_where->m_lhs->m_kind, ibQueryAstExprKind::Row);
	ASSERT_EQ(sel->m_where->m_lhs->m_args.size(), 2u);
	EXPECT_EQ(sel->m_where->m_lhs->m_args[1]->m_kind, ibQueryAstExprKind::Column);
	ASSERT_TRUE(sel->m_where->m_subquery != nullptr);
	EXPECT_EQ(sel->m_where->m_subquery->m_projections.size(), 2u);
	// Its fields are OPERANDS — the walk the query constructor renames, drops and checks names by.
	size_t operands = 0;
	ibQueryForEachOperand(*sel->m_where->m_lhs, [&operands](const ibQueryAstExprPtr& field) { operands += field ? 1 : 0; });
	EXPECT_EQ(operands, 2u);
}

// …AND NOWHERE ELSE: a row is several values, and only IN (SELECT …) compares several at once.
TEST(QueryL4Parser, RowElsewhereIsRefused)
{
	EXPECT_THROW(Parse(wxT("SELECT * FROM Catalog.X WHERE (Owner, Code) = (1, 2)")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT * FROM Catalog.X WHERE (Owner, Code) IN (1, 2)")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT * FROM Catalog.X WHERE (Owner, Code) IN HIERARCHY (&P)")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT (Owner, Code) FROM Catalog.X")), ibQueryRefusal);
	// A parenthesised condition stays one: no comma, no row.
	auto sel = Parse(wxT("SELECT * FROM Catalog.X WHERE (Code = 1)"));
	ASSERT_TRUE(sel->m_where != nullptr);
	EXPECT_EQ(sel->m_where->m_kind, ibQueryAstExprKind::Compare);
}

TEST(QueryL4Parser, SourceCallArgs)
{
	auto sel = Parse(wxT("SELECT * FROM AccumulationRegister.Goods.Balance(&Period, &Filter) AS b"));
	ASSERT_EQ(sel->m_from.m_name.size(), 3u);                  // AccumulationRegister.Goods.Balance
	EXPECT_EQ(sel->m_from.m_name[2], wxT("Balance"));
	ASSERT_EQ(sel->m_from.m_args.size(), 2u);                  // (&Period, &Filter)
	EXPECT_EQ(sel->m_from.m_args[0]->m_kind, ibQueryAstExprKind::Param);
	EXPECT_EQ(sel->m_from.m_args[0]->m_paramName, wxT("Period"));
	EXPECT_EQ(sel->m_from.m_alias, wxT("b"));
}

TEST(QueryL4Parser, SubquerySource)
{
	auto sel = Parse(wxT("SELECT s.Code FROM (SELECT Code FROM Catalog.X WHERE Price > 0) AS s"));
	EXPECT_TRUE(sel->m_from.m_name.empty());
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_EQ(sel->m_from.m_alias, wxT("s"));
	EXPECT_EQ(sel->m_from.m_subquery->m_from.m_name[1], wxT("X"));
	ASSERT_TRUE(sel->m_from.m_subquery->m_where != nullptr);
}

TEST(QueryL4Parser, ModuloIsArithmetic)
{
	auto sel = Parse(wxT("SELECT Id % 2 AS r FROM Catalog.X"));
	const ibQueryAstExprPtr& e = sel->m_projections[0].m_expr;
	ASSERT_EQ(e->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(e->m_arith, ibQueryArithOp::Mod);
}

// ===========================================================================
// TOP n — row limit on the SELECT core.
// ===========================================================================

TEST(QueryL4Parser, TopN_ParsedOnCore)
{
	auto sel = Parse(wxT("SELECT TOP 10 Code FROM Catalog.Products ORDER BY Code"));
	ASSERT_TRUE(sel != nullptr);
	EXPECT_EQ(sel->m_top, 10);
	ASSERT_EQ(sel->m_projections.size(), 1u);
}

TEST(QueryL4Parser, TopN_WithDistinct)
{
	auto sel = Parse(wxT("SELECT TOP 5 DISTINCT Code FROM Catalog.Products"));
	EXPECT_EQ(sel->m_top, 5);
	EXPECT_TRUE(sel->m_distinct);
}

TEST(QueryL4Parser, TopN_PerUnionBranch)
{
	auto sel = Parse(wxT("SELECT TOP 7 Code FROM Catalog.A UNION SELECT TOP 3 Code FROM Catalog.B"));
	EXPECT_EQ(sel->m_top, 7);
	ASSERT_EQ(sel->m_unions.size(), 1u);
	EXPECT_EQ(sel->m_unions[0]->m_top, 3);
}

TEST(QueryL4Parser, TopN_InSubquery)
{
	auto sel = Parse(wxT("SELECT Code FROM (SELECT TOP 100 Code FROM Catalog.Products) AS s"));
	EXPECT_EQ(sel->m_top, 0);
	ASSERT_TRUE(sel->m_from.m_subquery != nullptr);
	EXPECT_EQ(sel->m_from.m_subquery->m_top, 100);
}

// `FIRST n` is the language's row limit, `TOP n` another dialect's it reads the same - and either is written back FIRST.
TEST(QueryL4Parser, FirstN_IsTheRowLimit)
{
	auto first = Parse(wxT("SELECT FIRST 10 DISTINCT Code FROM Catalog.Products"));
	EXPECT_EQ(first->m_top, 10);
	EXPECT_TRUE(first->m_distinct);
	auto distinct = Parse(wxT("SELECT DISTINCT FIRST 10 Code FROM Catalog.Products"));   // the order other dialects have it in
	EXPECT_EQ(distinct->m_top, 10);
	EXPECT_TRUE(distinct->m_distinct);
	EXPECT_EQ(distinct->m_projections.size(), 1u);
	auto top = Parse(wxT("SELECT TOP 10 Code FROM Catalog.Products"));
	EXPECT_EQ(top->m_top, 10);
	EXPECT_TRUE(ibRenderQuery(*top).Contains(wxT("SELECT FIRST 10"))) << ibRenderQuery(*top).ToStdString();
	EXPECT_THROW(Parse(wxT("SELECT FIRST 0 Code FROM Catalog.Products")), ibQueryRefusal);
}

// A field that is named First stays a field.
TEST(QueryL4Parser, AFieldNamedFirst_IsAField)
{
	auto sel = Parse(wxT("SELECT First, Code FROM Catalog.Products"));
	ASSERT_TRUE(sel != nullptr);
	EXPECT_EQ(sel->m_projections.size(), 2u);
}

// ===========================================================================
// UNION vs UNION ALL — the per-branch keep-duplicates flag
// ===========================================================================

TEST(QueryL4Parser, UnionAll_FlagPerBranch)
{
	auto sel = Parse(
		wxT("SELECT Code FROM Catalog.A UNION SELECT Code FROM Catalog.B UNION ALL SELECT Code FROM Catalog.C"));
	ASSERT_EQ(sel->m_unions.size(), 2u);
	EXPECT_FALSE(sel->m_unions[0]->m_unionAll);   // plain UNION — dedupes
	EXPECT_TRUE(sel->m_unions[1]->m_unionAll);    // UNION ALL — keeps duplicates
}

// ===========================================================================
// The RETURN TRIP — AST back to query text (queryRender.{h,cpp})
//
// A constructor that can only GENERATE text is used once: the moment a query is
// edited by hand it can no longer read it. These tests pin the property that
// makes it a tool instead — text -> AST -> text -> AST, with the second AST
// equal to the first.
//
// Equality is checked by RE-RENDERING, not by comparing structs: two renders
// that agree mean the second parse understood everything the first one did.
// Byte-identity with the ORIGINAL source is deliberately not the contract —
// comments, line breaks and redundant parentheses belong to the author and the
// AST does not keep them.
// ===========================================================================

#include "core/query/queryRender.h"
#include "core/query/queryRewrite.h"   // ibQueryForEachCall

namespace {

// text -> AST -> text -> AST -> text; the last two must agree.
void ExpectRoundTrip(const ibString& source)
{
	ibQuerySelectPtr first = Parse(source);
	ASSERT_NE(nullptr, first) << "source did not parse: " << source.ToStdString();

	const ibString once = ibRenderQuery(*first);

	ibQuerySelectPtr second = Parse(once);
	ASSERT_NE(nullptr, second) << "rendered text did not parse back:\n" << once.ToStdString();

	const ibString twice = ibRenderQuery(*second);
	EXPECT_EQ(once, twice)
		<< "round trip is not stable\nfirst:\n" << once.ToStdString()
		<< "\nsecond:\n" << twice.ToStdString();
}

} // namespace

TEST(QueryRender, PlainSelectRoundTrips) {
	ExpectRoundTrip(wxT("SELECT Ref, Description FROM Catalog.Products"));
}

TEST(QueryRender, StarAndAliasRoundTrip) {
	ExpectRoundTrip(wxT("SELECT * FROM Catalog.Products AS p"));
	ExpectRoundTrip(wxT("SELECT p.Ref AS link FROM Catalog.Products AS p"));
	ExpectRoundTrip(wxT("SELECT p.*, g.Code FROM Document.Orders AS p INNER JOIN Catalog.Products AS g ON p.Item = g.Ref"));
}

TEST(QueryRender, DistinctAndTopSurvive) {
	ExpectRoundTrip(wxT("SELECT TOP 10 DISTINCT Ref FROM Catalog.Products"));
}

TEST(QueryRender, PredicatePrecedenceIsPreserved) {
	// THE CASE THAT MATTERS. The AST has no parentheses — the author's are
	// consumed by the parser — so rendering without them would re-associate on
	// the next parse: `a AND (b OR c)` coming back as `a AND b OR c` is a
	// different query, and a silent one.
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Code = \"1\" AND (Name = \"a\" OR Name = \"b\")"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE (Code = \"1\" OR Code = \"2\") AND Name = \"a\""));
}

TEST(QueryRender, PredicateFormsRoundTrip) {
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Name LIKE \"a%\""));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Name NOT LIKE \"a%\""));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Code IN (\"1\", \"2\", \"3\")"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Owner IS NULL"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Owner IS NOT NULL"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Price BETWEEN 10 AND 20"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE NOT (Code = \"1\")"));
}

TEST(QueryRender, ParametersAndAggregatesRoundTrip) {
	ExpectRoundTrip(wxT("SELECT SUM(Price) AS total FROM Catalog.Products WHERE Owner = &owner"));
	ExpectRoundTrip(wxT("SELECT COUNT(*) AS rows FROM Catalog.Products"));
}

TEST(QueryRender, JoinsRoundTrip) {
	ExpectRoundTrip(wxT("SELECT p.Ref FROM Catalog.Products AS p LEFT JOIN Catalog.Units AS u ON p.Unit = u.Ref"));
	// ⭐ A PRODUCT IS A COMMA. Two tables with nothing said about how they meet are MULTIPLIED, and
	// that is an ordinary, complete query written the way it has always been written.
	ExpectRoundTrip(wxT("SELECT p.Ref FROM Catalog.Products AS p, Catalog.Units AS u"));
}

// …and a JOIN always carries its ON. The omitted-ON shorthand used to mean "find the link yourself,
// one side probably references the other" — which made the same text mean different things depending
// on what the metadata held that day, AND took the syntax a product needed. One shape, one meaning.
TEST(QueryL4Parser, AJoinWithoutOnIsRefused) {
	EXPECT_THROW(Parse(wxT("SELECT p.Ref FROM Catalog.Products AS p INNER JOIN Catalog.Units AS u")),
	             ibQueryRefusal);
}

TEST(QueryRender, GroupHavingOrderRoundTrip) {
	ExpectRoundTrip(wxT("SELECT Owner, SUM(Price) AS total FROM Catalog.Products ")
		wxT("GROUP BY Owner HAVING SUM(Price) > 100 ORDER BY Owner DESC"));
}

TEST(QueryRender, SubqueryAndUnionRoundTrip) {
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Owner IN (SELECT Ref FROM Catalog.Owners)"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE (Owner, Code) NOT IN (SELECT Owner, Code FROM Catalog.Archive)"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products UNION ALL SELECT Ref FROM Catalog.Archive"));
}

// A PROJECTION IS AN EXPRESSION. The constructor's expression editor writes any of them into a
// field, so the parser has to read any of them back — else the window produces text its own engine
// refuses, which is the one thing this arc must never do.
TEST(QueryL4Parser, SelectListTakesAPredicate)
{
	auto sel = Parse(wxT("SELECT DeletionMark IS NULL AS Deleted, Code FROM Catalog.Products"));
	ASSERT_EQ(sel->m_projections.size(), 2u);
	EXPECT_EQ(sel->m_projections[0].m_expr->m_kind, ibQueryAstExprKind::IsNull);
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("Deleted"));
	EXPECT_EQ(sel->m_projections[1].m_expr->m_kind, ibQueryAstExprKind::Column);
}

TEST(QueryRender, PredicateProjectionRoundTrips) {
	ExpectRoundTrip(wxT("SELECT DeletionMark IS NULL AS Deleted FROM Catalog.Products"));
	ExpectRoundTrip(wxT("SELECT Price > 100 AS Expensive, Code FROM Catalog.Products"));
}

TEST(QueryRender, CaseRoundTrips) {
	ExpectRoundTrip(wxT("SELECT CASE WHEN Price > 100 THEN \"big\" ELSE \"small\" END AS size FROM Catalog.Products"));
}

// ⭐⭐ WHAT THE RENDERER WRITES, THE PARSER READS. Each shape below was written by the renderer and then
// refused by the parser — the one failure the query constructor cannot survive, because it renders its
// query and reads it straight back (an inventory of the two against each other, 2026-09-28).
TEST(QueryRender, OrderByACallRoundTrips) {
	// A word followed by `(` was read as a column, and the bracket as "unexpected text after the query".
	ExpectRoundTrip(wxT("SELECT Date FROM Document.Sales ORDER BY YEAR(Date) DESC, SUBSTRING(Number, 1, 3)"));
}

TEST(QueryRender, GroupByAComputedKeyRoundTrips) {
	// A group key was read as a primary, which stopped at the `*`.
	ExpectRoundTrip(wxT("SELECT Price * Qty AS Amount, COUNT(*) AS Lines FROM Catalog.Products GROUP BY Price * Qty"));
}

TEST(QueryRender, ACaseBranchGivingAConditionRoundTrips) {
	// THEN is read as a value: a condition there went out bare and came back as "expected END".
	ExpectRoundTrip(wxT("SELECT CASE WHEN Qty > 0 THEN (Price > 100) ELSE FALSE END AS Flag FROM Catalog.Products"));
}

TEST(QueryRender, ARefsTestInsideAComparisonRoundTrips) {
	// Unbracketed, the `=` after the type name belonged to nothing.
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE (Owner REFS Catalog.Vendors) = TRUE"));
}

TEST(QueryRender, TotalsRoundTrip) {
	ExpectRoundTrip(wxT("SELECT Owner, Price FROM Catalog.Products TOTALS SUM(Price) BY Owner"));
	ExpectRoundTrip(wxT("SELECT Owner, Price FROM Catalog.Products TOTALS SUM(Price) BY Owner HIERARCHY"));
	// PERIODS survives with exactly as many arguments as were written — a bound left out means
	// "from the data", and spelling one back would be the renderer answering for the author.
	ExpectRoundTrip(wxT("SELECT Date, Price FROM Catalog.Products TOTALS SUM(Price) BY Date PERIODS(Month)"));
	ExpectRoundTrip(wxT("SELECT Date, Price FROM Catalog.Products "
	                    "TOTALS SUM(Price) BY Date PERIODS(Day, &From, &To) AS Period"));
	// ⭐ AN UPPER BOUND WITH NO LOWER ONE — "up to here, starting wherever the data does". The comma
	// holds the empty place, which is what the renderer writes and what the constructor's periodicity
	// panel composes; if this form did not parse, setting only a `To` in the form would be refused
	// while the same text hand-written would run.
	ExpectRoundTrip(wxT("SELECT Date, Price FROM Catalog.Products "
	                    "TOTALS SUM(Price) BY Date PERIODS(Month, , &To)"));
	// The level's NAME survives the trip — written with AS, so the render cannot be read back as a
	// second dimension.
	ExpectRoundTrip(wxT("SELECT Owner, Price FROM Catalog.Products TOTALS SUM(Price) BY Owner AS Seller"));
	ExpectRoundTrip(wxT("SELECT Owner, Price FROM Catalog.Products "
	                    "TOTALS SUM(Price) BY Owner HIERARCHY AS Seller, Code AS Article"));
}

TEST(QueryRender, ExpressionAloneRenders) {
	// For a constructor's filter row or a diagnostic naming the offending term.
	ibQuerySelectPtr select = Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Code = \"1\""));
	ASSERT_NE(nullptr, select);
	ASSERT_NE(nullptr, select->m_where);
	EXPECT_EQ(wxT("Code = \"1\""), ibRenderQueryExpr(*select->m_where));
}

// ===========================================================================
//  The constructor's own surface — ALLOWED / INTO / DROP / LOCK, the
//  PACKAGE, and a lone expression parsed back.
//
//  Every one of these exists because a constructor tab edits it, and each is
//  pinned the same way the rest of the language is: what the renderer writes,
//  the parser reads. A constructor that emits a clause its own parser cannot
//  read back is the one failure mode that makes the tool abandoned.
// ===========================================================================

namespace {

ibQueryPackage ParsePkg(const ibString& text)
{
	ibQueryParser parser;
	return parser.ParsePackage(text);
}

// text -> package -> text -> package -> text; the last two must agree.
void ExpectPackageRoundTrip(const ibString& source)
{
	const ibQueryPackage first = ParsePkg(source);
	const ibString once = ibRenderQueryPackage(first);

	const ibQueryPackage second = ParsePkg(once);
	const ibString twice = ibRenderQueryPackage(second);

	EXPECT_EQ(once, twice)
		<< "package round trip is not stable\nfirst:\n" << once.ToStdString()
		<< "\nsecond:\n" << twice.ToStdString();
}

} // namespace

TEST(QueryL4Parser, AllowedIsParsedAndIsNotTheDefault)
{
	auto plain = Parse(wxT("SELECT Ref FROM Catalog.Products"));
	ASSERT_NE(nullptr, plain);
	EXPECT_FALSE(plain->m_allowed) << "ALLOWED must never be the default — a quiet refusal is a lie";

	auto allowed = Parse(wxT("SELECT ALLOWED Ref FROM Catalog.Products"));
	ASSERT_NE(nullptr, allowed);
	EXPECT_TRUE(allowed->m_allowed);
}

TEST(QueryL4Parser, AllowedComposesWithTopAndDistinct)
{
	auto sel = Parse(wxT("SELECT ALLOWED TOP 10 DISTINCT Ref FROM Catalog.Products"));
	ASSERT_NE(nullptr, sel);
	EXPECT_TRUE(sel->m_allowed);
	EXPECT_EQ(10, sel->m_top);
	EXPECT_TRUE(sel->m_distinct);
}

// ⭐⭐ LOCK IS A STATEMENT OF THE PACKAGE — it stands between selects, and holds the values its WHERE names.
TEST(QueryL4Parser, LockIsAStatementOfThePackage)
{
	const ibQueryPackage package = ParsePkg(
		ibT("SELECT Product INTO Goods FROM Document.SalesOrder.Goods WHERE Ref = &Order;")
		ibT("LOCK FROM AccumulationRegister.Stock WHERE Product IN (SELECT Product FROM Goods) AND Warehouse = &Warehouse;")
		ibT("SELECT Product, QuantityBalance FROM AccumulationRegister.Stock.Balance()"));
	ASSERT_EQ(3u, package.m_statements.size());

	const ibQueryAstStatement& statement = package.m_statements[1];
	ASSERT_TRUE(statement.IsLock());
	EXPECT_EQ(nullptr, statement.m_select);
	EXPECT_EQ(ibQueryLockModeAst::Exclusive, statement.m_lock->m_mode);
	ASSERT_NE(nullptr, statement.m_lock->m_select);
	ASSERT_EQ(2u, statement.m_lock->m_select->m_from.m_name.size());
	EXPECT_EQ(ibString(ibT("Stock")), statement.m_lock->m_select->m_from.m_name[1]);
	EXPECT_NE(nullptr, statement.m_lock->m_select->m_where);
	EXPECT_FALSE(package.m_statements[0].IsLock());
}

// SHARED, a virtual table and a join. A LOCK names nothing — held to the transaction's end, or while its query runs
// with none open — so there is no name and no UNLOCK (Max, 2026-12-17).
TEST(QueryL4Parser, LockSharedJoined)
{
	const ibQueryPackage package = ParsePkg(
		ibT("LOCK SHARED FROM InformationRegister.Prices.SliceLast(&Date) AS p ")
		ibT("INNER JOIN Document.SalesOrder.Goods AS g ON p.Product = g.Product ")
		ibT("WHERE g.Ref = &Order;")
		ibT("SELECT 1"));
	ASSERT_EQ(2u, package.m_statements.size());

	const std::shared_ptr<ibQueryAstLock>& lock = package.m_statements[0].m_lock;
	ASSERT_NE(nullptr, lock);
	EXPECT_EQ(ibQueryLockModeAst::Shared, lock->m_mode);
	ASSERT_NE(nullptr, lock->m_select);
	const ibQuerySelect& held = *lock->m_select;
	EXPECT_EQ(3u, held.m_from.m_name.size());
	EXPECT_EQ(1u, held.m_from.m_args.size());
	EXPECT_EQ(ibString(ibT("p")), held.m_from.m_alias);
	ASSERT_EQ(1u, held.m_joins.size());
	EXPECT_EQ(ibQueryJoinKindAst::Inner, held.m_joins[0].m_kind);
	EXPECT_NE(nullptr, held.m_joins[0].m_on);
	EXPECT_NE(nullptr, held.m_where);
	EXPECT_TRUE(held.m_projections.empty()) << "a LOCK holds tables; it selects nothing";
	// A name before FROM is no longer read: FROM stands right after LOCK [SHARED].
	EXPECT_THROW(ParsePkg(ibT("LOCK Held FROM Catalog.Products")), ibQueryRefusal);
	EXPECT_THROW(ParsePkg(ibT("LOCK SHARED Held FROM Catalog.Products")), ibQueryRefusal);
	EXPECT_THROW(ParsePkg(ibT("UNLOCK Held")), ibQueryRefusal) << "no UNLOCK: the transaction or the query lets go";
	// ONTO names a select's result; a lock has none.
	EXPECT_THROW(ParsePkg(ibT("LOCK FROM Catalog.Products ONTO Held")), ibQueryRefusal);
	// FROM stands before the tables, as a select's; ON is a join's (Max, 2026-11-26).
	EXPECT_THROW(ParsePkg(ibT("LOCK Catalog.Products")), ibQueryRefusal);
	EXPECT_THROW(ParsePkg(ibT("LOCK Held ON Catalog.Products")), ibQueryRefusal);
}

// A LOCK HOLDS TABLES OF THE BASE: rows a nested query makes or a table handed in are nobody's to keep out of.
TEST(QueryL4Parser, LockOverRowsThatAreNotTheBasesIsRefused)
{
	EXPECT_THROW(ParsePkg(ibT("LOCK FROM (SELECT Ref FROM Catalog.Products) AS x")), ibQueryRefusal);
	EXPECT_THROW(ParsePkg(ibT("LOCK FROM &Goods")), ibQueryRefusal);
	EXPECT_THROW(ParsePkg(ibT("LOCK FROM Catalog.Products AS c INNER JOIN &Goods AS g ON c.Ref = g.Product")), ibQueryRefusal);
}

// FOR UPDATE LEFT THE LANGUAGE: the words are read as names now, and the text after the query is refused.
TEST(QueryL4Parser, ForUpdateIsNotTheLanguage)
{
	EXPECT_THROW(Parse(ibT("SELECT Ref FROM Catalog.Products WHERE Code = \"1\" FOR UPDATE")), ibQueryRefusal);
}

TEST(QueryL4Parser, IntoNamesTheTempTable)
{
	auto sel = Parse(wxT("SELECT Ref, Price INTO Sales FROM Document.Orders"));
	ASSERT_NE(nullptr, sel);
	EXPECT_EQ(wxT("Sales"), sel->m_intoTemp);
	ASSERT_EQ(2u, sel->m_projections.size());
	ASSERT_EQ(2u, sel->m_from.m_name.size());
}

TEST(QueryL4Parser, IntoWithoutANameIsASyntaxError)
{
	EXPECT_THROW(Parse(wxT("SELECT Ref INTO FROM Document.Orders")), ibQueryRefusal);
}

TEST(QueryL4Parser, ATempTableIsABareNameAsASource)
{
	// The point of INTO: the NEXT statement selects from that name with no <Kind>. prefix,
	// because a temp table has no metaclass — it is what the previous statement left.
	auto sel = Parse(wxT("SELECT Ref FROM Sales"));
	ASSERT_NE(nullptr, sel);
	ASSERT_EQ(1u, sel->m_from.m_name.size());
	EXPECT_EQ(wxT("Sales"), sel->m_from.m_name[0]);
}

TEST(QueryL4Parser, SingleStatementIsAPackageOfOne)
{
	const ibQueryPackage pkg = ParsePkg(wxT("SELECT Ref FROM Catalog.Products"));
	ASSERT_EQ(1u, pkg.m_statements.size());
	EXPECT_NE(nullptr, pkg.SingleSelect());
	EXPECT_FALSE(pkg.m_statements[0].IsDrop());
}

TEST(QueryL4Parser, EmptyTextIsAnEmptyPackageNotAnError)
{
	// The constructor opens on nothing and builds from nothing — the same road as
	// building from something, just with a shorter start.
	const ibQueryPackage pkg = ParsePkg(wxEmptyString);
	EXPECT_TRUE(pkg.m_statements.empty());
	EXPECT_EQ(nullptr, pkg.SingleSelect());
}

TEST(QueryL4Parser, PackageKeepsStatementsInWrittenOrder)
{
	const ibQueryPackage pkg = ParsePkg(
		wxT("SELECT Ref INTO Sales FROM Document.Orders;")
		wxT("SELECT Ref FROM Sales;")
		wxT("DROP Sales"));

	ASSERT_EQ(3u, pkg.m_statements.size());
	EXPECT_EQ(wxT("Sales"), pkg.m_statements[0].m_select->m_intoTemp);
	EXPECT_EQ(wxT("Sales"), pkg.m_statements[1].m_select->m_from.m_name[0]);
	EXPECT_TRUE(pkg.m_statements[2].IsDrop());
	EXPECT_EQ(wxT("Sales"), pkg.m_statements[2].m_dropTemp);

	// A package of several is NOT a single query — the single-statement door says so
	// rather than silently swallowing everything after the first ';'.
	EXPECT_EQ(nullptr, pkg.SingleSelect());
}

TEST(QueryL4Parser, SingleQueryDoorRefusesAPackage)
{
	EXPECT_THROW(Parse(wxT("SELECT Ref FROM Catalog.Products; SELECT Ref FROM Catalog.Goods")),
		ibQueryRefusal);
}

TEST(QueryL4Parser, ATrailingSeparatorIsPunctuationNotAStatement)
{
	auto sel = Parse(wxT("SELECT Ref FROM Catalog.Products;"));
	EXPECT_NE(nullptr, sel);

	const ibQueryPackage pkg = ParsePkg(wxT("SELECT Ref FROM Catalog.Products;"));
	EXPECT_EQ(1u, pkg.m_statements.size());
}

TEST(QueryL4Parser, DropWithoutANameIsASyntaxError)
{
	EXPECT_THROW(ParsePkg(wxT("DROP")), ibQueryRefusal);
}

TEST(QueryL4Parser, AnExpressionParsesOnItsOwn)
{
	// The constructor's "arbitrary condition" cell: a hand-typed predicate is read by
	// THIS parser, never by a hand-rolled checker beside it.
	ibQueryParser parser;
	ibQueryAstExprPtr expr = parser.ParseExpression(wxT("Price >= 100 AND Code LIKE \"A%\""));
	ASSERT_NE(nullptr, expr);
	EXPECT_EQ(ibQueryAstExprKind::Logical, expr->m_kind);
	EXPECT_FALSE(expr->m_isOr);
}

TEST(QueryL4Parser, AnEmptyExpressionIsNullNotAnError)
{
	ibQueryParser parser;
	EXPECT_EQ(nullptr, parser.ParseExpression(wxEmptyString));
}

TEST(QueryL4Parser, ABrokenExpressionThrowsFromTheEngine)
{
	ibQueryParser parser;
	EXPECT_THROW(parser.ParseExpression(wxT("Price >= ")), ibQueryRefusal);
	EXPECT_THROW(parser.ParseExpression(wxT("Price 100")), ibQueryRefusal);
}

TEST(QueryRender, AllowedRoundTrips) {
	ExpectRoundTrip(wxT("SELECT ALLOWED Ref FROM Catalog.Products"));
	ExpectRoundTrip(wxT("SELECT ALLOWED TOP 5 DISTINCT Ref FROM Catalog.Products"));
}

TEST(QueryRender, LockRoundTrips) {
	ExpectPackageRoundTrip(ibT("LOCK FROM AccumulationRegister.Stock WHERE Product = &Product AND Warehouse = &Warehouse"));
	ExpectPackageRoundTrip(ibT("LOCK FROM Catalog.Products"));
	ExpectPackageRoundTrip(
		ibT("LOCK SHARED FROM InformationRegister.Prices.SliceLast(&Date) AS p ")
		ibT("INNER JOIN Document.SalesOrder.Goods AS g ON p.Product = g.Product ")
		ibT("WHERE g.Ref = &Order;")
		ibT("SELECT Product FROM InformationRegister.Prices.SliceLast(&Date)"));

	// …and what is written reads back as the same lock.
	const ibQueryPackage reparsed = ParsePkg(ibRenderQueryPackage(ParsePkg(
		ibT("LOCK SHARED FROM AccumulationRegister.Stock AS s, Catalog.Products AS c WHERE s.Product = c.Ref"))));
	ASSERT_EQ(1u, reparsed.m_statements.size());
	ASSERT_TRUE(reparsed.m_statements[0].IsLock());
	EXPECT_EQ(ibQueryLockModeAst::Shared, reparsed.m_statements[0].m_lock->m_mode);
	EXPECT_EQ(1u, reparsed.m_statements[0].m_lock->m_select->m_joins.size());
}

TEST(QueryRender, IntoRoundTrips) {
	ExpectRoundTrip(wxT("SELECT Ref, Price INTO Sales FROM Document.Orders WHERE Price > 0"));
}

// ';' SEPARATES the statements of a package and does NOT terminate the last one — a query must not
// grow a semicolon it was never written with. A trailing one typed by hand is still READ.
TEST(QueryRender, PackageStatementsAreSemicolonSeparated)
{
	const ibString one = ibRenderQueryPackage(ParsePkg(wxT("SELECT Ref FROM Catalog.Products")));
	EXPECT_EQ(wxNOT_FOUND, one.Find(wxT(';')));

	const ibString many = ibRenderQueryPackage(ParsePkg(
		wxT("SELECT Ref INTO Tmp FROM Catalog.Products; SELECT Ref FROM Tmp")));
	EXPECT_EQ(1u, many.Freq(wxT(';')));
	EXPECT_FALSE(many.EndsWith(wxT(";")));

	// A trailing ';' on the way IN is accepted and simply not written back out.
	const ibString trailing = ibRenderQueryPackage(ParsePkg(wxT("SELECT Ref FROM Catalog.Products;")));
	EXPECT_EQ(wxNOT_FOUND, trailing.Find(wxT(';')));

	ExpectPackageRoundTrip(wxT("SELECT Ref INTO Tmp FROM Catalog.Products; SELECT Ref FROM Tmp"));
}

TEST(QueryRender, PackageRoundTrips) {
	ExpectPackageRoundTrip(
		wxT("SELECT Ref, Price INTO Sales FROM Document.Orders;")
		wxT("SELECT Ref FROM Sales WHERE Price > 100 ORDER BY Ref ASC;")
		wxT("DROP Sales"));
}

TEST(QueryRender, RenderedPackageTextParsesBackAsThatPackage) {
	// The whole contract in one assertion: the constructor hands its text to the
	// ENGINE's parser, and the engine reads back exactly the statements it wrote.
	ibQueryPackage built;
	{
		ibQueryAstStatement into;
		into.m_select = Parse(wxT("SELECT Ref INTO Sales FROM Document.Orders"));
		built.m_statements.push_back(into);

		ibQueryAstStatement read;
		read.m_select = Parse(wxT("SELECT ALLOWED Ref FROM Sales"));
		built.m_statements.push_back(read);

		ibQueryAstStatement drop;
		drop.m_dropTemp = wxT("Sales");
		built.m_statements.push_back(drop);
	}

	const ibQueryPackage reparsed = ParsePkg(ibRenderQueryPackage(built));
	ASSERT_EQ(3u, reparsed.m_statements.size());
	EXPECT_EQ(wxT("Sales"), reparsed.m_statements[0].m_select->m_intoTemp);
	EXPECT_TRUE(reparsed.m_statements[1].m_select->m_allowed);
	EXPECT_EQ(wxT("Sales"), reparsed.m_statements[2].m_dropTemp);
}

// ===========================================================================
//  Regressions found by auditing the arc of 2026-08-06 — every one is a clause
//  an EXISTING pass did not know about, which is the silent kind.
// ===========================================================================

TEST(QueryL4Parser, IntoInsideANestedTableIsRefused)
{
	// A nested query is not a statement. INTO materialises a PACKAGE's temp table, so inside a
	// source it would be a silent no-op — and a silent no-op in something written deliberately is
	// worse than a refusal.
	EXPECT_THROW(Parse(wxT("SELECT Code FROM (SELECT Code INTO t FROM Catalog.Products) AS x")),
		ibQueryRefusal);
}

TEST(QueryL4Parser, ANestedTableWithoutThoseWordsStillParses)
{
	// The refusal above must be about the word, not about nested tables.
	auto sel = Parse(wxT("SELECT Code FROM (SELECT Code FROM Catalog.Products) AS x"));
	ASSERT_NE(nullptr, sel);
	EXPECT_NE(nullptr, sel->m_from.m_subquery);
}

// ===========================================================================
//  INDEX BY — the columns a materialised temp table is indexed by.
// ===========================================================================

TEST(QueryL4Parser, IndexByNamesTheColumns)
{
	auto sel = Parse(wxT("SELECT Ref, Code INTO Sales FROM Document.Orders INDEX BY Ref, Code"));
	ASSERT_NE(nullptr, sel);
	ASSERT_EQ(2u, sel->m_indexBy.size());
	EXPECT_EQ(wxT("Ref"),  sel->m_indexBy[0]->m_path.back());
	EXPECT_EQ(wxT("Code"), sel->m_indexBy[1]->m_path.back());
}

TEST(QueryL4Parser, IndexByWithoutIntoIsRefused)
{
	// An index over a table nobody is making could only describe something that does not exist —
	// a silent no-op, and the loudest kind of wrong in a query written for speed.
	EXPECT_THROW(Parse(wxT("SELECT Ref FROM Document.Orders INDEX BY Ref")), ibQueryRefusal);
}

TEST(QueryL4Parser, IndexByNeedsBy)
{
	EXPECT_THROW(Parse(wxT("SELECT Ref INTO Sales FROM Document.Orders INDEX Ref")), ibQueryRefusal);
}

TEST(QueryRender, IndexByRoundTrips) {
	ExpectRoundTrip(wxT("SELECT Ref, Code INTO Sales FROM Document.Orders INDEX BY Ref, Code"));
	ExpectRoundTrip(wxT("SELECT Ref INTO Sales FROM Document.Orders WHERE Code > 1 INDEX BY Ref"));
}

// ---------------------------------------------------------------------------
//  «IN HIERARCHY» — the same operator, told how far down to look
// ---------------------------------------------------------------------------
//
// The three words are the language's own (TOTALS BY unfolds a dimension by them), and this is their
// SECOND venue: a filter. What the parser has to get right is which of the three was written, and
// the one rule that separates this from a plain IN — the operands are values in hand before the read, a parameter or a
// VALUE(...), because a subtree is walked DOWN from them.

TEST(QueryL4Parser, InWithoutAWordIsElements)
{
	auto sel = Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Ref IN (&A, &B)"));
	ASSERT_NE(nullptr, sel->m_where);
	EXPECT_EQ(ibQueryAstExprKind::In, sel->m_where->m_kind);
	EXPECT_EQ(ibQueryDimUnfold::Elements, sel->m_where->m_unfold);
	EXPECT_EQ(2u, sel->m_where->m_list.size());
}

TEST(QueryL4Parser, InHierarchyCarriesTheWordAndOneParameter)
{
	auto sel = Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHY (&Roots)"));
	ASSERT_NE(nullptr, sel->m_where);
	EXPECT_EQ(ibQueryAstExprKind::In, sel->m_where->m_kind);
	EXPECT_EQ(ibQueryDimUnfold::Hierarchy, sel->m_where->m_unfold);
	ASSERT_EQ(1u, sel->m_where->m_list.size());
	EXPECT_EQ(ibQueryAstExprKind::Param, sel->m_where->m_list[0]->m_kind);
	EXPECT_EQ(wxT("Roots"), sel->m_where->m_list[0]->m_paramName);
	EXPECT_EQ(nullptr, sel->m_where->m_subquery);
}

TEST(QueryL4Parser, InHierarchyOnlyIsItsOwnWord)
{
	auto sel = Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHYONLY (&Roots)"));
	ASSERT_NE(nullptr, sel->m_where);
	EXPECT_EQ(ibQueryDimUnfold::HierarchyOnly, sel->m_where->m_unfold);
}

TEST(QueryL4Parser, NotInHierarchyKeepsBothTheNegationAndTheWord)
{
	auto sel = Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent NOT IN HIERARCHY (&Roots)"));
	ASSERT_NE(nullptr, sel->m_where);
	EXPECT_EQ(ibQueryAstExprKind::In, sel->m_where->m_kind);
	EXPECT_TRUE(sel->m_where->m_negated);
	EXPECT_EQ(ibQueryDimUnfold::Hierarchy, sel->m_where->m_unfold);
}

TEST(QueryL4Parser, InHierarchyTakesSeveralValuesInHand)
{
	auto sel = Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHY (&A, VALUE(Catalog.Products.Drinks))"));
	ASSERT_NE(nullptr, sel->m_where);
	EXPECT_EQ(ibQueryDimUnfold::Hierarchy, sel->m_where->m_unfold);
	ASSERT_EQ(2u, sel->m_where->m_list.size());
	EXPECT_EQ(ibQueryAstExprKind::Param, sel->m_where->m_list[0]->m_kind);
	EXPECT_EQ(ibQueryAstExprKind::Value, sel->m_where->m_list[1]->m_kind);
}

TEST(QueryL4Parser, InHierarchyRefusesWhatIsNotInHand)
{
	// A SUBQUERY is the interesting refusal: expanding a subtree means walking down FROM the values,
	// so they have to exist before the read starts — and a subquery does not until it runs. A field is refused for the
	// same reason.
	EXPECT_THROW(Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHY (SELECT Ref FROM Catalog.Products)")),
		ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHY (&A, Code)")),
		ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHY (1)")),
		ibQueryRefusal);

	// …and a plain IN is untouched by that rule: it still takes a list and a subquery.
	EXPECT_NO_THROW(Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN (SELECT Ref FROM Catalog.Products)")));
	EXPECT_NO_THROW(Parse(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN (1, 2)")));
}

TEST(QueryRender, InHierarchyRoundTrips) {
	// The word is part of the OPERATOR, so a query that had it comes back with it — a constructor
	// that dropped it would silently widen the filter to the whole chart.
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHY (&Roots)"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN HIERARCHYONLY (&Roots)"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Parent NOT IN HIERARCHY (&Roots)"));
	ExpectRoundTrip(wxT("SELECT Ref FROM Catalog.Products WHERE Parent IN (&A, &B)"));
}

// --- windows: `SUM(x) OVER Item`, `RANK(x DESC)`, `RECORDAUTONUMBER()` --------

TEST(QueryL4Parser, Window_NamesItsFieldsStraightAfterOver)
{
	auto sel = Parse(wxT("SELECT SUM(Amount) OVER Region, SUM(Amount) OVER (Region, Item), SUM(Amount) OVER OVERALL, SUM(Amount) FROM Document.Sales"));
	ASSERT_TRUE(sel != nullptr);
	ASSERT_EQ(sel->m_projections.size(), 4u);
	const auto over = [&sel](size_t at) { return sel->m_projections[at].m_expr->m_over; };
	ASSERT_TRUE(over(0) != nullptr && over(1) != nullptr && over(2) != nullptr);
	EXPECT_EQ(over(0)->m_partitionBy.size(), 1u);
	EXPECT_EQ(over(1)->m_partitionBy.size(), 2u);
	EXPECT_TRUE(over(2)->m_partitionBy.empty());   // everything: the denominator of a share
	EXPECT_TRUE(over(0)->m_orderBy.empty());
	EXPECT_TRUE(over(3) == nullptr);               // no OVER: an ordinary fold
}

TEST(QueryL4Parser, Window_AnOrderMakesAFigureARunningOne)
{
	auto sel = Parse(wxT("SELECT SUM(Amount) OVER (Region ORDER BY Period DESC) AS Running, COUNT(*) OVER (ORDER BY Period) FROM Document.Sales"));
	ASSERT_TRUE(sel != nullptr);
	const ibQueryAstExpr& call = *sel->m_projections[0].m_expr;
	ASSERT_TRUE(call.m_over != nullptr);
	EXPECT_EQ(call.m_over->m_partitionBy.size(), 1u);
	ASSERT_EQ(call.m_over->m_orderBy.size(), 1u);
	EXPECT_FALSE(call.m_over->m_orderBy[0].m_ascending);
	EXPECT_EQ(sel->m_projections[0].m_alias, wxT("Running"));
	EXPECT_TRUE(sel->m_projections[1].m_expr->m_over->m_partitionBy.empty());
}

// ⭐⭐ WHAT A PLACE IS MEASURED BY IS THE ARGUMENT — `RANK(Amount DESC)` (Max, 2026-08-27: *"can we do without OVER and ORDER BY
// altogether?"*) — and it is said there alone: one thought, one spelling.
TEST(QueryL4Parser, Window_APlaceIsMeasuredByItsArgument)
{
	auto sel = Parse(wxT("SELECT RANK(Amount DESC), RANK(Amount) OVER Region, RECORDAUTONUMBER(), RECORDAUTONUMBER(Period, Number) OVER Region FROM Document.Sales"));
	ASSERT_TRUE(sel != nullptr);
	const auto call = [&sel](size_t at) -> const ibQueryAstExpr& { return *sel->m_projections[at].m_expr; };
	EXPECT_EQ(call(0).m_func, ibQueryKeyword::Rank);
	ASSERT_EQ(call(0).m_over->m_orderBy.size(), 1u);
	EXPECT_FALSE(call(0).m_over->m_orderBy[0].m_ascending);
	EXPECT_EQ(call(1).m_over->m_partitionBy.size(), 1u);
	EXPECT_EQ(call(1).m_over->m_orderBy.size(), 1u);
	EXPECT_EQ(call(2).m_func, ibQueryKeyword::RecordAutoNumber);
	EXPECT_TRUE(call(2).m_over->m_orderBy.empty());   // by the order of the statement
	EXPECT_EQ(call(3).m_over->m_orderBy.size(), 2u);

	EXPECT_THROW(Parse(wxT("SELECT RANK() FROM Document.Sales")), ibQueryRefusal) << "first at nothing";
	EXPECT_THROW(Parse(wxT("SELECT RANK() OVER (Region ORDER BY Amount) FROM Document.Sales")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT RANK(Amount) OVER (ORDER BY Amount) FROM Document.Sales")), ibQueryRefusal);
}

// WHAT SOMEBODY ARRIVING FROM SQL WRITES is refused where it stands, in words that say how it is written here.
TEST(QueryL4Parser, Window_TheSqlSpellingIsToldHowToSayIt)
{
	const auto told = [](const wxChar* text) -> ibString {
		try { Parse(text); }
		catch (const ibQueryRefusal& refusal) { return refusal.GetErrorDescription(); }
		return ibString();
	};
	EXPECT_TRUE(told(wxT("SELECT SUM(Amount) OVER (PARTITION BY Region) FROM Document.Sales")).Contains(wxT("OVER Item")));
	EXPECT_TRUE(told(wxT("SELECT ROW_NUMBER() OVER (ORDER BY Amount) FROM Document.Sales")).Contains(wxT("RECORDAUTONUMBER")));
	EXPECT_FALSE(told(wxT("SELECT SUM(Amount) OVER (ORDER BY Period ROWS) FROM Document.Sales")).IsEmpty());
}

// --- a grouping by several sets ---------------------------------------------

TEST(QueryL4Parser, GroupingSets_EachNamesItsKeysOnce)
{
	auto sel = Parse(wxT("SELECT Region, Item, SUM(Amount) FROM Document.Sales GROUP BY GROUPING SETS ((Region, Item), (region), ()) ORDER BY Region"));
	ASSERT_TRUE(sel != nullptr);
	EXPECT_EQ(sel->m_groupBy.size(), 2u);
	ASSERT_EQ(sel->m_groupingSets.size(), 3u);
	EXPECT_EQ((std::vector<size_t>{ 0, 1 }), sel->m_groupingSets[0]);
	EXPECT_EQ((std::vector<size_t>{ 0 }), sel->m_groupingSets[1]);
	EXPECT_TRUE(sel->m_groupingSets[2].empty());
	EXPECT_EQ(sel->m_orderBy.size(), 1u);

	// A key taken away goes from every set, and the others answer to their new places.
	ibQueryEraseGroupKeys(*sel, [](const ibQueryAstExprPtr& key) { return key->m_path.back().IsSameAs(wxT("Region"), false); });
	ASSERT_EQ(sel->m_groupBy.size(), 1u);
	EXPECT_EQ((std::vector<size_t>{ 0 }), sel->m_groupingSets[0]);
	EXPECT_TRUE(sel->m_groupingSets[1].empty());

	// The words are read by their place: a field may be called either.
	auto plain = Parse(wxT("SELECT Grouping, Sets FROM Document.Sales GROUP BY Grouping, Sets"));
	EXPECT_EQ(plain->m_groupBy.size(), 2u);
	EXPECT_TRUE(plain->m_groupingSets.empty());
	EXPECT_THROW(Parse(wxT("SELECT Region FROM Document.Sales GROUP BY GROUPING SETS (Region, Item)")), ibQueryRefusal);
}

// ===========================================================================
//  A PACKAGE'S OWN LINKS between its named selections (2026-08-21)
// ===========================================================================

// ⭐ Max's shape, in his words: mark two statements as named selections and set the links between
// them — nothing else. So the link is not a statement and lives in no statement: it is the
// PACKAGE's, and the text spells it where a statement stands.
//
// ⭐⭐ AND IT IS SPELLED `LINK <name> JOIN <name> ON …` (Max, 2026-08-27). The first form was
// recognised by POSITION with no keyword at all — a bare top-level `JOIN A AND B ON …` — to avoid
// taking the word away from applications with an attribute called `Link`. At the START OF A
// STATEMENT no name can stand, so nothing was ever at stake; and the word pays for itself by
// letting the relation be written the way this language writes every relation, `AND` and all its
// second spelling gone.
TEST(QueryL4Parser, PackageLinkRelatesTwoNamedSelections)
{
	auto package = ibQueryParser().ParsePackage(
		wxT("SELECT Partner, Amount ONTO Sales FROM Document.Sales;")
		wxT("SELECT Partner, Paid ONTO Payments FROM Document.Payments;")
		wxT("LINK Sales JOIN Payments ON Sales.Partner = Payments.Partner"));

	// ⭐⭐ THREE STATEMENTS: the two selections and THE LINK, which takes its place in the sequence.
	//
	// This test used to assert two, and it was right when it was written (2026-08-21): a link was
	// the PACKAGE's and belonged to no statement. The form changed on 2026-09-04, and by decision
	// rather than by drift — Max: *"the idea of a package is the SEQUENCE"*, and *"a link processes
	// the named selections and itself returns how many rows it filtered out"*. Something that runs
	// where it stands and answers from its own position is a statement; the alternative left no way
	// to say whether a link runs before or after the DROP written under it.
	//
	// ⚠ ONE STATEMENT PER SECTION, NOT PER RELATION — see PackageLinkChainsOffOneHead, which pins
	// the other half: a chain says its head ONCE, so it stands in one place and reads back as one.
	// The statement carries the index of the section's first relation.
	ASSERT_EQ(package.m_statements.size(), 3u);
	ASSERT_EQ(package.m_links.size(), 1u);

	// …and the link is still the PACKAGE's: the statement only points at it.
	EXPECT_TRUE(package.m_statements[2].IsLink());
	EXPECT_EQ(package.m_statements[2].m_linkIndex, 0);

	// …and nothing was pushed into either query: both read exactly what they were written to read.
	EXPECT_TRUE(package.m_statements[0].m_select->m_joins.empty());
	EXPECT_TRUE(package.m_statements[1].m_select->m_joins.empty());

	const ibQueryPackageLink& link = package.m_links.front();
	EXPECT_EQ(link.m_left,  wxT("Sales"));
	EXPECT_EQ(link.m_right, wxT("Payments"));
	EXPECT_EQ(link.m_kind,  ibQueryJoinKindAst::Inner);
	ASSERT_NE(link.m_on, nullptr);

	// AND IT COMES BACK OUT THE WAY IT WENT IN — the same contract as everything else in this language.
	const ibString written = ibRenderQueryPackage(package);
	// The layout is the renderer's (the head once, a line per relation); what this test pins is that
	// the link is THERE and reads back as the same link.
	EXPECT_TRUE(written.Contains(wxT("LINK Sales"))) << written.ToStdString();
	EXPECT_TRUE(written.Contains(wxT("JOIN Payments"))) << written.ToStdString();
	const ibQueryPackage again = ibQueryParser().ParsePackage(written);
	ASSERT_EQ(again.m_links.size(), 1u);
	EXPECT_EQ(again.m_links.front().m_left,  wxT("Sales"));
	EXPECT_EQ(again.m_links.front().m_right, wxT("Payments"));
}

// THE KIND IS SPELLED AS IT IS INSIDE A QUERY, because it means the same thing: which side keeps
// its rows when the other has none.
TEST(QueryL4Parser, PackageLinkCarriesItsJoinKind)
{
	auto package = ibQueryParser().ParsePackage(
		wxT("SELECT Partner ONTO Sales FROM Document.Sales;")
		wxT("SELECT Partner ONTO Plan FROM Document.Plan;")
		wxT("LINK Sales LEFT JOIN Plan ON Sales.Partner = Plan.Partner"));
	ASSERT_EQ(package.m_links.size(), 1u);
	EXPECT_EQ(package.m_links.front().m_kind, ibQueryJoinKindAst::Left);

	// Rendered back with the same word, and read back as the same kind.
	const ibString written = ibRenderQueryPackage(package);
	EXPECT_TRUE(written.Contains(wxT("LEFT JOIN Plan"))) << written.ToStdString();
	EXPECT_EQ(ibQueryParser().ParsePackage(written).m_links.front().m_kind, ibQueryJoinKindAst::Left);
}

// ⭐⭐ A CHAIN — one head, several relations, which is what the word in front made writable: `LINK A
// LEFT JOIN B ON … JOIN C ON …` is the FROM tree of the package's final query, written by the
// author instead of assembled from a list of pairs.
//
// It is FLATTENED into pairs, and nothing is lost by that: the lowering builds the final FROM out of
// the pairs, placing each where a side of it is already present. The head is carried as the left of
// every link in the chain, so a later condition may name any selection already placed — here the
// third relates to the SECOND, and the package still joins as one.
TEST(QueryL4Parser, PackageLinkChainsOffOneHead)
{
	const ibString text =
		wxT("SELECT Item ONTO Sales FROM Document.Sales;")
		wxT("SELECT Item ONTO Plan FROM Document.Plan;")
		wxT("SELECT Item ONTO Stock FROM AccumulationRegister.Stock;")
		wxT("LINK Sales LEFT JOIN Plan ON Sales.Item = Plan.Item")
		wxT("           JOIN Stock ON Stock.Item = Plan.Item");

	auto package = ibQueryParser().ParsePackage(text);

	// ⭐⭐ FOUR STATEMENTS FOR TWO RELATIONS — three selections and ONE link. This is the half that
	// says a section is a statement rather than each relation being one: the chain says `LINK Sales`
	// ONCE, occupies one place in the sequence, and comes back out as one (the LINK-count assertion
	// below). Numbering per relation would make the count depend on how many JOINs a section happens
	// to carry — a number nobody reading the text can see.
	ASSERT_EQ(package.m_statements.size(), 4u);
	ASSERT_EQ(package.m_links.size(), 2u);

	EXPECT_TRUE(package.m_statements[3].IsLink());
	EXPECT_EQ(package.m_statements[3].m_linkIndex, 0);   // the section's FIRST relation

	EXPECT_EQ(package.m_links[0].m_left,  wxT("Sales"));
	EXPECT_EQ(package.m_links[0].m_right, wxT("Plan"));
	EXPECT_EQ(package.m_links[0].m_kind,  ibQueryJoinKindAst::Left);
	EXPECT_EQ(package.m_links[1].m_left,  wxT("Sales"));   // the HEAD, not the previous right
	EXPECT_EQ(package.m_links[1].m_right, wxT("Stock"));
	EXPECT_EQ(package.m_links[1].m_kind,  ibQueryJoinKindAst::Inner);

	// ONE SECTION COMES BACK OUT — a chain is written as a chain, not as two LINKs off the same name.
	const ibString written = ibRenderQueryPackage(package);
	EXPECT_TRUE(written.Contains(wxT("LINK Sales")))     << written.ToStdString();
	EXPECT_TRUE(written.Contains(wxT("LEFT JOIN Plan"))) << written.ToStdString();
	EXPECT_TRUE(written.Contains(wxT("JOIN Stock")))     << written.ToStdString();
	EXPECT_EQ(written.find(wxT("LINK ")), written.rfind(wxT("LINK "))) << written.ToStdString();
	const ibQueryPackage again = ibQueryParser().ParsePackage(written);
	ASSERT_EQ(again.m_links.size(), 2u);
	EXPECT_EQ(again.m_links[1].m_right, wxT("Stock"));
}

// A LINK NAMES TWO SELECTIONS AND SAYS HOW THEY MEET — all three parts are required in TEXT. A
// package that says two selections are related without saying how says nothing the parser can read.
TEST(QueryL4Parser, PackageLinkWithoutAConditionIsRefused)
{
	EXPECT_THROW(ibQueryParser().ParsePackage(
		wxT("SELECT Partner ONTO Sales FROM Document.Sales;")
		wxT("LINK Sales JOIN Payments")), ibQueryRefusal);
	EXPECT_THROW(ibQueryParser().ParsePackage(
		wxT("SELECT Partner ONTO Sales FROM Document.Sales;")
		wxT("LINK Sales ON Sales.Partner = Payments.Partner")), ibQueryRefusal);
}

// ⚠ AND THE FORM THIS ONE REPLACED IS REFUSED WHERE IT STANDS. A bare top-level JOIN was the first
// spelling of a package link (2026-08-21); read on today it would be a statement beginning with
// JOIN, and the complaint would be about a missing SELECT — true, and no help at all to whoever
// wrote the old form. The message says what to write instead.
TEST(QueryL4Parser, TheOldBarePackageJoinIsRefusedWithASentence)
{
	try {
		ibQueryParser().ParsePackage(
			wxT("SELECT Partner ONTO Sales FROM Document.Sales;")
			wxT("JOIN Sales AND Payments ON Sales.Partner = Payments.Partner"));
		FAIL() << "the old package-link form parsed";
	}
	catch (const ibQueryRefusal& err) {
		EXPECT_TRUE(err.GetErrorDescription().Contains(wxT("LINK")))
			<< err.GetErrorDescription().ToStdString();
	}
}

// ⭐⭐ `SPLIT` — WHERE THE LADDER OF LEVELS STOPS BEING ONE.
//
// The levels before it are common; each SPLIT opens a branch that folds the SAME rows its own way
// (Max, 2026-08-27: common totals by item, one grouping going off by characteristic and another by
// series, each with a selection of its own). The comma keeps its old meaning exactly, which is
// what lets every query written before this parse unchanged.
TEST(QueryL4Parser, TotalsSplitOpensBranches)
{
	auto sel = Parse(wxT("SELECT Item, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY Item "
	                     "SPLIT ByCharacteristic BY Characteristic "
	                     "SPLIT BySeries BY Series, Store"));
	// THE HIDDEN NODE keeps what was written before the first SPLIT — untouched, and the only thing
	// a report without SPLIT ever has.
	ASSERT_EQ(sel->m_totalsBy.size(), 1u);
	EXPECT_EQ(sel->m_totalsBy[0].Head()->m_expr->m_path[0], wxT("Item"));

	// …and each SPLIT is a VISIBLE node of its own, named where it is opened and carrying its own ladder.
	ASSERT_EQ(sel->m_totalsSplits.size(), 2u);
	EXPECT_EQ(sel->m_totalsSplits[0].m_name, wxT("ByCharacteristic"));
	ASSERT_EQ(sel->m_totalsSplits[0].m_levels.size(), 1u);
	EXPECT_EQ(sel->m_totalsSplits[0].m_levels[0].Head()->m_expr->m_path[0], wxT("Characteristic"));

	// A COMMA INSIDE A NODE IS STILL A COMMA — `Store` continues the ladder `Series` began rather
	// than opening a third node.
	EXPECT_EQ(sel->m_totalsSplits[1].m_name, wxT("BySeries"));
	ASSERT_EQ(sel->m_totalsSplits[1].m_levels.size(), 2u);
	EXPECT_EQ(sel->m_totalsSplits[1].m_levels[0].Head()->m_expr->m_path[0], wxT("Series"));
	EXPECT_EQ(sel->m_totalsSplits[1].m_levels[1].Head()->m_expr->m_path[0], wxT("Store"));
}

// A QUERY MAY OPEN ONE AT ONCE — nothing on the hidden node, every visible node hanging off the
// grand total.
TEST(QueryL4Parser, TotalsSplitWithNothingInCommon)
{
	auto sel = Parse(wxT("SELECT Item, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY SPLIT BY Item SPLIT BY Store"));
	EXPECT_TRUE(sel->m_totalsBy.empty());            // the hidden node carries nothing
	ASSERT_EQ(sel->m_totalsSplits.size(), 2u);
	EXPECT_EQ(sel->m_totalsSplits[0].m_levels.size(), 1u);
	EXPECT_EQ(sel->m_totalsSplits[1].m_levels.size(), 1u);
}

// …AND A NODE MAY HANG OFF THE GRAND TOTAL — `BY OVERALL SPLIT …`. The renderer writes it with no comma
// (a node is not the next item of a list), and the parser stopped at OVERALL unless a comma followed.
TEST(QueryL4Parser, OverallFollowedBySplitRoundTrips)
{
	auto sel = Parse(wxT("SELECT Item, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY OVERALL SPLIT ByItem BY Item"));
	ASSERT_TRUE(sel != nullptr);
	EXPECT_TRUE(sel->m_totalsOverall);
	EXPECT_TRUE(sel->m_totalsBy.empty());
	ASSERT_EQ(sel->m_totalsSplits.size(), 1u);
	EXPECT_EQ(sel->m_totalsSplits[0].m_name, wxT("ByItem"));
	ExpectRoundTrip(ibRenderQuery(*sel));
}

// ⭐ THE WORD SURVIVES THE ROUND TRIP — and this is the half that was forgotten when PERIODS went
// into the language: a cell that shows less than it edits loses the rest on the first edit.
TEST(QueryL4Parser, TotalsSplitRoundTrips)
{
	const ibString text = wxT("SELECT Item, Amount FROM Document.Sales "
	                          "TOTALS SUM(Amount) BY Item "
	                          "SPLIT ByCharacteristic BY Characteristic "
	                          "SPLIT BySeries BY Series");
	const ibString written = ibRenderQuery(*Parse(text));
	EXPECT_TRUE(written.Contains(wxT("SPLIT"))) << written.ToStdString();
	EXPECT_TRUE(written.Contains(wxT("SPLIT ByCharacteristic BY"))) << written.ToStdString();

	// …and read back the same, which is the property the constructor rests on: what it shows is
	// what it edits.
	auto again = Parse(written);
	ASSERT_EQ(again->m_totalsBy.size(), 1u);          // the hidden node
	ASSERT_EQ(again->m_totalsSplits.size(), 2u);      // …and the two visible ones
	EXPECT_EQ(again->m_totalsSplits[0].m_name, wxT("ByCharacteristic"));
	EXPECT_EQ(again->m_totalsSplits[1].m_name, wxT("BySeries"));
	EXPECT_EQ(ibRenderQuery(*again), written);   // a second trip changes nothing
}

// ⭐ A NODE MAY BE LEFT UNNAMED — `SPLIT BY …`, read by position. `BY` straight after the word is
// what says the name was left out, so the two forms need nothing but the next token to tell apart.
TEST(QueryL4Parser, TotalsSplitWithoutAName)
{
	auto sel = Parse(wxT("SELECT Item, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) BY Item SPLIT BY Characteristic"));
	ASSERT_EQ(sel->m_totalsSplits.size(), 1u);
	EXPECT_TRUE(sel->m_totalsSplits[0].m_name.IsEmpty());
	ASSERT_EQ(sel->m_totalsSplits[0].m_levels.size(), 1u);
	EXPECT_EQ(sel->m_totalsSplits[0].m_levels[0].Head()->m_expr->m_path[0], wxT("Characteristic"));

	// …and it round-trips as it was written, name absent and all.
	const ibString written = ibRenderQuery(*sel);
	EXPECT_TRUE(written.Contains(wxT("SPLIT BY"))) << written.ToStdString();
	EXPECT_EQ(ibRenderQuery(*Parse(written)), written);
}

// `SPLIT` NEEDS ITS `BY`. The word opens a node and the ladder follows it; without the keyword there
// is nothing to say where the name ended and the groupings began.
TEST(QueryL4Parser, TotalsSplitWithoutByIsRefused)
{
	EXPECT_THROW(Parse(wxT("SELECT Item FROM Document.Sales TOTALS SUM(Amount) BY Item SPLIT Characteristic")),
	             ibQueryRefusal);
}

// ============================================================================================
// ⭐⭐ `TOTALS SUM(x) OVER <level>` — the figure that belongs to ONE grouping (§27)
//
// This is our answer to "evaluate this expression in the context of a grouping": not a second
// language inside a string, but an ordinary aggregate whose AREA is named. It reads after the call
// and before the name, because it is part of what the figure IS rather than of what it is called.
// ============================================================================================

TEST(QueryL4Parser, TotalsAggregateOverALevel)
{
	auto sel = Parse(wxT("SELECT Item, Warehouse, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount), SUM(Amount) OVER Item AS InItem BY Item, Warehouse"));
	ASSERT_EQ(sel->m_totalsAggregates.size(), 2u);
	EXPECT_TRUE(sel->m_totalsAggregates[0].m_scope.IsEmpty());   // area from the ladder
	EXPECT_EQ(sel->m_totalsAggregates[1].m_scope, wxT("Item"));
	EXPECT_EQ(sel->m_totalsAggregates[1].m_alias, wxT("InItem"));
}

// A BRANCH QUALIFIES THE LEVEL, where two of them carry a level of the same name — the role a table
// name plays before a column. The branch alone is not an area: SPLIT does not narrow the rows.
TEST(QueryL4Parser, TotalsAggregateOverAQualifiedLevel)
{
	auto sel = Parse(wxT("SELECT Item, Amount FROM Document.Sales "
	                     "TOTALS SUM(Amount) OVER ByCharacteristic.Characteristic BY Item "
	                     "SPLIT ByCharacteristic BY Characteristic "
	                     "SPLIT BySeries BY Series"));
	ASSERT_EQ(sel->m_totalsAggregates.size(), 1u);
	EXPECT_EQ(sel->m_totalsAggregates[0].m_scope, wxT("ByCharacteristic.Characteristic"));
}

// …AND IT SURVIVES THE TEXT. The constructor edits what the render writes, so an area dropped on the
// way out would silently turn every such figure back into a ladder aggregate — a query that runs and
// answers a different question.
TEST(QueryL4Parser, TotalsAggregateOverRoundTrips)
{
	const ibString source = wxT("SELECT Item, Warehouse, Amount FROM Document.Sales "
	                            "TOTALS SUM(Amount), SUM(Amount) OVER Item AS InItem "
	                            "BY Item, Warehouse");
	const ibString written = ibRenderQuery(*Parse(source));
	EXPECT_TRUE(written.Contains(wxT("OVER Item"))) << written.ToStdString();

	auto again = Parse(written);
	ASSERT_EQ(again->m_totalsAggregates.size(), 2u);
	EXPECT_EQ(again->m_totalsAggregates[1].m_scope, wxT("Item"));
	EXPECT_EQ(again->m_totalsAggregates[1].m_alias, wxT("InItem"));
	EXPECT_EQ(ibRenderQuery(*again), written);   // a second trip changes nothing
}

// ⭐ A FIGURE MADE OF FIGURES — the arithmetic between the calls is the figure, read whole; the area written after the
// brackets round it is the whole figure's, and the name is the field it answers to. The constructor edits what the render
// writes, so all three survive the text.
TEST(QueryL4Parser, TotalsFigureMadeOfFigures)
{
	auto sel = Parse(wxT("SELECT Employee, Accrued, Deducted, Accrued - Deducted AS ToPay FROM Document.Payroll "
	                     "TOTALS SUM(Accrued), (SUM(Accrued) - SUM(Deducted)) OVER Employee AS ToPay BY Employee"));
	ASSERT_EQ(sel->m_totalsAggregates.size(), 2u);
	const ibQueryTotalAggregate& figure = sel->m_totalsAggregates[1];
	ASSERT_TRUE(figure.m_expr);
	EXPECT_EQ(figure.m_expr->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(figure.m_expr->m_arith, ibQueryArithOp::Sub);
	EXPECT_EQ(figure.m_expr->m_lhs->m_func, ibQueryKeyword::Sum);
	EXPECT_EQ(figure.m_expr->m_rhs->m_func, ibQueryKeyword::Sum);
	EXPECT_EQ(figure.m_scope, wxT("Employee"));
	EXPECT_EQ(figure.m_alias, wxT("ToPay"));

	const ibString written = ibRenderQuery(*sel);
	auto again = Parse(written);
	ASSERT_EQ(again->m_totalsAggregates.size(), 2u);
	EXPECT_EQ(again->m_totalsAggregates[1].m_expr->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(again->m_totalsAggregates[1].m_scope, wxT("Employee"));
	EXPECT_EQ(again->m_totalsAggregates[1].m_alias, wxT("ToPay"));
	EXPECT_EQ(ibRenderQuery(*again), written) << written.ToStdString();   // a second trip changes nothing
}

// ⭐⭐ OVER IS THE CALL'S IT STANDS AFTER, as a window's is in the selection: a share says the same in both. It was the whole figure's, and
// a share was 100 on every line (2027-01-01). Brackets give one area to every call in them that has none.
TEST(QueryL4Parser, TotalsShareOfALevel)
{
	const auto areas = [](const ibString& figure) {
		auto sel = Parse(wxT("SELECT Item, Amount, Qty FROM Document.Sales TOTALS ") + figure + wxT(" AS Figure BY Item"));
		const ibString written = ibRenderQuery(*sel);
		EXPECT_EQ(ibRenderQuery(*Parse(written)), written) << written;   // …through the text and back
		const ibQueryTotalAggregate& read = sel->m_totalsAggregates.front();
		ibString told = read.m_scope + wxT("|");
		ibQueryForEachCall(read.m_expr, [&told](const ibQueryAstExprPtr& call) { told += call->m_scope + wxT("|"); });
		return told;
	};
	EXPECT_EQ(areas(wxT("SUM(Amount) * 100 / SUM(Amount) OVER Item")), wxT("||Item|"));
	EXPECT_EQ(areas(wxT("SUM(Amount) * 100 / SUM(Amount) OVER OVERALL")), wxT("||OVERALL|"));
	EXPECT_EQ(areas(wxT("SUM(Amount) OVER Item / SUM(Qty)")), wxT("|Item||"));
	EXPECT_EQ(areas(wxT("SUM(Amount) / (SUM(Qty) + COUNT(*)) OVER (Item, Warehouse)")), wxT("||Item, Warehouse|Item, Warehouse|"));
	EXPECT_EQ(areas(wxT("(SUM(Amount) OVER OVERALL - SUM(Qty)) OVER Item")), wxT("|OVERALL|Item|"));
	EXPECT_EQ(areas(wxT("(SUM(Amount) - SUM(Qty)) OVER Item")), wxT("Item|||"));
	EXPECT_EQ(areas(wxT("SUM(Amount) OVER Item")), wxT("Item||"));
}

// …and a figure typed by itself, in a cell of the constructor, reads as it does in the query.
TEST(QueryL4Parser, TotalsFigureFromText)
{
	const ibQueryTotalAggregate share = ibQueryParser().ParseTotalsFigure(wxT("(SUM(Amount) * 100) / SUM(Amount) OVER Item"));
	EXPECT_TRUE(share.m_scope.IsEmpty());
	EXPECT_EQ(ibRenderQueryExpr(*share.m_expr), wxT("(SUM(Amount) * 100) / SUM(Amount) OVER Item"));
	EXPECT_EQ(ibQueryParser().ParseTotalsFigure(wxT("SUM(Amount) OVER Item")).m_scope, wxT("Item"));
	EXPECT_THROW(ibQueryParser().ParseTotalsFigure(wxT("SUM(Amount) AS Named")), ibQueryRefusal);
}

// …AND IT STANDS AFTER WHAT FOLDS. A figure that folds nothing is not a figure.
TEST(QueryL4Parser, TotalsFigureRefusals)
{
	EXPECT_THROW(Parse(wxT("SELECT Item, Amount, Qty FROM Document.Sales "
	                       "TOTALS SUM(Amount) * 2 OVER Item AS Price BY Item")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT Item, Amount FROM Document.Sales TOTALS Amount * 2 AS Twice BY Item")), ibQueryRefusal);
}

// ⚠ `OVER` HERE NAMES LEVELS, and a level has no order of rows: a window is computed in the SELECT, TOTALS after the ladder. Refused
// where it is written rather than lowered into something plausible.
TEST(QueryL4Parser, TotalsAggregateOverAPartitionIsRefused)
{
	EXPECT_THROW(Parse(wxT("SELECT Item, Amount FROM Document.Sales "
	                       "TOTALS SUM(Amount) OVER (Item ORDER BY Amount) BY Item")),
	             ibQueryRefusal);
}

// ===========================================================================
// CAST TO A PRIMITIVE — the type a temporary table's field is described by, written in the text.
// ===========================================================================

#include "core/description/typeDescription.h"

// The qualifiers ride in the text and come back as the type they say.
TEST(QueryL4Parser, CastToAPrimitiveReadsItsQualifiers)
{
	auto sel = Parse(wxT("SELECT CAST(T.Qty AS Number(15, 2)) AS Qty, CAST(T.Name AS String(50)) AS Name, "
	                     "CAST(T.Day AS Date(Date)) AS Day, CAST(T.Flag AS Boolean) AS Flag, "
	                     "CAST(T.Note AS String) AS Note INTO Goods FROM &Goods AS T"));
	ASSERT_EQ(sel->m_projections.size(), 5u);
	std::vector<ibTypeDescription> types(5);
	for (size_t i = 0; i < 5; ++i)
		ASSERT_TRUE(ibQueryCastType(*sel->m_projections[i].m_expr, types[i])) << i;

	EXPECT_TRUE(types[0].ContainType(ibValueTypes::TYPE_NUMBER));
	EXPECT_EQ(types[0].GetPrecision(), 15);
	EXPECT_EQ(types[0].GetScale(), 2);
	EXPECT_TRUE(types[1].ContainType(ibValueTypes::TYPE_STRING));
	EXPECT_EQ(types[1].GetLength(), 50);
	EXPECT_TRUE(types[2].ContainType(ibValueTypes::TYPE_DATE));
	EXPECT_EQ(types[2].GetDateFraction(), ibDateFractions_Date);
	EXPECT_TRUE(types[3].ContainType(ibValueTypes::TYPE_BOOLEAN));
	EXPECT_EQ(types[4].GetLength(), 0);   // no qualifier limits nothing
}

// A narrowing CAST is not a primitive one — the reading says so rather than guessing a type.
TEST(QueryL4Parser, CastToATableIsNotAPrimitive)
{
	auto sel = Parse(wxT("SELECT CAST(Recorder AS Document.Order) AS R FROM AccumulationRegister.Stock"));
	ibTypeDescription type;
	EXPECT_FALSE(ibQueryCastType(*sel->m_projections[0].m_expr, type));
}

TEST(QueryL4Parser, CastQualifiedWronglyIsRefused)
{
	EXPECT_THROW(Parse(wxT("SELECT CAST(Qty AS Number(40)) FROM Catalog.X")), ibQueryRefusal);        // too many digits
	EXPECT_THROW(Parse(wxT("SELECT CAST(Qty AS Number(5, 6)) FROM Catalog.X")), ibQueryRefusal);      // scale beyond them
	EXPECT_THROW(Parse(wxT("SELECT CAST(Qty AS String(Day)) FROM Catalog.X")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT CAST(Qty AS Date(Month)) FROM Catalog.X")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT CAST(Qty AS Boolean(1)) FROM Catalog.X")), ibQueryRefusal);
	EXPECT_THROW(Parse(wxT("SELECT CAST(Ref AS Document.Order(1)) FROM Catalog.X")), ibQueryRefusal);
}

TEST(QueryRender, CastToAPrimitiveRoundTrips) {
	ExpectRoundTrip(wxT("SELECT CAST(T.Qty AS Number(15, 2)) AS Qty, CAST(T.Name AS String(50)) AS Name, "
	                    "CAST(T.Day AS Date(Time)) AS Day, CAST(T.Flag AS Boolean) AS Flag INTO Goods FROM &Goods AS T"));
	ExpectRoundTrip(wxT("SELECT Code FROM Catalog.X WHERE CAST(Code AS Number(10)) > 5"));
}

// ⭐ THE WINDOW'S DIRECTION — a type made into a CAST, written, read back: the same type.
TEST(QueryRender, ATypeMadeIntoACastComesBackFromTheText)
{
	std::vector<ibTypeDescription> types;
	types.emplace_back(g_valueNumberCLSID, ibTypeDescription::ibTypeData(12, 3));
	types.emplace_back(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(25)));
	types.emplace_back(g_valueDateCLSID, ibTypeDescription::ibTypeData(ibDateFractions_Date));
	types.emplace_back(g_valueBooleanCLSID);
	for (const ibTypeDescription& type : types) {
		ibQueryParser parser;
		const ibQueryAstExprPtr cast = ibQueryMakeCast(parser.ParseExpression(wxT("T.Field")), type);
		ASSERT_NE(cast, nullptr);
		const ibString written = ibRenderQueryExpr(*cast);
		ibTypeDescription back;
		ASSERT_TRUE(ibQueryCastType(*parser.ParseExpression(written), back)) << written.ToStdString();
		EXPECT_TRUE(back.EqualType(type.GetFirstClsid(), type)) << written.ToStdString();
	}
	// A composite has no CAST to say it.
	EXPECT_EQ(ibQueryMakeCast(nullptr, ibTypeDescription(std::vector<ibClassId>{ g_valueNumberCLSID, g_valueStringCLSID })), nullptr);
}

// ⭐⭐ `<expr> ROLE <word> [n] AS <name>` — what a field is in a balance, said between the expression and its
// name, optional as AS is. Contextual: `ROLE` followed by none of the five words is a name, so a field
// called `Role` stays one. And the text makes the round trip whole — the words, and a period's number.
TEST(QueryL4Parser, RoleSaysWhatAFieldIsInABalance)
{
	auto sel = Parse(wxT("SELECT T.Day ROLE PERIOD 2 AS Day, T.Item ROLE DIMENSION AS Item, ")
	                 wxT("T.Start ROLE OPENING AS Start, T.Finish ROLE CLOSING, T.Receipt, T.Extra ROLE NONE AS Extra, ")
	                 wxT("T.Kind AS Role, T.Code Role FROM Catalog.X AS T"));
	ASSERT_EQ(sel->m_projections.size(), 8u);
	const auto& p = sel->m_projections;
	EXPECT_TRUE(p[0].m_roleSaid);  EXPECT_EQ(p[0].m_role, ibBalanceRole::Moment);    EXPECT_EQ(p[0].m_periodRank, 2);
	EXPECT_EQ(p[0].m_alias, wxT("Day"));
	EXPECT_EQ(p[1].m_role, ibBalanceRole::Dimension);
	EXPECT_EQ(p[2].m_role, ibBalanceRole::Opening);
	EXPECT_TRUE(p[3].m_roleSaid);  EXPECT_EQ(p[3].m_role, ibBalanceRole::Closing);   EXPECT_TRUE(p[3].m_alias.IsEmpty());
	EXPECT_FALSE(p[4].m_roleSaid);                                                    // unsaid: the source's
	EXPECT_TRUE(p[5].m_roleSaid);  EXPECT_EQ(p[5].m_role, ibBalanceRole::None);      // said NONE: taken away
	EXPECT_FALSE(p[6].m_roleSaid); EXPECT_EQ(p[6].m_alias, wxT("Role"));             // a field named Role
	EXPECT_FALSE(p[7].m_roleSaid); EXPECT_EQ(p[7].m_alias, wxT("Role"));             // …aliased without AS too

	// THE ROUND TRIP — written back and read again, every word and number where it was.
	const ibString written = ibRenderQuery(*sel);
	auto back = Parse(written);
	ASSERT_EQ(back->m_projections.size(), p.size()) << written.ToStdString();
	for (size_t i = 0; i < p.size(); ++i) {
		EXPECT_EQ(back->m_projections[i].m_roleSaid, p[i].m_roleSaid) << i << ": " << written.ToStdString();
		EXPECT_EQ(back->m_projections[i].m_role, p[i].m_role) << i;
		EXPECT_EQ(back->m_projections[i].m_periodRank, p[i].m_periodRank) << i;
		EXPECT_EQ(back->m_projections[i].m_alias, p[i].m_alias) << i;
	}

	// A period's number is a whole number from 1, below the band a source orders its own periods in.
	EXPECT_THROW(Parse(wxT("SELECT T.Day ROLE PERIOD 0 AS Day FROM Catalog.X AS T")), ibQueryRefusal);
}

// The word another dialect asks "who has none" by is refused where it stands, with what to write instead.
TEST(QueryL4Parser, ExistsIsRefusedWithTheWayOut)
{
	try {
		Parse(wxT("SELECT O.Ref FROM Document.Order AS O WHERE NOT EXISTS (SELECT T.Ref FROM Document.Sale AS T)"));
		FAIL() << "it was read";
	}
	catch (const ibQueryRefusal& refusal) {
		EXPECT_NE(std::string(refusal.what()).find("LEFT JOIN"), std::string::npos) << refusal.what();
	}
	EXPECT_NO_THROW(Parse(wxT("SELECT T.Exists FROM Catalog.X AS T WHERE T.Exists = TRUE")));   // a field of the name is a field
}

// A word of another dialect is refused with the one this language has for it: whoever writes by habit has it at hand (2027-01-01).
TEST(QueryL4Parser, AnotherDialectsWordIsToldWhatItIsCalledHere)
{
	const auto refused = [](const wxChar* text) {
		try { Parse(text); }
		catch (const ibQueryRefusal& refusal) { return ibString(refusal.GetErrorDescription()); }
		return ibString();
	};
	EXPECT_TRUE(refused(wxT("SELECT ROW_NUMBER() AS N FROM Catalog.X")).Contains(wxT("RECORDAUTONUMBER(Field)")));
	EXPECT_TRUE(refused(wxT("SELECT A, SUM(B) AS S FROM Catalog.X GROUP BY ROLLUP(A, C)")).Contains(wxT("GROUPING SETS")));
	EXPECT_TRUE(refused(wxT("SELECT A FROM Catalog.X LIMIT 5")).Contains(wxT("SELECT FIRST 10")));
	EXPECT_TRUE(refused(wxT("SELECT COALESCE(A, 0) AS A FROM Catalog.X")).Contains(wxT("ISNULL(Field, 0)")));
	// …and one nobody knows is not given advice about something else.
	EXPECT_FALSE(refused(wxT("SELECT SOMETHING(A) AS A FROM Catalog.X")).IsEmpty());
	EXPECT_FALSE(refused(wxT("SELECT SOMETHING(A) AS A FROM Catalog.X")).Contains(wxT("RECORDAUTONUMBER")));
}
