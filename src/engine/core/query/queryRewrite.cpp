////////////////////////////////////////////////////////////////////////////
//	L4 — optimizer rewrite pass: negation normalization + FROM-subquery
//	flattening (queryRewrite.h). Pure AST -> AST; runs on a deep clone.
////////////////////////////////////////////////////////////////////////////

#include "queryRewrite.h"
#include "queryParser.h"   // ibQueryParser — a text's parameters, read where they stand (ibQueryParameterTypesOfText)
#include "queryRefusal.h"  // ibQueryRefusal — a link the package cannot place
#include "queryRender.h"   // ibQueryOutputName - the one answer to "what is this column called"
#include "core/variant.h"   // ibVariant — a constant the rewrite writes itself
#include "core/core_exception.h"   // ibCoreException — a text that does not parse gives no types
#include "core/diagnostics/journal.h"   // ibJournalInfo — the rewrite says what it did

#include "core/localization/dictionary.h"   // _() — the refusals' words

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>

// DOES THIS EXPRESSION FOLD ROWS — is there an aggregate call anywhere inside it?
//
// ⭐ ONE QUESTION, TWO READERS, AND THEY MUST NOT DRIFT. The pass below asks it of a CONDITION, to
// decide whether it filters rows or groups; the lowering asks it of a PROJECTION, to decide whether
// a computed column is a group KEY (`ISNULL(Balance, 0)`) or something that exists only after the
// fold (`ISNULL(SUM(Qty), 0)`). Two decisions, but "what counts as an aggregate" is a single fact
// about the tree — and the note on ibQueryFlattenAnd is what happens when such a fact gets written
// out once per caller.
//
// ⚠ NOT INTO A NESTED SELECT: an aggregate in a subquery folds THAT query's rows, so it says
// nothing about this one. Both readers need that exception, and only one of them would have
// remembered to write it.
bool ibQueryMentionsAggregate(const ibQueryAstExprPtr& e)
{
	if (!e)
		return false;
	// ⭐⭐ …AND A WINDOWED CALL FOLDS NOTHING. `SUM(x)` collapses its rows into one; `SUM(x) OVER (…)`
	// returns a value on EVERY row and leaves the row count exactly as it was. Same word, opposite
	// answer to the only question this function asks — so the OVER is part of the test, not a detail
	// of the call. (A row's place — RANK, RECORDAUTONUMBER — is not an aggregate keyword and never reached
	// here; this is the half that looked like one.)
	if (e->m_kind == ibQueryAstExprKind::Func && ibIsAggregateKeyword(e->m_func) && !e->m_over)
		return true;
	if (e->m_subquery)
		return false;
	bool found = false;
	ibQueryForEachChild(*e, [&found](const ibQueryAstExprPtr& child) {
		if (!found && ibQueryMentionsAggregate(child)) found = true;
	});
	return found;
}

bool ibQueryFoldsRows(const ibQuerySelect& select)
{
	const std::function<bool(const ibQueryAstExprPtr&)> folds = [&folds](const ibQueryAstExprPtr& e) {
		if (!e || ibQueryMentionsAggregate(e))
			return e != nullptr;
		bool found = false;
		ibQueryForEachOperand(*e, [&](const ibQueryAstExprPtr& child) { found = found || folds(child); });
		if (e->m_over) {
			for (const ibQueryAstExprPtr& field : e->m_over->m_partitionBy) found = found || folds(field);
			for (const ibQueryOrderItem& item : e->m_over->m_orderBy)       found = found || folds(item.m_expr);
		}
		return found;
	};
	return ibQueryMentionsAggregate(select.m_having)
		|| std::any_of(select.m_projections.begin(), select.m_projections.end(), [&folds](const ibQueryProjection& p) { return folds(p.m_expr); });
}

namespace {

bool IsComputedAst(const ibQueryAstExpr& e);   // computed where it stands — below, with the pass that asks it too

} // namespace

// ⚠ IT IS NOT A QUESTION ABOUT THE TOP OF THE PROJECTION. `SUM(Price * Qty) / COUNT(*) * 1.2` is neither a bare
// column nor a call, and a collector that looked only at what a projection IS held the columns inside it to no rule
// at all — a free `Price` beside a folded `Qty` in one expression. An expression is a TREE; the rule reads it as one.
void ibQueryCollectFoldedAndFree(const ibQueryAstExprPtr& e, bool insideAggregate,
	std::vector<ibQueryAstExprPtr>& folded, std::vector<ibQueryAstExprPtr>& free,
	const std::vector<ibString>* groupedExprs)
{
	if (!e)
		return;
	if (e->m_kind == ibQueryAstExprKind::Column) {
		(insideAggregate ? folded : free).push_back(e);
		return;
	}
	// ⭐ A SUBTREE THAT IS ITSELF A GROUP KEY reads nothing free — the execution matches the two as TEXT (the GROUP BY
	// branch of the lowering's PopulateBuilder), so the walk does too. Refused here, it was the check against the
	// engine, and the constructor's "complete the grouping" would have added the raw date — a different query.
	if (!insideAggregate && groupedExprs != nullptr && IsComputedAst(*e)) {
		const ibString written = ibRenderQueryExpr(*e);
		for (const ibString& key : *groupedExprs)
			if (key.IsSameAs(written, false))
				return;
	}
	// A GROUP aggregate folds everything beneath it, however deep; a WINDOW aggregate keeps one answer per input row,
	// so its argument is free with respect to any ordinary GROUP BY beside it.
	const bool fold = insideAggregate
		|| (e->m_kind == ibQueryAstExprKind::Func && ibIsAggregateKeyword(e->m_func) && !e->m_over);

	ibQueryForEachOperand(*e, [&](const ibQueryAstExprPtr& child) {
		ibQueryCollectFoldedAndFree(child, fold, folded, free, groupedExprs);
	});
	// Window keys live beside the ordinary operand tree: the window runs over grouped rows, so a raw key cannot escape
	// grouping merely because it is written inside OVER (...).
	if (e->m_over) {
		for (const ibQueryAstExprPtr& partition : e->m_over->m_partitionBy)
			ibQueryCollectFoldedAndFree(partition, insideAggregate, folded, free, groupedExprs);
		for (const ibQueryOrderItem& order : e->m_over->m_orderBy)
			ibQueryCollectFoldedAndFree(order.m_expr, insideAggregate, folded, free, groupedExprs);
	}
}

ibQueryAstExprPtr ibQueryColumnCopy(const ibQueryAstExpr& column)
{
	ibQueryAstExprPtr copy = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
	copy->m_path = column.m_path;
	copy->m_line = column.m_line;
	copy->m_col  = column.m_col;
	return copy;
}

std::vector<ibQueryAstExprPtr> ibQueryAggregatedColumns(const ibQuerySelect& select)
{
	std::vector<ibQueryAstExprPtr> out;
	for (const ibQueryProjection& projection : select.m_projections) {
		std::vector<ibQueryAstExprPtr> folded, free;
		ibQueryCollectFoldedAndFree(projection.m_expr, false, folded, free);
		for (const ibQueryAstExprPtr& column : folded)
			if (column != nullptr && !column->m_path.empty())
				out.push_back(ibQueryColumnCopy(*column));
	}
	return out;
}

namespace {

ibQuerySelectPtr CloneSelect(const ibQuerySelect& s);

// Deep-clone an expression tree (the shallow struct copy shares children via
// shared_ptr — every child slot is re-cloned so the rewrite may mutate freely).
ibQueryAstExprPtr CloneExpr(const ibQueryAstExprPtr& e)
{
	if (!e) return nullptr;
	// The struct copy brings every scalar field AND a copy of each child POINTER — so the clone starts
	// out sharing the whole subtree. Replacing each child in place with its own clone is what makes it
	// a deep copy, and doing it through the one child walk is what keeps a field added tomorrow from
	// staying shared in silence.
	auto c = std::make_shared<ibQueryAstExpr>(*e);
	ibQueryForEachChild(*c, [](ibQueryAstExprPtr& child) { child = CloneExpr(child); });
	if (e->m_subquery)
		c->m_subquery = CloneSelect(*e->m_subquery);
	// …AND THE WINDOW, which is no child (the walk leaves it to whoever reads a window) and so stayed SHARED: a rule
	// moving a field named after `OVER` would have moved it in the caller's own tree.
	if (e->m_over) {
		c->m_over = std::make_shared<ibQueryAstWindow>(*e->m_over);
		for (ibQueryAstExprPtr& p : c->m_over->m_partitionBy)
			p = CloneExpr(p);
		for (ibQueryOrderItem& o : c->m_over->m_orderBy)
			o.m_expr = CloneExpr(o.m_expr);
	}
	return c;
}

void CloneSourceInPlace(ibQuerySource& src)
{
	if (src.m_subquery)
		src.m_subquery = CloneSelect(*src.m_subquery);
	for (ibQueryAstExprPtr& a : src.m_args)
		a = CloneExpr(a);
}

ibQuerySelectPtr CloneSelect(const ibQuerySelect& s)
{
	auto c = std::make_shared<ibQuerySelect>(s);
	for (ibQueryProjection& p : c->m_projections)
		p.m_expr = CloneExpr(p.m_expr);
	CloneSourceInPlace(c->m_from);
	for (ibQueryAstJoin& j : c->m_joins) {
		CloneSourceInPlace(j.m_source);
		j.m_on = CloneExpr(j.m_on);
	}
	c->m_where  = CloneExpr(c->m_where);
	c->m_filter = CloneExpr(c->m_filter);
	for (ibQueryAstExprPtr& g : c->m_groupBy)
		g = CloneExpr(g);
	c->m_having = CloneExpr(c->m_having);
	for (ibQueryAstExprPtr& index : c->m_indexBy)
		index = CloneExpr(index);
	for (ibQueryOrderItem& o : c->m_orderBy)
		o.m_expr = CloneExpr(o.m_expr);
	for (ibQueryTotalAggregate& t : c->m_totalsAggregates)
		t.m_expr = CloneExpr(t.m_expr);
	for (ibQueryTotalDim& d : c->m_totalsBy)
		for (ibQueryTotalField& f : d.m_fields)
			f.m_expr = CloneExpr(f.m_expr);
	for (std::shared_ptr<ibQuerySelect>& u : c->m_unions)
		u = CloneSelect(*u);
	return c;
}

//////////////////////////////////////////////////////////////////////
// Rule 1 — negation normalization
//////////////////////////////////////////////////////////////////////

ibQueryCompareOp InvertCompare(ibQueryCompareOp op)
{
	switch (op) {
	case ibQueryCompareOp::Eq: return ibQueryCompareOp::Ne;
	case ibQueryCompareOp::Ne: return ibQueryCompareOp::Eq;
	case ibQueryCompareOp::Lt: return ibQueryCompareOp::Ge;
	case ibQueryCompareOp::Ge: return ibQueryCompareOp::Lt;
	case ibQueryCompareOp::Le: return ibQueryCompareOp::Gt;
	case ibQueryCompareOp::Gt: return ibQueryCompareOp::Le;
	}
	return op;
}

// Push NOT down until absorbed. Returns the (possibly replaced) node; mutates the
// cloned tree in place. After this pass a WHERE coming out of the grammar carries
// no Not nodes at all — every form below absorbs it.
ibQueryAstExprPtr NormalizeNeg(const ibQueryAstExprPtr& e)
{
	if (!e) return nullptr;

	if (e->m_kind == ibQueryAstExprKind::Logical) {
		e->m_lhs = NormalizeNeg(e->m_lhs);
		e->m_rhs = NormalizeNeg(e->m_rhs);
		return e;
	}
	if (e->m_kind != ibQueryAstExprKind::Not)
		return e;

	const ibQueryAstExprPtr inner = e->m_lhs;
	switch (inner->m_kind) {
	case ibQueryAstExprKind::Not:                       // NOT NOT p -> p
		return NormalizeNeg(inner->m_lhs);

	case ibQueryAstExprKind::Logical: {                 // De Morgan, then recurse
		auto out = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		out->m_isOr = !inner->m_isOr;
		out->m_line = e->m_line; out->m_col = e->m_col;
		auto mkNot = [](const ibQueryAstExprPtr& c) {
			auto n = ibQueryAstExpr::Make(ibQueryAstExprKind::Not);
			n->m_lhs = c; n->m_line = c->m_line; n->m_col = c->m_col;
			return n;
		};
		out->m_lhs = NormalizeNeg(mkNot(inner->m_lhs));
		out->m_rhs = NormalizeNeg(mkNot(inner->m_rhs));
		return out;
	}

	case ibQueryAstExprKind::Compare:                   // NOT (a < b) -> a >= b
		inner->m_cmp = InvertCompare(inner->m_cmp);
		return inner;

	case ibQueryAstExprKind::Like:                      // toggle the node's own negation
	case ibQueryAstExprKind::In:
	case ibQueryAstExprKind::IsNull:
	case ibQueryAstExprKind::Between:
		inner->m_negated = !inner->m_negated;
		return inner;

	case ibQueryAstExprKind::Column: {                  // NOT col (truthy) -> col = FALSE
		// Exact under OES semantics: an attribute holds a typed empty, never SQL NULL,
		// so a boolean column is always TRUE or FALSE (mirrors the truthy form col = TRUE).
		auto cmp = ibQueryAstExpr::Make(ibQueryAstExprKind::Compare);
		cmp->m_cmp = ibQueryCompareOp::Eq;
		cmp->m_lhs = inner;
		cmp->m_rhs = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		cmp->m_rhs->m_literal = ibVariant(false);
		cmp->m_line = e->m_line; cmp->m_col = e->m_col;
		cmp->m_rhs->m_line = e->m_line; cmp->m_rhs->m_col = e->m_col;
		return cmp;
	}

	default:                                            // unknown inner — keep the Not,
		return e;                                       // the lowering reports it precisely
	}
}

// ⭐ A CASE STANDING AS A CONDITION IS COMPARED WITH TRUE. `WHERE CASE WHEN &C = value(…EmptyRef) THEN TRUE ELSE
// T.Company = &C END` is how an optional filter is written (#740), and a condition is read on every road as a comparison,
// a field operator or a Boolean field — a CASE was none of them ("unsupported WHERE expression"). `CASE … END = TRUE`
// is a computed comparison: one source computes it where it stands, a JOIN one level down (rule 3). Before the
// negation is pushed down, so a NOT over it inverts the comparison.
ibQueryAstExprPtr CaseComparedWithTrue(const ibQueryAstExprPtr& e)
{
	if (!e)
		return e;
	if (e->m_kind == ibQueryAstExprKind::Logical) {
		e->m_lhs = CaseComparedWithTrue(e->m_lhs);
		e->m_rhs = CaseComparedWithTrue(e->m_rhs);
		return e;
	}
	if (e->m_kind == ibQueryAstExprKind::Not) {
		e->m_lhs = CaseComparedWithTrue(e->m_lhs);
		return e;
	}
	if (e->m_kind != ibQueryAstExprKind::Case)
		return e;
	auto truth = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
	truth->m_literal = ibVariant(true);
	truth->m_line = e->m_line; truth->m_col = e->m_col;
	auto cmp = ibQueryAstExpr::Make(ibQueryAstExprKind::Compare);
	cmp->m_cmp = ibQueryCompareOp::Eq;
	cmp->m_lhs = e;
	cmp->m_rhs = truth;
	cmp->m_line = e->m_line; cmp->m_col = e->m_col;
	return cmp;
}

//////////////////////////////////////////////////////////////////////
// Rule 2 — FROM-subquery flattening
//////////////////////////////////////////////////////////////////////

// Visit every Column node of an expression tree. Does NOT descend into a nested
// SELECT (IN (subquery)) — that is its own name scope.
void WalkColumns(const ibQueryAstExprPtr& e, const std::function<void(ibQueryAstExpr&)>& fn)
{
	if (!e) return;
	// ⚠ A COLUMN ROOTED ON A CAST IS NOT THIS SOURCE'S COLUMN. `CAST(x AS T).A` walks the fields of
	// T, so its path names nothing the flattening could substitute an inner projection for — mapping
	// `A` onto an output name of the subquery would rewrite it into a column of the wrong table.
	// The cast's own argument IS this source's, so the walk descends into it instead.
	if (e->m_kind == ibQueryAstExprKind::Column && e->m_arg
	    && e->m_arg->m_kind == ibQueryAstExprKind::Cast) {
		WalkColumns(e->m_arg->m_arg, fn);
		return;
	}
	if (e->m_kind == ibQueryAstExprKind::Column) { fn(*e); return; }
	// ⭐ THROUGH THE ONE WALK (ibQueryForEachOperand). The children were spelled out here, and the list missed a
	// scalar call's arguments: `YEAR(T.Period)` over a flattened `(SELECT S.Period AS Period …) AS T` kept its
	// `T.Period` while T was spliced away — "'T.Period' is left over from a table this query does not read"
	// (2026-09-29). The operand walk also leaves out the WORDS a call holds as columns (`Day`, a type's name).
	ibQueryForEachOperand(*e, [&fn](const ibQueryAstExprPtr& child) { WalkColumns(child, fn); });
	// …and a window's fields, which no walk of children reaches.
	if (e->m_over) {
		for (const ibQueryAstExprPtr& p : e->m_over->m_partitionBy)
			WalkColumns(p, fn);
		for (const ibQueryOrderItem& o : e->m_over->m_orderBy)
			WalkColumns(o.m_expr, fn);
	}
}

// Visit every nested SELECT hanging off an expression tree (IN (subquery)).
void WalkInSubqueries(const ibQueryAstExprPtr& e, const std::function<void(ibQuerySelect&)>& fn)
{
	if (!e) return;
	if (e->m_subquery) fn(*e->m_subquery);
	ibQueryForEachChild(*e, [&fn](const ibQueryAstExprPtr& child) { WalkInSubqueries(child, fn); });   // the one walk — see WalkColumns
}

// …and off every expression of a select, whichever clause it stands in. The WHERE and the HAVING were asked by themselves, and
// `CASE WHEN Ref IN (SELECT …)` among the fields kept a select nobody had rewritten: a comparison of two walks in it was refused,
// and a `SELECT ALLOWED` was not handed to it (2026-12-31).
void WalkInSubqueries(ibQuerySelect& s, const std::function<void(ibQuerySelect&)>& fn)
{
	for (const ibQueryProjection& p : s.m_projections)
		WalkInSubqueries(p.m_expr, fn);
	for (const ibQueryAstJoin& j : s.m_joins)
		WalkInSubqueries(j.m_on, fn);
	WalkInSubqueries(s.m_where, fn);
	for (const ibQueryAstExprPtr& g : s.m_groupBy)
		WalkInSubqueries(g, fn);
	WalkInSubqueries(s.m_having, fn);
	for (const ibQueryOrderItem& o : s.m_orderBy)
		WalkInSubqueries(o.m_expr, fn);
}

struct NoCaseLess
{
	bool operator()(const ibString& a, const ibString& b) const { return a.CmpNoCase(b) < 0; }
};

// The inner SELECT is mergeable when it is a pure projection over its source:
// no aggregates / grouping / having, no DISTINCT (distinct over a projection is
// not distinct over the outer's), no JOIN / UNION / TOTALS, no ORDER BY (kept
// conservative — the old wrapped path still serves those).
// ⭐ WHY A NESTED SELECT STAYED NESTED. The flattening is the FIRST of the two roads out of a nested
// source (the second is declaring it to the server as a CTE — queryLowering ResolveFrom), so what it
// refuses decides what the next tier is even asked. Said where the refusal is made, with what it is
// about; in Release the whole line is `((void)0)` and this is the `return false` it always was.
#define FlattenDecline(fmt, ...) \
	do { ibJournalInfo(ibT("query.rewrite"), ibT("nested FROM not flattened: ") fmt, ##__VA_ARGS__); \
	     return false; } while (false)

bool InnerIsFlattenable(const ibQuerySelect& inner, const ibQuerySelect& outer)
{
	if (!inner.m_joins.empty())    FlattenDecline(ibT("the inner query has a JOIN"));
	if (!inner.m_unions.empty())   FlattenDecline(ibT("the inner query has a UNION"));
	if (inner.m_hasTotals)         FlattenDecline(ibT("the inner query has TOTALS"));
	if (inner.m_distinct)          FlattenDecline(ibT("the inner query is DISTINCT"));
	if (!inner.m_groupBy.empty())  FlattenDecline(ibT("the inner query has a GROUP BY"));
	if (inner.m_having)            FlattenDecline(ibT("the inner query has a HAVING"));
	// ⭐ A NESTED QUERY HAS NO ORDER, so an inner `ORDER BY` neither blocks the flattening nor
	// survives it (Max: "a nested query does not support order or totals — they are not there by
	// definition, and the constructor does not offer them either"). SQL agrees: nothing is promised
	// about the order of a derived table's rows. The one shape where it would decide WHICH rows
	// survive is TOP, and that is refused on the next line.
	//
	// This is what kept the whole read in RAM: an author's query carries an ORDER BY of its own, the
	// composition wrapped it as a nested source, and the wrapper then refused to collapse — so the
	// source stayed an ibSubqueryQueryable, which computes its rows in memory by construction, and no
	// totals push-down could ever fire above it.
	if (inner.m_top > 0)           FlattenDecline(ibT("the inner query has TOP, whose limit merging would lose"));
	// The statement words the inner may carry. Merging them away is the SILENT kind of wrong:
	// ALLOWED would become a refusal the author asked not to have, INTO would stop materialising
	// anything — and the query would still run. (An ALLOWED the outer says as well is the outer's,
	// handed down — PassAllowedDown — and merging keeps it.)
	if (inner.m_allowed && !outer.m_allowed) FlattenDecline(ibT("the inner query is SELECT ALLOWED"));
	if (!inner.m_intoTemp.IsEmpty()) FlattenDecline(ibT("the inner query has INTO"));
	if (inner.m_selectAll) return true;
	for (const ibQueryProjection& p : inner.m_projections) {
		if (p.m_star)  FlattenDecline(ibT("the inner query projects a qualified star"));
		if (!p.m_expr || p.m_expr->m_kind != ibQueryAstExprKind::Column)
			FlattenDecline(ibT("the inner query projects an expression, not a plain column"));
	}
	return true;
}

bool NamesASource(const ibQuerySelect& select, const ibString& segment);   // below, with the naming
bool MentionsTheValueAsked(const ibQueryAstExprPtr& e);                    // below, with what is asked of a value

// FROM (SELECT … FROM X WHERE p) AS s  +  outer clauses  ->  FROM X, outer names
// substituted to the inner paths, WHEREs AND-merged. Children are already rewritten
// (the caller recurses bottom-up), so a still-nested FROM here means the child was
// NOT flattenable — merging onto it is still valid (one level fewer).
void FlattenFrom(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	if (!s.m_from.m_subquery) return;
	if (!s.m_joins.empty() || !s.m_unions.empty()) return;   // conservative: single-source outer

	// Keep the inner select alive through the splice — `s.m_from = inner.m_from` below
	// destroys s.m_from.m_subquery, which owns it.
	const std::shared_ptr<ibQuerySelect> innerKeep = s.m_from.m_subquery;
	const ibQuerySelect& inner = *innerKeep;
	if (!InnerIsFlattenable(inner, s)) return;
	// An outer `Q.*` names the wrapper, which the merge takes away; it is written out once the sources are bound.
	for (const ibQueryProjection& p : s.m_projections)
		if (p.m_star) return;
	// A nested query that says a ROLE of a field keeps its wrapper: the wrapper publishes the role with the
	// field (StampBalanceRoles), and merged into the outer select the word would have no output to stand on.
	for (const ibQueryProjection& p : inner.m_projections)
		if (p.m_roleSaid) return;


	// ⭐ THE ROWS ARE THE NESTED QUERY'S, NOT ITS READER'S. A table of a register is cut by what is read of it (#848):
	// `(SELECT Item, Warehouse, QuantityBalance FROM …Stock.Balance())` is a row a warehouse, and merged into a reader
	// that names no warehouse it became a row an item — `COUNT(*)`, or `QuantityBalance < 0`, over it answered another
	// question. So such a source is merged only when all the nested query reads is read outside as well; else it stays
	// nested, declared to the server as it stands. Three names say a table is not a stored one of its own (a section of
	// an object among them: its rows are the same either way, and it only stays nested).
	const bool cutByWhatIsRead = inner.m_from.m_name.size() > 2 && !s.m_selectAll;
	if (cutByWhatIsRead && inner.m_selectAll) {
		ibJournalInfo(ibT("query.rewrite"), ibT("nested FROM not flattened: the inner query reads every field of '%s', the outer names its own"),
			inner.m_from.m_name.back());
		return;
	}

	// Output-name -> inner column path. Empty for SELECT * (pass-through names).
	std::map<ibString, std::vector<ibString>, NoCaseLess> aliasMap;
	if (!inner.m_selectAll) {
		for (const ibQueryProjection& p : inner.m_projections) {
			const ibString name = ibQueryOutputName(p);   // the file even says so at its include
			if (!name.empty() && p.m_expr) aliasMap[name] = p.m_expr->m_path;
		}
	}

	// A dot-walk behind an output name would turn an outer aggregate / TOTALS reference
	// into a dot-walk input. Single-source dot-walk aggregates exist, but the totals /
	// having paths still validate columns differently — stay conservative and keep the
	// wrapped subquery for those shapes.
	bool outerAggregate = !s.m_groupBy.empty() || s.m_hasTotals || !s.m_totalsAggregates.empty();
	for (const ibQueryProjection& p : s.m_projections)
		if (p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Func) outerAggregate = true;
	if (outerAggregate)
		for (const auto& kv : aliasMap)
			if (kv.second.size() > 1) return;

	// ⭐ A SORT BY AN OUTPUT OF THE OUTER STAYS AS IT IS WRITTEN: the output keeps its name through the merge, and what it stands
	// for is asked where the sort is read (ibQuerySortTarget). Taken for a field of the nested query, `SELECT N.A AS B,
	// N.B AS A … ORDER BY A` was sorted by the nested query's A. The rest are read of it, as every other clause is.
	std::vector<ibQueryAstExprPtr> sortFields;
	for (const ibQueryOrderItem& o : s.m_orderBy) {
		if (ibQueryFindOutput(s, o.m_expr) == nullptr)
			sortFields.push_back(o.m_expr);
		else if (o.m_expr->m_path.size() > 1 && NamesASource(inner, o.m_expr->m_path.front()))
			return;   // a walk on from an output named as the nested query's source is: merged, it would start at the source
	}

	// Scope check — a subquery exposes ONLY its projections. An outer reference that
	// names anything else must KEEP failing against the wrapped subquery, not silently
	// start resolving against the real table after the merge. Pre-scan; bail on a miss.
	const ibString outerAliasName = s.m_from.m_alias;
	if (!inner.m_selectAll) {
		bool outOfScope = false;
		std::set<ibString, NoCaseLess> read;   // the outputs the outer reads
		auto checkRef = [&aliasMap, &outerAliasName, &outOfScope, &read](ibQueryAstExpr& col) {
			const std::vector<ibString>& p = col.m_path;
			if (p.empty()) return;
			size_t head = 0;
			if (!outerAliasName.empty() && p.size() > 1 && p[0].CmpNoCase(outerAliasName) == 0)
				head = 1;
			if (!aliasMap.contains(p[head])) outOfScope = true;
			read.insert(p[head]);
		};
		for (ibQueryProjection& p : s.m_projections) WalkColumns(p.m_expr, checkRef);
		WalkColumns(s.m_where, checkRef);
		for (ibQueryAstExprPtr& g : s.m_groupBy)          WalkColumns(g, checkRef);
		WalkColumns(s.m_having, checkRef);
		for (const ibQueryAstExprPtr& field : sortFields) WalkColumns(field, checkRef);
		for (ibQueryTotalAggregate& t : s.m_totalsAggregates) WalkColumns(t.m_expr, checkRef);
		for (ibQueryTotalDim& d : s.m_totalsBy)
			for (ibQueryTotalField& f : d.m_fields)       WalkColumns(f.m_expr, checkRef);
		if (outOfScope) return;
		// …and a field the nested query's own WHERE names is read where the merge takes it: a condition passed down
		// from this very reader (PassConditionsDown) comes back up with it, and the table is still read by it.
		std::vector<std::vector<ibString>> filtered;
		WalkColumns(inner.m_where, [&filtered](ibQueryAstExpr& col) { filtered.push_back(col.m_path); });
		const auto filteredBy = [&filtered](const std::vector<ibString>& field) {
			return std::any_of(filtered.begin(), filtered.end(), [&field](const std::vector<ibString>& path) {
				return path.size() >= field.size() && std::equal(field.begin(), field.end(), path.begin(),
					[](const ibString& a, const ibString& b) { return a.CmpNoCase(b) == 0; });
			});
		};
		if (cutByWhatIsRead)
			for (const auto& output : aliasMap)
				if (!read.contains(output.first) && !filteredBy(output.second)) {
					ibJournalInfo(ibT("query.rewrite"), ibT("nested FROM not flattened: '%s' of '%s' is not read outside, and its rows are cut by it"),
						output.first, inner.m_from.m_name.back());
					return;
				}
	}

	// Where an outer column reference stands after the merge: the subquery's alias stripped off it, an output name
	// replaced with its inner path (the tail of a dot-walk rides along).
	const auto merged = [&aliasMap, &outerAliasName](std::vector<ibString> path) {
		if (!outerAliasName.empty() && path.size() > 1 && path[0].CmpNoCase(outerAliasName) == 0)
			path.erase(path.begin());
		if (const auto it = path.empty() ? aliasMap.end() : aliasMap.find(path[0]); it != aliasMap.end()) {
			std::vector<ibString> field = it->second;
			field.insert(field.end(), path.begin() + 1, path.end());
			path = std::move(field);
		}
		return path;
	};

	// …AND A SORT BY A FIELD MUST NOT BECOME ONE BY AN OUTPUT: a bare field of the nested query's own source, called as an
	// output of the outer that is another field, would be taken for that output. Such a query stays nested.
	const std::vector<ibQueryProjection>& outputs = s.m_selectAll ? inner.m_projections : s.m_projections;
	for (const ibQueryAstExprPtr& sorted : sortFields) {
		if (!sorted || sorted->m_kind != ibQueryAstExprKind::Column || sorted->m_arg)
			continue;
		const std::vector<ibString> field = merged(sorted->m_path);
		if (field.empty() || (field.size() > 1 && NamesASource(inner, field.front())))
			continue;
		for (const ibQueryProjection& p : outputs) {
			if (!ibQueryOutputName(p).IsSameAs(field.front(), false))
				continue;
			const bool column = p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Column && !p.m_expr->m_arg;
			const std::vector<ibString> output = !column ? std::vector<ibString>() : s.m_selectAll ? p.m_expr->m_path : merged(p.m_expr->m_path);
			if (output.size() != 1 || !output.front().IsSameAs(field.front(), false)) {
				ibJournalInfo(ibT("query.rewrite"), ibT("nested FROM not flattened: it is sorted by '%s', and an output is called so"), field.front());
				return;
			}
		}
	}

	// A bare-Column projection's output name must survive the substitution (SELECT pn
	// would otherwise be re-derived from the substituted path's leaf). Stamp it first.
	for (ibQueryProjection& p : s.m_projections)
		if (p.m_alias.empty())
			p.m_alias = ibQueryOutputName(p);   // its NATURAL name, written down before the path moves

	const auto subst = [&merged](ibQueryAstExpr& col) { col.m_path = merged(std::move(col.m_path)); };
	for (ibQueryProjection& p : s.m_projections) WalkColumns(p.m_expr, subst);
	WalkColumns(s.m_where, subst);
	for (ibQueryAstExprPtr& g : s.m_groupBy)        WalkColumns(g, subst);
	WalkColumns(s.m_having, subst);
	for (const ibQueryAstExprPtr& field : sortFields) WalkColumns(field, subst);
	for (ibQueryTotalAggregate& t : s.m_totalsAggregates) WalkColumns(t.m_expr, subst);
	for (ibQueryTotalDim& d : s.m_totalsBy)
		for (ibQueryTotalField& f : d.m_fields)      WalkColumns(f.m_expr, subst);

	// The inner's ORDER BY is simply gone with the wrapper, and that is correct: a nested query has
	// no order (see InnerIsFlattenable). The order a report shows is the OUTER one — the composition's
	// own sort setting — which is the only place it is stated.

	// Outer SELECT * over an explicit inner projection = exactly the subquery's output.
	if (s.m_selectAll && !inner.m_selectAll) {
		s.m_selectAll   = false;
		s.m_projections = inner.m_projections;
	}

	// Merge the filters: outer AND inner (inner is already normalized by the child pass).
	if (s.m_where && inner.m_where) {
		auto andNode = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		andNode->m_isOr = false;
		andNode->m_lhs  = s.m_where;
		andNode->m_rhs  = inner.m_where;
		andNode->m_line = s.m_where->m_line; andNode->m_col = s.m_where->m_col;
		s.m_where = andNode;
	}
	else if (inner.m_where) {
		s.m_where = inner.m_where;
	}

	// The splice. The inner FROM alias is kept — aliasMap paths may carry it as a
	// qualifier (SELECT i.Code AS c FROM Catalog.X AS i).
	s.m_from = inner.m_from;

	// Said on this side too: a nested source that COLLAPSED never reaches the declaration road below
	// it, so without this line its absence there reads as a refusal nobody made.
	ibJournalInfo(ibT("query.rewrite"), ibT("nested FROM flattened into the outer select"));
	if (asks.m_tell)
		asks.m_tell(ibString::Format(_("The nested query '%s' is read as one with the query around it"), outerAliasName));
}

#undef FlattenDecline   // the rule's own word — it ends with the rule

//////////////////////////////////////////////////////////////////////
// Rule 2b — the reader's conditions go down into a nested FROM
//////////////////////////////////////////////////////////////////////

// An expression that stands for a value whoever runs the query gives: a parameter, a constant, a member of the application.
bool IsKnownBeforeRows(const ibQueryAstExprPtr& e)
{
	return e && (e->m_kind == ibQueryAstExprKind::Param || e->m_kind == ibQueryAstExprKind::Literal
	             || e->m_kind == ibQueryAstExprKind::Value);
}

// What the rows one level down are read for (ReadRowsOneLevelDown).
bool NeedsTheRows(const ibQueryAstExprPtr& term);
bool ComputesWhereItCannot(const ibQuerySelect& s, const ibQueryAstExprPtr& term);

// ⭐⭐ A CONDITION OVER A NESTED QUERY'S OUTPUT IS THE SAME CONDITION OVER WHAT THE OUTPUT STANDS FOR
// (docs/private/query-builder.md § 4.2). A composition reads its author's query as `SELECT … FROM (<the author's>) AS
// AuthorQuery WHERE …`, and an author's query that joins, folds or is cut by what is read of it is not flattened
// (rule 2): the reader's filter stood over the finished rows, and a balance among its sources was computed for every
// warehouse before one was picked. Stated inside, the nested query's own rules place it — a term over a figure becomes
// its HAVING (SortConditionsByFold), one over a table's field is handed to that table by the lowering, a register's
// balance computing by it; never to a table on the side a join pads, where it stays a WHERE after the join.
//
// Dealt AND-term by AND-term, BEFORE the nested query is rewritten — so its rules meet the term as if it had been
// written there, and a flattening that follows merges it back unchanged. A term goes down only where the answer is
// the same:
//   * the nested query is the reader's FROM or an INNER join of it, and no RIGHT or FULL join of the reader pads it:
//     an inner or a left join keeps every row the FROM gives up to the WHERE, so a test of it alone may be made first.
//     Beside other tables a name goes down only qualified — a bare one may be theirs, which the language refuses or
//     resolves in its own words;
//   * the nested query has no TOP and no window, which decide the rows before any filter; it names its outputs (no
//     `*`). A UNION takes the term into every branch, said over the field each holds at that place;
//   * the term reads no nested select (a scope of its own) and folds nothing of the reader's;
//   * every field it names is an output of the nested query, and a walk goes on from an output only where that
//     output is a field — in a UNION, where every branch's field has what the walk names (ibAsks::m_resolves);
//   * a LIKE is taken by a field of the one select alone: it is refused where there is no string, and what a computed
//     output or another branch's field holds is not known here;
//   * a constant output (`"Sales" AS Kind`, a UNION's `NULL`) takes a comparison with a value alone, and only while both
//     are given: every other test reads a field, and a NULL compared by itself answers as no row would;
//   * what was lifted off the statement's own rows stays off them;
//   * a figure a question is put to (`CAST(SUM(Qty) AS Number(15, 2)) AS Total`) keeps the term outside: no HAVING computes it,
//     and the refusal told its author to filter outside, where the term was;
//   * a branch that folds whole, with no GROUP BY (`SELECT "Sales" AS Kind, SUM(Qty) AS Total`), gives its one row
//     however few it reads: it takes a test of a figure, which is one on that row, and nothing else.
//
// ⭐ AND WHAT A JOIN SAYS IS EQUAL CARRIES A TEST ACROSS IT. `FROM Goods AS G LEFT JOIN (…) AS T ON T.Item = G.Ref WHERE
// G.Ref IN HIERARCHY (&Group)`: a row of T whose Item the test fails meets only rows of G the WHERE drops, so T takes a
// COPY, said over its own output, and the term stays where it was written — as the lowering does it for a virtual table
// (ResolveSource). By the ON that brings the nested query, and by an INNER join's that names it. Any test of the equated
// fields by values, over an output that is a field; a walk on from one (`G.Ref.Kind`) only where the nested query has
// that field too (ibAsks::m_resolves).
//
// …AND UNDER A LEFT JOIN a term over the nested query's own fields goes in as a copy as well, where no empty row passes
// it — `=`, `IN (…)`, `IN HIERARCHY` with values that are not empty (ibAsks::m_hasValue): the row the join pads is
// dropped by the WHERE whether the nested query was narrowed or not.
void PassConditionsDown(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	if (!s.m_where)
		return;
	for (const ibQueryAstJoin& join : s.m_joins)
		if (join.m_kind == ibQueryJoinKindAst::Right || join.m_kind == ibQueryJoinKindAst::Full)
			return;
	const bool beside = !s.m_joins.empty();
	const std::function<bool(const ibQueryAstExprPtr&)> windowed = [&windowed](const ibQueryAstExprPtr& e) {
		if (!e)
			return false;
		if (e->m_over)
			return true;
		bool found = false;
		ibQueryForEachChild(*e, [&](const ibQueryAstExprPtr& child) { found = found || windowed(child); });
		return found;
	};

	// `padded` — a LEFT join brings the source: its own terms test the rows the join pads too, and stay after it.
	const auto passInto = [&](ibQuerySource& source, bool padded) {
		ibQuerySelect& inner = *source.m_subquery;
		if (!s.m_where || inner.m_top > 0 || inner.m_selectAll || !inner.m_intoTemp.IsEmpty())
			return;
		const auto equal = ibQueryEquatedFields(s, source);
		// Each branch — the select and its UNION's — with what its outputs stand for: by place, as a union lines them
		// up, under the first branch's names.
		std::vector<ibQuerySelect*> branches{ &inner };
		for (const std::shared_ptr<ibQuerySelect>& branch : inner.m_unions)
			branches.push_back(branch.get());
		std::vector<std::map<ibString, ibQueryAstExprPtr, NoCaseLess>> outputs(branches.size());
		std::vector<bool> foldsWhole(branches.size());
		for (size_t b = 0; b < branches.size(); ++b) {
			const ibQuerySelect& branch = *branches[b];
			if (branch.m_top > 0 || branch.m_selectAll || branch.m_projections.size() != inner.m_projections.size())
				return;
			foldsWhole[b] = branch.m_groupBy.empty() && (ibQueryMentionsAggregate(branch.m_having)
				|| std::any_of(branch.m_projections.begin(), branch.m_projections.end(),
					[](const ibQueryProjection& p) { return ibQueryMentionsAggregate(p.m_expr); }));
			for (size_t k = 0; k < branch.m_projections.size(); ++k) {
				const ibQueryProjection& p = branch.m_projections[k];
				if (p.m_star || !p.m_expr || windowed(p.m_expr))
					return;
				const ibString name = ibQueryOutputName(inner.m_projections[k]);
				if (!name.empty())
					outputs[b][name] = p.m_expr;
			}
		}

		// The output of branch `b` a column of the reader names, or null: qualified by the source's name or, alone, bare.
		const ibString reader = source.m_alias;
		const auto outputOf = [&](const ibQueryAstExpr& col, size_t& head, size_t b) -> ibQueryAstExprPtr {
			const std::vector<ibString>& path = col.m_path;
			if (path.empty())
				return nullptr;
			head = (!reader.empty() && path.size() > 1 && path[0].CmpNoCase(reader) == 0) ? 1 : 0;
			if (beside && head == 0)
				return nullptr;
			const auto it = outputs[b].find(path[head]);
			if (it == outputs[b].end())
				return nullptr;
			const bool walksOn = path.size() > head + 1;
			const bool field = it->second->m_kind == ibQueryAstExprKind::Column && !it->second->m_arg;
			return walksOn && !field ? nullptr : it->second;
		};
		// The term said over what branch `b`'s outputs stand for: a field's path for a field, the expression otherwise.
		const auto restate = [&](const ibQueryAstExprPtr& term, size_t b) {
			WalkColumns(term, [&](ibQueryAstExpr& col) {
				size_t head = 0;
				const ibQueryAstExprPtr output = outputOf(col, head, b);
				if (output->m_kind == ibQueryAstExprKind::Column && !output->m_arg) {
					std::vector<ibString> path = output->m_path;
					path.insert(path.end(), col.m_path.begin() + static_cast<std::ptrdiff_t>(head) + 1, col.m_path.end());
					col.m_path = std::move(path);
					return;
				}
				const unsigned int line = col.m_line, at = col.m_col;
				col = *CloneExpr(output);
				col.m_line = line;
				col.m_col  = at;
			});
		};
		// Every branch knows the names the term comes to there: the application says so.
		const auto resolves = [&](const ibQueryAstExprPtr& term) {
			for (size_t b = 0; b < branches.size(); ++b) {
				const ibQuerySelectPtr tried = CloneSelect(*branches[b]);
				tried->m_unions.clear();
				tried->m_where = CloneExpr(term);
				restate(tried->m_where, b);
				if (!asks.m_resolves || !asks.m_resolves(*tried))
					return false;
			}
			return true;
		};
		// A constant output of branch `b` stands in the term compared with a value, both of them given, or not at all.
		const auto given = [&asks](const ibQueryAstExprPtr& e) { return IsKnownBeforeRows(e) && asks.m_hasValue && asks.m_hasValue(*e); };
		const std::function<bool(const ibQueryAstExprPtr&, size_t)> constantsCompared = [&](const ibQueryAstExprPtr& e, size_t b) {
			if (!e)
				return true;
			const auto constant = [&](const ibQueryAstExprPtr& side) -> ibQueryAstExprPtr {
				size_t head = 0;
				const ibQueryAstExprPtr output = side && side->m_kind == ibQueryAstExprKind::Column && !side->m_arg ? outputOf(*side, head, b) : nullptr;
				return IsKnownBeforeRows(output) ? output : nullptr;
			};
			if (constant(e))
				return false;
			if (e->m_kind == ibQueryAstExprKind::Compare) {
				const ibQueryAstExprPtr left = constant(e->m_lhs), right = constant(e->m_rhs);
				if (left || right)
					return given(left ? left : e->m_lhs) && given(right ? right : e->m_rhs);
			}
			bool compared = true;
			ibQueryForEachChild(*e, [&](const ibQueryAstExprPtr& child) { compared = compared && constantsCompared(child, b); });
			return compared;
		};
		const std::function<bool(const ibQueryAstExprPtr&)> readsText = [&readsText](const ibQueryAstExprPtr& e) {
			if (!e)
				return false;
			bool reads = e->m_kind == ibQueryAstExprKind::Like;
			ibQueryForEachChild(*e, [&](const ibQueryAstExprPtr& child) { reads = reads || readsText(child); });
			return reads;
		};
		const auto movable = [&](const ibQueryAstExprPtr& term) {
			if (!term || ibQueryMentionsAggregate(term))
				return false;
			bool nested = false, named = false, foreign = false, walks = false, computed = false, asked = false;
			std::vector<bool> figure(branches.size());
			WalkInSubqueries(term, [&nested](ibQuerySelect&) { nested = true; });
			WalkColumns(term, [&](ibQueryAstExpr& col) {
				bool everyBranch = true;
				for (size_t b = 0; b < branches.size(); ++b) {
					size_t head = 0;
					const ibQueryAstExprPtr output = outputOf(col, head, b);
					everyBranch = everyBranch && output != nullptr;
					figure[b]   = figure[b] || ibQueryMentionsAggregate(output);
					walks       = walks || col.m_path.size() > head + 1;
					computed    = computed || (output && output->m_kind != ibQueryAstExprKind::Column);
					asked       = asked || (ibQueryMentionsAggregate(output) && MentionsTheValueAsked(output));
				}
				(everyBranch ? named : foreign) = true;
			});
			if (nested || !named || foreign || asked)
				return false;
			for (size_t b = 0; b < branches.size(); ++b)
				if ((foldsWhole[b] && !figure[b]) || !constantsCompared(term, b))
					return false;
			if ((branches.size() > 1 || computed) && readsText(term))
				return false;
			// ⭐ WHAT WAS LIFTED OFF THE STATEMENT'S OWN ROWS STAYS OFF THEM (ReadRowsOneLevelDown). Passed down again, it was lifted
			// again, a level more at every rewriting: a description of 36 rows went round until the stack ran out, 14 seconds
			// (2027-01-01).
			if (source.m_ownRows) {
				const ibQueryAstExprPtr said = CloneExpr(term);
				restate(said, 0);
				if (NeedsTheRows(said) || ComputesWhereItCannot(inner, said))
					return false;
			}
			return !walks || branches.size() == 1 || resolves(term);
		};

		// A test of fields by values — it answers the same over any field that holds the value.
		const auto operand = [](const ibQueryAstExprPtr& e) {
			return IsKnownBeforeRows(e) || (e && e->m_kind == ibQueryAstExprKind::Column && !e->m_arg);
		};
		const std::function<bool(const ibQueryAstExprPtr&)> testsFields = [&](const ibQueryAstExprPtr& e) {
			if (!e)
				return false;
			switch (e->m_kind) {
			case ibQueryAstExprKind::Logical: return testsFields(e->m_lhs) && testsFields(e->m_rhs);
			case ibQueryAstExprKind::Not:     return testsFields(e->m_lhs);
			case ibQueryAstExprKind::Compare:
			case ibQueryAstExprKind::Like:    return operand(e->m_lhs) && operand(e->m_rhs);
			case ibQueryAstExprKind::Between: return operand(e->m_lhs) && operand(e->m_low) && operand(e->m_high);
			case ibQueryAstExprKind::In:
			case ibQueryAstExprKind::IsNull:
			case ibQueryAstExprKind::Refs:    return operand(e->m_lhs);
			default:                          return false;
			}
		};
		// The term said over this source by what an ON equates, or null where it is not such a term.
		const auto throughOn = [&](const ibQueryAstExprPtr& term) -> ibQueryAstExprPtr {
			if (!testsFields(term))
				return nullptr;
			const ibQueryAstExprPtr said = CloneExpr(term);
			bool equated = true, walks = false;
			WalkColumns(said, [&](ibQueryAstExpr& col) {
				const auto same = std::find_if(equal.begin(), equal.end(), [&col](const auto& pair) {
					return col.m_path.size() >= 2 && col.m_path[0].CmpNoCase(pair.first[0]) == 0
					    && col.m_path[1].CmpNoCase(pair.first[1]) == 0;
				});
				if (same == equal.end()) {
					equated = false;
					return;
				}
				col.m_path[0] = reader;
				col.m_path[1] = same->second;
				walks = walks || col.m_path.size() > 2;
				for (size_t b = 0; b < branches.size(); ++b) {
					size_t head = 0;
					const ibQueryAstExprPtr output = outputOf(col, head, b);
					equated = equated && output && output->m_kind == ibQueryAstExprKind::Column && !output->m_arg;
				}
			});
			if (!equated || !movable(said) || (walks && branches.size() == 1 && !resolves(said)))
				return nullptr;   // over a UNION a walk is asked of every branch already
			return said;
		};

		std::vector<ibQueryAstExprPtr> terms, down, kept, copies;
		ibQueryFlattenAnd(s.m_where, terms);
		for (const ibQueryAstExprPtr& term : terms)
			(!padded && movable(term) ? down : kept).push_back(term);
		for (const ibQueryAstExprPtr& term : kept) {
			if (padded && movable(term) && ibQueryRejectsEmpty(term, asks))
				copies.push_back(term);
			else if (const ibQueryAstExprPtr said = equal.empty() ? nullptr : throughOn(term))
				copies.push_back(said);
		}
		if (down.empty() && copies.empty())
			return;
		if (asks.m_tell) {   // before the terms are said over the branch's own fields
			std::vector<ibQueryAstExprPtr> passed = down;
			passed.insert(passed.end(), copies.begin(), copies.end());
			asks.m_tell(ibString::Format(_("The filter by %s goes into the nested query '%s'"), ibQueryFieldsOf(passed, s), ibQuerySourceName(source)));
		}
		// All of it going into one branch, the condition goes as it was written, its shape and all; else a copy a
		// branch, its terms ANDed.
		const bool whole = kept.empty() && branches.size() == 1;
		for (size_t b = 0; b < branches.size(); ++b) {
			std::vector<ibQueryAstExprPtr> mine;
			for (const ibQueryAstExprPtr& term : down) {
				const ibQueryAstExprPtr said = branches.size() == 1 ? term : CloneExpr(term);
				restate(said, b);
				mine.push_back(said);
			}
			ibQuerySelect& branch = *branches[b];
			// …and a copy the branch does not say already: it stays in the WHERE, and a query rewritten again meets it there.
			std::vector<ibQueryAstExprPtr> stands;
			if (!copies.empty())
				ibQueryFlattenAnd(branch.m_where, stands);
			for (const ibQueryAstExprPtr& copy : copies) {
				const ibQueryAstExprPtr said = CloneExpr(copy);
				restate(said, b);
				const ibString text = ibRenderQueryExpr(*said);
				if (std::none_of(stands.begin(), stands.end(), [&text](const ibQueryAstExprPtr& e) { return e && ibRenderQueryExpr(*e) == text; }))
					mine.push_back(said);
			}
			if (mine.empty())
				continue;
			const ibQueryAstExprPtr passed = whole ? s.m_where : ibQueryFoldAnd(mine);
			if (branch.m_where) {
				auto both = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
				both->m_isOr = false;
				both->m_lhs  = passed;
				both->m_rhs  = branch.m_where;
				both->m_line = passed->m_line; both->m_col = passed->m_col;
				branch.m_where = both;
			}
			else
				branch.m_where = passed;
		}
		if (!down.empty())
			s.m_where = ibQueryFoldAnd(kept);
		ibJournalInfo(ibT("query.rewrite"),
			ibT("%u condition(s) of the reader passed down into '%s' (%u branch(es)), %u copied into it, %u kept over it"),
			static_cast<unsigned>(down.size()), ibQuerySourceName(source), static_cast<unsigned>(branches.size()),
			static_cast<unsigned>(copies.size()), static_cast<unsigned>(kept.size()));
	};

	if (s.m_from.m_subquery)
		passInto(s.m_from, /*padded*/ false);
	for (ibQueryAstJoin& join : s.m_joins)   // INNER or LEFT: a RIGHT or a FULL one left above
		if (join.m_source.m_subquery)
			passInto(join.m_source, join.m_kind == ibQueryJoinKindAst::Left);
}

//////////////////////////////////////////////////////////////////////
// Rule 3 — a condition the rows answer reads them one level down
//////////////////////////////////////////////////////////////////////

// ⭐⭐ A CONDITION THE WHERE ROAD CANNOT PLACE WHERE IT STANDS IS APPLIED OVER THE ROWS, ONE LEVEL UP.
//
// Two kinds of term, one answer. A question put to the VALUE — PRESENTATION, VALUETYPE, a CAST — is answered over
// the row that came back and never by an engine, so `WHERE CAST(C.Code AS Number(10)) > 5` could not be sent to the
// database. And a field operator — IN, IN HIERARCHY, LIKE, BETWEEN, IS NULL, REFS — put to something that is not a
// field had no road at all: `WHERE CAST(V.Item AS Catalog.Goods) IN HIERARCHY (&G)`, which is how an untyped column
// is given its catalog, was refused with "expected a column" (2026-09-29). The way out was the refusal's own advice —
// select the value in a nested query and filter in a query around it — and the engine takes it itself now (Max).
//
// So the statement reads its ROWS one level down: its sources, its joins and every condition that CAN be placed go
// into a nested query, which publishes each field the statement reads — the value such a term asks about among
// them — and the statement stands over those rows as written, the term reading that value as a field. Grouping,
// DISTINCT, TOP, ORDER BY, TOTALS, INTO and a UNION stay where they were — over the rows, after the filter — so
// nothing about what they mean moves. What the server can still filter, it filters, one level down.
//
// ⚠ PER AND-TERM, as the fold rule above: a term that can be placed stays placed; an OR holding one that cannot goes
// up whole.
#define LiftDecline(fmt, ...) \
	do { ibJournalInfo(ibT("query.rewrite"), ibT("a condition over the rows stays where it was written: ") fmt, \
	                   ##__VA_ARGS__); return; } while (false)

// A question put to the VALUE rather than read off a field — what the lowering answers over the finished row
// (ibQueryColumnExprKind::ValueAsk).
bool AsksTheValue(const ibQueryAstExpr& e)
{
	return e.m_kind == ibQueryAstExprKind::Cast
	    || (e.m_kind == ibQueryAstExprKind::ScalarCall
	        && (e.m_scalar == ibQueryScalarFn::Presentation || e.m_scalar == ibQueryScalarFn::RefPresentation
	            || e.m_scalar == ibQueryScalarFn::ValueType));
}

// …but a CAST to a string of a length cuts the text, which the engine computes (BuildColumnExprFromAst).
bool CutsAString(const ibQueryAstExpr& e)
{
	ibTypeDescription type;
	return e.m_kind == ibQueryAstExprKind::Cast && ibQueryCastType(e, type)
		&& type.GetClsidCount() == 1 && type.ContainType(ibValueTypes::TYPE_STRING) && type.GetLength() > 0;
}

// …anywhere inside an operand. A column rooted on a CAST (`CAST(x AS T).A`) is a walk through the fields of T, which
// the engine joins — a field, not a question.
bool MentionsTheValueAsked(const ibQueryAstExprPtr& e)
{
	if (!e || e->m_kind == ibQueryAstExprKind::Column)
		return false;
	if (AsksTheValue(*e))
		return true;
	bool found = false;
	ibQueryForEachOperand(*e, [&found](const ibQueryAstExprPtr& child) {
		if (!found && MentionsTheValueAsked(child)) found = true;
	});
	return found;
}

bool IsValueTypeCall(const ibQueryAstExprPtr& e)
{
	return e && e->m_kind == ibQueryAstExprKind::ScalarCall && e->m_scalar == ibQueryScalarFn::ValueType;
}

// Would the WHERE road have to refuse this term where it stands?
bool NeedsTheRows(const ibQueryAstExprPtr& term)
{
	if (!term)
		return false;
	switch (term->m_kind) {
	case ibQueryAstExprKind::Logical:
		return NeedsTheRows(term->m_lhs) || NeedsTheRows(term->m_rhs);
	case ibQueryAstExprKind::Not:
		return NeedsTheRows(term->m_lhs);
	case ibQueryAstExprKind::Compare:
		// `VALUETYPE(x) = <a type>` is REFS, and the WHERE road places it (BuildWherePredicate) — over a field.
		if ((term->m_cmp == ibQueryCompareOp::Eq || term->m_cmp == ibQueryCompareOp::Ne)
		    && IsValueTypeCall(term->m_lhs) != IsValueTypeCall(term->m_rhs)) {
			const ibQueryAstExprPtr& asked = IsValueTypeCall(term->m_lhs) ? term->m_lhs : term->m_rhs;
			return !asked->m_args.empty() && asked->m_args.front()->m_kind != ibQueryAstExprKind::Column;
		}
		return MentionsTheValueAsked(term->m_lhs) || MentionsTheValueAsked(term->m_rhs);
	case ibQueryAstExprKind::In:
		// ⭐ A ROW is the WHERE road's own: each field compared with the select's field at its place, on the server
		// (2026-11-14). A row of anything else has no road a level down either — it stays, and is refused in its words.
		if (term->m_lhs && term->m_lhs->m_kind == ibQueryAstExprKind::Row)
			return false;
		[[fallthrough]];
	case ibQueryAstExprKind::Like:
	case ibQueryAstExprKind::Between:
	case ibQueryAstExprKind::IsNull:
	case ibQueryAstExprKind::Refs:
		return term->m_lhs && term->m_lhs->m_kind != ibQueryAstExprKind::Column && !IsKnownBeforeRows(term->m_lhs);
	default:
		return false;
	}
}

// ⭐⭐ …AND AN EXPRESSION THE ROW ROAD CANNOT COMPUTE WHERE IT STANDS (2026-09-29, Max: "the gaps of the language").
// Arithmetic, a CASE, a scalar call is computed over the row it reads, of plain fields, and two shapes had no such
// row. One reads a field THROUGH a reference — `T.Qty * T.Item.Price`: the walk is a join, and no expression carries
// one ("a computed expression takes plain columns"). The other folds or filters an expression over a JOIN —
// `SUM(B.Qty * G.Price)`: the stitched rows of a join carry columns, not expressions ("not yet supported over a
// JOIN"). Both are the same sentence one level up: the walk is a plain field of the rows below, and the join is ONE
// source above them, over which every expression is computed. So they read their rows one level down too.
// A field reached THROUGH a reference: past the source the path names (when it names one) more than one step — or a
// field of a CAST (`CAST(x AS T).A`), which walks the fields of T.
bool IsWalk(const ibQuerySelect& s, const ibQueryAstExpr& e)
{
	if (e.m_kind != ibQueryAstExprKind::Column)
		return false;
	if (e.m_arg && e.m_arg->m_kind == ibQueryAstExprKind::Cast)
		return true;
	const bool qualified = e.m_path.size() > 1 && NamesASource(s, e.m_path.front());
	return e.m_path.size() > (qualified ? 2u : 1u);
}

// Computed where it stands — arithmetic, a CASE's values, a scalar call — with a WALK among its operands. A walk
// standing alone is a field the engine joins, one folded alone (`SUM(Producer.Weight)`) is too, one handed to a
// question put to the value is answered over the finished row, and the fields of a condition that FILTERS are the
// WHERE road's: none of them is this. A text cut to a length is (CutsAString): answered over the row, `GROUP BY
// CAST(T.Item.FullName AS String(100))` formed its groups after the engine, and no HAVING could stand beside it (#1004).
bool ComputesThroughAWalk(const ibQuerySelect& s, const ibQueryAstExprPtr& e);

// ⭐ …BUT A CONDITION STANDING AS A VALUE IS COMPUTED WHERE IT STANDS — a CASE's WHEN, a comparison projected as a
// column: the lowering builds it with no walk allowed (BuildColumnExprFromAst), so a walk anywhere inside it reads
// its rows one level down as arithmetic does. Left out, `SUM(CASE WHEN A.Employee.Position = "Manager" THEN A.Result
// END)` over one register was refused - «a reference dot-walk here needs a single, non-aggregate source» - while
// the same walk in its WHERE, folded alone, or reached by a JOIN, answered (2026-11-14, a payroll on volume).
bool ConditionReadsAWalk(const ibQuerySelect& s, const ibQueryAstExprPtr& e)
{
	if (!e)
		return false;
	switch (e->m_kind) {
	case ibQueryAstExprKind::Compare: case ibQueryAstExprKind::Logical: case ibQueryAstExprKind::Not:
	case ibQueryAstExprKind::Like:    case ibQueryAstExprKind::In:      case ibQueryAstExprKind::Between:
	case ibQueryAstExprKind::IsNull:  case ibQueryAstExprKind::Refs:
		break;
	default:
		return false;
	}
	bool found = false;
	ibQueryForEachOperand(*e, [&s, &found](const ibQueryAstExprPtr& operand) {
		if (!found && operand)
			found = IsWalk(s, *operand) || ComputesThroughAWalk(s, operand) || ConditionReadsAWalk(s, operand);
	});
	return found;
}

// A WINDOW is worked out over the finished rows: what it folds, keeps them apart by and sorts them by are fields of them,
// so a walk among those is read with the rows, one level down.
bool WindowReadsAWalk(const ibQuerySelect& s, const ibQueryAstExpr& window)
{
	bool found = false;
	const auto look = [&s, &found](const ibQueryAstExprPtr& e) {
		found = found || (e && (IsWalk(s, *e) || ComputesThroughAWalk(s, e) || ConditionReadsAWalk(s, e)));
	};
	ibQueryForEachOperand(window, look);
	for (const ibQueryAstExprPtr& key : window.m_over->m_partitionBy)
		look(key);
	for (const ibQueryOrderItem& item : window.m_over->m_orderBy)
		look(item.m_expr);
	return found;
}

bool ComputesThroughAWalk(const ibQuerySelect& s, const ibQueryAstExprPtr& e)
{
	if (!e)
		return false;
	switch (e->m_kind) {
	case ibQueryAstExprKind::Func:
		if (e->m_over)
			return WindowReadsAWalk(s, *e);
		return e->m_arg && e->m_arg->m_kind != ibQueryAstExprKind::Column && ComputesThroughAWalk(s, e->m_arg);
	case ibQueryAstExprKind::Arith:
	case ibQueryAstExprKind::Case:
		break;
	case ibQueryAstExprKind::ScalarCall:
	case ibQueryAstExprKind::Cast:
		if (AsksTheValue(*e) && !CutsAString(*e))
			return false;
		break;
	default:
		return false;
	}
	bool found = false;
	ibQueryForEachOperand(*e, [&s, &found](const ibQueryAstExprPtr& operand) {
		if (!found && operand)
			found = IsWalk(s, *operand) || ComputesThroughAWalk(s, operand) || ConditionReadsAWalk(s, operand);
	});
	return found;
}

bool ReadsAWalk(const ibQuerySelect& s, const ibQueryAstExprPtr& e)
{
	return e && (IsWalk(s, *e) || ComputesThroughAWalk(s, e));
}

// Does an expression hold a fold `asked` answers yes of? A window is no fold: it is looked into, as a call is.
bool HoldsAFold(const ibQueryAstExprPtr& e, bool (*asked)(const ibQueryAstExpr& fold))
{
	if (!e)
		return false;
	if (e->m_kind == ibQueryAstExprKind::Func && !e->m_over && ibIsAggregateKeyword(e->m_func))
		return asked(*e);
	bool found = false;
	ibQueryForEachOperand(*e, [&found, asked](const ibQueryAstExprPtr& child) {
		if (!found)
			found = HoldsAFold(child, asked);
	});
	return found;
}

// A fold whose argument is neither a field nor a constant. A HAVING over a JOIN that holds one reads the rows one level
// down (ComputesOverItsRows); a projection that holds one no longer does.
bool FoldsAnExpression(const ibQueryAstExprPtr& e)
{
	return HoldsAFold(e, [](const ibQueryAstExpr& fold) {
		return fold.m_arg && fold.m_arg->m_kind != ibQueryAstExprKind::Column && !IsKnownBeforeRows(fold.m_arg);
	});
}

// Computed where it stands, the lowering's IsComputedExprAst said of the text: arithmetic, a CASE, a scalar call, a
// CAST standing as a value, a condition asked for its value.
bool IsComputedAst(const ibQueryAstExpr& e)
{
	switch (e.m_kind) {
	case ibQueryAstExprKind::Arith:   case ibQueryAstExprKind::Case:    case ibQueryAstExprKind::ScalarCall:
	case ibQueryAstExprKind::Cast:    case ibQueryAstExprKind::Compare: case ibQueryAstExprKind::Logical:
	case ibQueryAstExprKind::Not:     case ibQueryAstExprKind::Like:    case ibQueryAstExprKind::In:
	case ibQueryAstExprKind::Between: case ibQueryAstExprKind::IsNull:  case ibQueryAstExprKind::Refs:
		return true;
	default:
		return false;
	}
}

bool ReadsAField(const ibQueryAstExprPtr& e)
{
	if (!e)
		return false;
	if (e->m_kind == ibQueryAstExprKind::Column)
		return true;
	bool found = false;
	ibQueryForEachOperand(*e, [&found](const ibQueryAstExprPtr& child) {
		if (!found)
			found = ReadsAField(child);
	});
	return found;
}

// A WHERE term the road would refuse for its expression: a comparison it computes where it stands (a computed left
// side, or a field on the right — the lowering's ComparesComputed) over a JOIN, or reading a walk.
bool ComputesWhereItCannot(const ibQuerySelect& s, const ibQueryAstExprPtr& term)
{
	if (!term)
		return false;
	switch (term->m_kind) {
	case ibQueryAstExprKind::Logical:
		return ComputesWhereItCannot(s, term->m_lhs) || ComputesWhereItCannot(s, term->m_rhs);
	case ibQueryAstExprKind::Not:
		return ComputesWhereItCannot(s, term->m_lhs);
	case ibQueryAstExprKind::Compare:
		if (!term->m_lhs || !term->m_rhs || IsValueTypeCall(term->m_lhs) != IsValueTypeCall(term->m_rhs))
			return false;   // `VALUETYPE(x) = <a type>` is REFS, placed over a field (NeedsTheRows)
		if (!IsComputedAst(*term->m_lhs) && !ReadsAField(term->m_rhs))
			return false;
		return !s.m_joins.empty() || ReadsAWalk(s, term->m_lhs) || ReadsAWalk(s, term->m_rhs);
	default:
		return false;
	}
}

// …and the same comparison inside a VALUE: a CASE's WHEN, a condition asked for its value. The lowering builds it as a WHERE
// term (ComputedComparison) and refuses it over a JOIN the same way. IN A FOLD TOO: a fold of an expression over a join stays
// (ComputesOverItsRows), but not of one the lowering refuses — `MAX(CASE WHEN F.Name = P.Name THEN 1 ELSE 0 END)` was told to
// name the fields it named (2026-12-30). `CASE WHEN ISNULL(S.Shelf,
// &None) = &None THEN …` over a LEFT JOIN was refused with "name the fields" in a query that named them (#750). IN, LIKE and
// BETWEEN compute their left side as the comparison does.
bool ComparesWhereItCannot(const ibQuerySelect& s, const ibQueryAstExprPtr& e)
{
	if (!e)
		return false;
	if (e->m_kind == ibQueryAstExprKind::Compare && ComputesWhereItCannot(s, e))
		return true;
	const bool fieldOperator = e->m_kind == ibQueryAstExprKind::In || e->m_kind == ibQueryAstExprKind::Like
	                           || e->m_kind == ibQueryAstExprKind::Between;
	if (fieldOperator && !s.m_joins.empty() && e->m_lhs && IsComputedAst(*e->m_lhs))
		return true;
	bool found = false;
	ibQueryForEachOperand(*e, [&s, &found](const ibQueryAstExprPtr& child) {
		if (!found)
			found = ComparesWhereItCannot(s, child);
	});
	return found;
}

// ⭐ …AND A FOLD OVER A QUESTION PUT TO THE VALUE (#925). `SUM(CAST(T.Qty AS Number(15, 2)))`: the cast is answered over
// the row that came back, the fold by the statement, so the fold had nothing it could send - the base was handed `SUM()`,
// and over a nested query read in memory the column came back empty. One level down the value is a field of the rows,
// and the fold folds it.
bool IsFoldOverTheValueAsked(const ibQueryAstExpr& e)
{
	return e.m_kind == ibQueryAstExprKind::Func && !e.m_over && ibIsAggregateKeyword(e.m_func)
	    && MentionsTheValueAsked(e.m_arg);
}

bool FoldsTheValueAsked(const ibQueryAstExprPtr& e) { return HoldsAFold(e, IsFoldOverTheValueAsked); }

// Does the statement hold an expression — outside its WHERE — that only its rows one level down can compute?
// A WINDOW AMONG THE OPERANDS OF A VALUE — a share of the whole, `Amount * 100 / SUM(Amount) OVER Buyer`:
// the window is a field of the rows, and the value is computed over it one level up. A window standing alone is the
// field already.
bool IsWindowedCall(const ibQueryAstExpr& e)
{
	return e.m_kind == ibQueryAstExprKind::Func && (e.m_over || ibIsRankingKeyword(e.m_func));
}
bool ComputesOverAWindow(const ibQueryAstExprPtr& e)
{
	if (!e || IsWindowedCall(*e))
		return false;
	bool found = false;
	ibQueryForEachOperand(*e, [&found](const ibQueryAstExprPtr& child) {
		found = found || (child && (IsWindowedCall(*child) || ComputesOverAWindow(child)));
	});
	return found;
}

// …OR SORTS BY ONE: `SELECT RANK(…) AS N … ORDER BY N`. A window is computed after the rows are chosen, and a sort of the
// same level has no field to name it by (2026-12-31).
bool SortsByAWindow(const ibQuerySelect& s)
{
	return std::any_of(s.m_orderBy.begin(), s.m_orderBy.end(), [&s](const ibQueryOrderItem& o) {
		const ibQueryAstExprPtr by = ibQuerySortTarget(s, o.m_expr);
		return by && (IsWindowedCall(*by) || ComputesOverAWindow(by));
	});
}

// Whether a window of the statement is read by the statement itself - of one that folds nothing: a query that groups computes its
// windows over its groups, one level up from them already (ReadGroupsOneLevelDown).
bool ReadsItsWindows(const ibQuerySelect& s)
{
	return s.m_groupBy.empty()
	    && std::none_of(s.m_projections.begin(), s.m_projections.end(),
	                    [](const ibQueryProjection& p) { return ibQueryMentionsAggregate(p.m_expr); })
	    && (SortsByAWindow(s) || std::any_of(s.m_projections.begin(), s.m_projections.end(),
	                                         [](const ibQueryProjection& p) { return ComputesOverAWindow(p.m_expr); }));
}

bool ComputesOverItsRows(const ibQuerySelect& s)
{
	if (ReadsItsWindows(s))
		return true;
	// (A fold of an expression over a join stays: the join is read as a composite, a source the whole translation
	// folds over. It went down while a join was stitched in memory, which folds fields — 2026-11-19, query 9 of the
	// million rows: the balance and the slice copied twice and read back as values between.)
	const bool joined = !s.m_joins.empty();
	for (const ibQueryProjection& p : s.m_projections)
		if (ComputesThroughAWalk(s, p.m_expr) || ConditionReadsAWalk(s, p.m_expr) || ComparesWhereItCannot(s, p.m_expr)
		    || FoldsTheValueAsked(p.m_expr))
			return true;
	for (const ibQueryAstExprPtr& g : s.m_groupBy)
		if (ComputesThroughAWalk(s, g) || ComparesWhereItCannot(s, g))
			return true;
	if (ComputesThroughAWalk(s, s.m_having) || (joined && FoldsAnExpression(s.m_having)) || FoldsTheValueAsked(s.m_having))
		return true;
	for (const ibQueryOrderItem& o : s.m_orderBy) {
		const ibQueryAstExprPtr by = ibQuerySortTarget(s, o.m_expr);   // named by its output, it is what the output computes
		if (ComputesThroughAWalk(s, by) || (joined && by && IsComputedAst(*by) && !ibQueryMentionsAggregate(by)))
			return true;
	}
	return false;
}

// The rows one level down, and what they publish: each field the statement reads, once, under the name the
// statement gives it where it gives one.
struct ibRowsOneLevelDown
{
	ibQuerySelect&                             m_rows;
	ibString                                   m_alias;     // what the statement calls them
	std::vector<std::pair<ibString, ibString>> m_carried;   // (the expression as written, the name it is read by)
	int                                        m_seq = 0;
	std::set<const ibQueryAstExpr*>            m_composites;   // the folds whose argument goes down whole (FoldsOfComposites)
	bool                                       m_windows = false;   // …and whether the windows go down as well (ReadRowsOneLevelDown)

	// Carries `e` down WHOLE and turns it, where it stands, into the field of the rows it is read back as.
	void Carry(ibQueryAstExpr& e, const ibString& named = ibString())
	{
		const ibString spelled = ibRenderQueryExpr(e);
		ibString name;
		bool taken = named.IsEmpty();   // …by a field of another source: `SELECT *` over a join has two of a name
		for (const auto& carried : m_carried) {
			if (carried.first == spelled) { name = carried.second; break; }
			taken = taken || carried.second.CmpNoCase(named) == 0;
		}
		if (name.IsEmpty()) {
			// ⭐ A NAME MADE UP IS NOBODY ELSE'S: rows read a level down again publish the names made up for the level above
			// (`q_carried0`), and a walk carried under one of them was read as the figure that had it.
			const auto isTaken = [this](const ibString& candidate) {
				return std::any_of(m_carried.begin(), m_carried.end(),
				                   [&candidate](const auto& carried) { return carried.second.CmpNoCase(candidate) == 0; });
			};
			if (!taken)
				name = named;
			else
				do name = ibString::Format(ibT("q_carried%d"), m_seq++); while (isTaken(name));
			ibQueryProjection down;
			down.m_expr  = std::make_shared<ibQueryAstExpr>(e);   // the node as written; its children go with it
			down.m_alias = name;
			m_rows.m_projections.push_back(down);
			m_carried.emplace_back(spelled, name);
		}
		ibQueryAstExpr read;
		read.m_kind = ibQueryAstExprKind::Column;
		read.m_path = { m_alias, name };
		read.m_line = e.m_line;   // the diagnostics point at what was WRITTEN
		read.m_col  = e.m_col;
		e = read;
	}
};

// ⭐ A FOLD OF A CHOICE AMONG REFERENCES (`MAX(CASE WHEN … THEN A.Item ELSE A.Folder END)`, an ISNULL of them) folds a value of several
// fields, and a fold is computed of one: MAX came back as Undefined, COUNT(DISTINCT …) as 0, with nothing said (2026-12-31).
// One level down the choice is a column of the rows, folded as a column is.
std::set<const ibQueryAstExpr*> FoldsOfComposites(const ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	std::set<const ibQueryAstExpr*> folds;
	const std::function<void(const ibQueryAstExprPtr&)> look = [&](const ibQueryAstExprPtr& e) {
		if (!e)
			return;
		if (e->m_kind == ibQueryAstExprKind::Func && !e->m_over && ibIsAggregateKeyword(e->m_func)) {
			if (e->m_arg && e->m_arg->m_kind == ibQueryAstExprKind::Case && asks.m_isComposite && asks.m_isComposite(s, *e->m_arg))
				folds.insert(e.get());
			return;
		}
		ibQueryForEachOperand(*e, look);
	};
	for (const ibQueryProjection& p : s.m_projections)
		look(p.m_expr);
	look(s.m_having);
	for (const ibQueryOrderItem& o : s.m_orderBy)
		look(o.m_expr);
	return folds;
}

// Every field a clause of the statement reads becomes the field of the rows it was carried as. `outputs` are the
// statement's own output names, which GROUP BY, HAVING, ORDER BY and TOTALS may name: those stay, read as the
// statement's outputs as they were. What a fold over a question put to the value folds goes down whole: a field below,
// its fold stays up (IsFoldOverTheValueAsked), and so does what a fold of a choice among references folds (FoldsOfComposites).
void OntoRows(ibRowsOneLevelDown& rows, const ibQueryAstExprPtr& e, const std::vector<ibString>* outputs)
{
	if (!e)
		return;
	if (IsFoldOverTheValueAsked(*e) || rows.m_composites.count(e.get()) > 0) {
		rows.Carry(*e->m_arg);
		return;
	}
	if (e->m_kind == ibQueryAstExprKind::Column) {
		const bool anOutput = outputs != nullptr && !e->m_path.empty()
			&& std::any_of(outputs->begin(), outputs->end(),
			               [&e](const ibString& output) { return output.CmpNoCase(e->m_path.front()) == 0; });
		if (!anOutput)
			rows.Carry(*e);
		return;
	}
	ibQueryForEachOperand(*e, [&rows, outputs](const ibQueryAstExprPtr& child) {
		if (rows.m_windows && child && IsWindowedCall(*child))
			rows.Carry(*child);   // an operand of a value (ComputesOverAWindow): computed where the rows are, read as their field
		else
			OntoRows(rows, child, outputs);
	});
	if (e->m_over) {   // a window's fields, which no walk of children reaches (a clone owns its window — CloneExpr)
		for (const ibQueryAstExprPtr& p : e->m_over->m_partitionBy)
			OntoRows(rows, p, outputs);
		for (const ibQueryOrderItem& o : e->m_over->m_orderBy)
			OntoRows(rows, o.m_expr, outputs);
	}
}

// A term that goes up: each operand the WHERE road could not place is carried down WHOLE and read as a field; the
// rest reads its fields off the rows like any other clause.
void LiftOntoRows(ibRowsOneLevelDown& rows, const ibQueryAstExprPtr& term)
{
	if (!term)
		return;
	if (term->m_kind == ibQueryAstExprKind::Logical) {
		LiftOntoRows(rows, term->m_lhs);
		LiftOntoRows(rows, term->m_rhs);
		return;
	}
	if (term->m_kind == ibQueryAstExprKind::Not) {
		LiftOntoRows(rows, term->m_lhs);
		return;
	}
	if (!NeedsTheRows(term)) {   // a branch of an OR that went up whole — its fields only
		OntoRows(rows, term, nullptr);
		return;
	}
	const bool fieldOperator = term->m_kind != ibQueryAstExprKind::Compare;
	ibQueryForEachOperand(*term, [&rows, &term, fieldOperator](const ibQueryAstExprPtr& operand) {
		if (!operand)
			return;
		const bool notAField = fieldOperator && operand == term->m_lhs
		                       && operand->m_kind != ibQueryAstExprKind::Column && !IsKnownBeforeRows(operand);
		if (notAField || MentionsTheValueAsked(operand))
			rows.Carry(*operand);
		else
			OntoRows(rows, operand, nullptr);
	});
}

// ⭐ A SORT OF A GROUPED STATEMENT THAT WALKS ON FROM A FIELD keeps walking from it one level up: the field goes down,
// the walk stays. Carried whole, `ORDER BY T.Item.Description` beside a key computed through a walk was a field of the
// rows no key named — `ORDER BY 'q_rows.q_carried2' needs that path among the GROUP BY keys` (#741); its field carried,
// it walks on from the key the rows are grouped by, as it does where nothing is read one level down.
void CarryTheFieldOfAWalk(ibRowsOneLevelDown& rows, const ibQuerySelect& s, ibQueryAstExpr& walk)
{
	const size_t field = NamesASource(s, walk.m_path.front()) ? 2 : 1;
	ibQueryAstExpr carried = walk;
	carried.m_path.resize(field);
	rows.Carry(carried);
	carried.m_path.insert(carried.m_path.end(), walk.m_path.begin() + field, walk.m_path.end());
	walk.m_path = carried.m_path;
}

// The fields a grouped statement reads outside every fold by walking on from one of its keys: `B.Account.Code` under
// `GROUP BY B.Account`. The nodes are the statement's own, so whoever carries them down finds them here as they became.
std::vector<ibQueryAstExprPtr> WalksOnFromAKey(const ibQuerySelect& s)
{
	std::vector<ibString> computed;   // the keys that are expressions, in the text they are matched by
	for (const ibQueryAstExprPtr& key : s.m_groupBy)
		if (key && IsComputedAst(*key))
			computed.push_back(ibRenderQueryExpr(*key));
	std::vector<ibQueryAstExprPtr> folded, free, out;
	for (const ibQueryProjection& p : s.m_projections)
		ibQueryCollectFoldedAndFree(p.m_expr, false, folded, free, &computed);
	ibQueryCollectFoldedAndFree(s.m_having, false, folded, free, &computed);

	const auto walksOn = [&s](const ibQueryAstExpr& walk, const ibQueryAstExpr& key) {
		if (key.m_kind != ibQueryAstExprKind::Column || key.m_arg || key.m_path.empty() || walk.m_arg)
			return false;
		const size_t keyField  = key.m_path.size() > 1 && NamesASource(s, key.m_path.front()) ? 1 : 0;
		const size_t walkField = walk.m_path.size() > 1 && NamesASource(s, walk.m_path.front()) ? 1 : 0;
		if (keyField == 1 && walkField == 1 && !key.m_path.front().IsSameAs(walk.m_path.front(), false))
			return false;   // …of another source
		const size_t length = key.m_path.size() - keyField;
		return walk.m_path.size() - walkField > length
			&& std::equal(key.m_path.begin() + keyField, key.m_path.end(), walk.m_path.begin() + walkField,
			              [](const ibString& one, const ibString& other) { return one.IsSameAs(other, false); });
	};
	for (const ibQueryAstExprPtr& read : free)
		if (std::any_of(s.m_groupBy.begin(), s.m_groupBy.end(),
		                [&](const ibQueryAstExprPtr& key) { return key && walksOn(*read, *key); }))
			out.push_back(read);
	return out;
}

// Does an expression read one of the statement's OUTPUTS rather than a field of its sources?
bool ReadsAnOutput(const ibQueryAstExprPtr& e, const std::vector<ibString>& outputs)
{
	if (!e)
		return false;
	if (e->m_kind == ibQueryAstExprKind::Column)
		return e->m_path.size() == 1 && std::any_of(outputs.begin(), outputs.end(),
			[&e](const ibString& output) { return output.CmpNoCase(e->m_path.front()) == 0; });
	bool found = false;
	ibQueryForEachOperand(*e, [&found, &outputs](const ibQueryAstExprPtr& child) {
		if (!found)
			found = ReadsAnOutput(child, outputs);
	});
	return found;
}

// ⭐ A STAR IS WRITTEN OUT BEFORE A ROW GETS A FIELD OF ITS OWN: what is carried down for a condition or a link is read by the
// statement and is no field of the author's `*`. Written out by whoever knows the sources (ibAsks::m_spelled); false where
// nobody does, and the star stays as it is.
bool SpellStars(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	if (!s.m_selectAll && std::none_of(s.m_projections.begin(), s.m_projections.end(), [](const ibQueryProjection& p) { return p.m_star; }))
		return true;
	const ibQuerySelectPtr spelled = asks.m_spelled ? asks.m_spelled(s) : nullptr;
	if (!spelled)
		return false;
	s.m_selectAll   = false;
	s.m_projections = spelled->m_projections;
	return true;
}

void ReadRowsOneLevelDown(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	std::vector<ibQueryAstExprPtr> terms;
	ibQueryFlattenAnd(s.m_where, terms);
	std::vector<ibQueryAstExprPtr> kept, lifted;
	for (const ibQueryAstExprPtr& term : terms)   // …over rows already read one level down it stands where it is asked
		(!s.m_from.m_ownRows && (NeedsTheRows(term) || ComputesWhereItCannot(s, term)) ? lifted : kept).push_back(term);
	const std::set<const ibQueryAstExpr*> composites = FoldsOfComposites(s, asks);
	const bool computes = !composites.empty() || ComputesOverItsRows(s);
	if (lifted.empty() && !computes)
		return;

	// ⚠ A STAR NOBODY CAN WRITE OUT STAYS WHERE IT WAS WRITTEN, and the lowering refuses it in its own words: it would show
	// the carried value beside the fields.
	if (!SpellStars(s, asks))
		LiftDecline(ibT("SELECT * would show the value the condition reads beside the fields - name them"));

	ibString said;
	for (const ibQueryAstExprPtr& term : lifted)
		said += (said.IsEmpty() ? ibString() : ibString(ibT(" AND "))) + ibRenderQueryExpr(*term);
	if (computes)
		said += (said.IsEmpty() ? ibString() : ibString(ibT("; "))) + ibString(ibT("an expression through a walk, over a join, or a fold over a value asked"));

	auto inner = std::make_shared<ibQuerySelect>();
	inner->m_allowed = s.m_allowed;   // SELECT ALLOWED travels DOWN, to the door that reads the restricted source
	inner->m_from    = s.m_from;
	inner->m_joins   = s.m_joins;
	inner->m_where   = ibQueryFoldAnd(kept);
	ibRowsOneLevelDown rows{ *inner, ibT("q_rows") };
	rows.m_composites = composites;
	// ⭐ A WINDOW IS COMPUTED OVER THE ROWS THE WHOLE WHERE KEPT, so it goes down only where the whole of it does: with a term left
	// above, `RANK(…) + 0` numbered the rows that term was about to drop, with nothing said (2026-12-31). The windows
	// follow then, one level further, once the term stands under them (below).
	const bool windows = ReadsItsWindows(s);
	rows.m_windows = windows && lifted.empty();

	// The outputs keep their names — written down before the fields under them move — and a plain field goes down
	// under that very name, so a clause naming it either way reads the same field.
	std::vector<ibString> outputs;
	for (ibQueryProjection& p : s.m_projections) {
		if (p.m_alias.empty())
			p.m_alias = ibQueryOutputName(p);
		outputs.push_back(p.m_alias);
	}
	const std::vector<ibQueryAstExprPtr> walks = WalksOnFromAKey(s);   // …while the keys still stand as written
	for (ibQueryProjection& p : s.m_projections) {
		if (p.m_expr && (p.m_expr->m_kind == ibQueryAstExprKind::Column || (rows.m_windows && IsWindowedCall(*p.m_expr))))
			rows.Carry(*p.m_expr, p.m_alias);
		else
			OntoRows(rows, p.m_expr, nullptr);
	}
	for (const ibQueryAstExprPtr& term : lifted)
		LiftOntoRows(rows, term);
	for (const ibQueryAstExprPtr& g : s.m_groupBy)
		OntoRows(rows, g, &outputs);
	OntoRows(rows, s.m_having, &outputs);
	// ⭐ A KEY COVERS WHAT IT WALKS INTO, and one level up the walk is a field of its own, which the key no longer says:
	// `SUBSTRING(B.Account.Code, 1, 2)` under `GROUP BY B.Account` was refused as "'q_carried0' is neither grouped nor
	// aggregated". So it is grouped by beside its key — one value a key, and the groups are the same ones.
	for (const ibQueryAstExprPtr& walk : walks) {
		const ibString spelled = ibRenderQueryExpr(*walk);
		if (walk->m_path.front().IsSameAs(rows.m_alias, false)
		    && std::none_of(s.m_groupBy.begin(), s.m_groupBy.end(),
		                    [&spelled](const ibQueryAstExprPtr& key) { return key && ibRenderQueryExpr(*key) == spelled; }))
			s.m_groupBy.push_back(ibQueryColumnCopy(*walk));
	}
	// A SORT BY AN EXPRESSION goes down WHOLE where the rows are not grouped: read back as a field it is sorted by one,
	// and a computed source is sorted by fields only — its fields carried apart, the expression over them was refused.
	const bool groups = s.m_distinct || !s.m_groupBy.empty()
		|| std::any_of(s.m_projections.begin(), s.m_projections.end(),
		               [](const ibQueryProjection& p) { return ibQueryMentionsAggregate(p.m_expr); });
	for (const ibQueryOrderItem& o : s.m_orderBy) {
		const bool window = o.m_expr && (IsWindowedCall(*o.m_expr) || ComputesOverAWindow(o.m_expr));
		if (!groups && o.m_expr && (window ? rows.m_windows : IsComputedAst(*o.m_expr)) && !ReadsAnOutput(o.m_expr, outputs))
			rows.Carry(*o.m_expr);
		else if (groups && o.m_expr && !o.m_expr->m_arg && IsWalk(s, *o.m_expr)
		         && std::none_of(outputs.begin(), outputs.end(),
		                         [&o](const ibString& output) { return output.CmpNoCase(o.m_expr->m_path.front()) == 0; }))
			CarryTheFieldOfAWalk(rows, s, *o.m_expr);
		else
			OntoRows(rows, o.m_expr, &outputs);
	}
	for (const ibQueryTotalAggregate& a : s.m_totalsAggregates)
		OntoRows(rows, a.m_expr, &outputs);
	for (const ibQueryTotalDim& d : s.m_totalsBy)
		for (const ibQueryTotalField& f : d.m_fields)
			OntoRows(rows, f.m_expr, &outputs);
	for (const ibQueryTotalSplit& split : s.m_totalsSplits)
		for (const ibQueryTotalDim& d : split.m_levels)
			for (const ibQueryTotalField& f : d.m_fields)
				OntoRows(rows, f.m_expr, &outputs);

	// …AND ROWS NOBODY READS A FIELD OF ARE ROWS ALL THE SAME: a join asked for constants alone, or for its count, publishes
	// one of its own, or the level below had no column to be read by (2026-12-31).
	if (inner->m_projections.empty()) {
		ibQueryAstExpr one;
		one.m_kind    = ibQueryAstExprKind::Literal;
		one.m_literal = ibVariant(ibNumber(1));
		rows.Carry(one);
	}

	// …and the rows are asked the same question: a sort carried down whole may itself read through a walk, and is then
	// computed one level further down. Below that only fields are carried, so it asks once more at most.
	ReadRowsOneLevelDown(*inner, asks);

	s.m_where   = ibQueryFoldAnd(lifted);
	s.m_from    = ibQuerySource();
	s.m_from.m_subquery = inner;
	s.m_from.m_ownRows  = true;
	s.m_from.m_alias    = rows.m_alias;
	s.m_joins.clear();
	s.m_allowed = false;
	ibJournalInfo(ibT("query.rewrite"), ibT("the rows are read one level down for: %s"), said);
	if (windows && !rows.m_windows)
		ReadRowsOneLevelDown(s, asks);
}

// ⭐⭐ A LINK MAY WALK THROUGH A REFERENCE (#836). `LEFT JOIN M ON T.Recorder.Counterparty = M.Counterparty` relates M to
// a field of the document T's recorder points at — a join of its own, which a link (columns the door compares) cannot
// hold, and the query was refused: "walks through a reference, which this clause does not carry yet". A select list
// carries a walk, so the source it starts from is read one level down, where the walk is one:
// `(SELECT T.*, T.Recorder.Counterparty AS q_carried0 FROM … AS T) AS T`, and the link compares `T.q_carried0`. The rest
// of the statement reads T by the names it did — the star publishes every field, and keeps the nested query from being
// flattened back (InnerIsFlattenable) — and a walk elsewhere walks on from the field one level down.
//
// ⭐ …AND A FIELD NARROWED BY A CAST IS WALKED FROM AS WELL: `CAST(T.Recorder AS Document.Receipt).Counterparty` starts on
// the T its argument names, and goes down whole, the kind with it, so the link reads what the select list reads — nothing
// for a recorder of another kind. Passed over, it was looked for among the sources' own fields (#1035).
//
// Only a walk that names its source (`T.Recorder.Counterparty`): this pass does not resolve names, and a bare one says
// nothing about the table it starts on. The source is any the link may name — the FROM, a join before it, its own.
void ReadLinkedWalksOneLevelDown(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	if (s.m_joins.empty())
		return;
	std::vector<ibQuerySource*> sources{ &s.m_from };   // 0 = the FROM, i + 1 = joins[i]
	for (ibQueryAstJoin& j : s.m_joins)
		sources.push_back(&j.m_source);

	std::vector<std::shared_ptr<ibQuerySelect>> inners(sources.size());
	std::vector<std::optional<ibRowsOneLevelDown>> rows(sources.size());
	for (size_t j = 0; j < s.m_joins.size(); ++j) {
		const std::function<void(const ibQueryAstExprPtr&)> read = [&](const ibQueryAstExprPtr& e) {
			if (!e)
				return;
			if (e->m_kind != ibQueryAstExprKind::Column) {
				ibQueryForEachOperand(*e, read);
				return;
			}
			const ibQueryAstExpr* start = e.get();   // the field it walks from: past every CAST it stands on
			while (start->m_arg && start->m_arg->m_kind == ibQueryAstExprKind::Cast && start->m_arg->m_arg)
				start = start->m_arg->m_arg.get();
			if (!IsWalk(s, *e) || start->m_kind != ibQueryAstExprKind::Column || start->m_path.empty()
			    || !NamesASource(s, start->m_path.front()))
				return;
			for (size_t k = 0; k <= j + 1; ++k) {
				const ibString name = ibQuerySourceName(*sources[k]);
				if (name.IsEmpty() || !name.IsSameAs(start->m_path.front(), false))
					continue;
				if (!rows[k]) {
					SpellStars(s, asks);   // …while its sources still stand as written
					inners[k] = std::make_shared<ibQuerySelect>();
					inners[k]->m_allowed = s.m_allowed;   // the read it was, under the word it was read with
					inners[k]->m_from    = *sources[k];
					ibQueryProjection every;
					every.m_star = true;
					every.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
					every.m_expr->m_path = { name };
					inners[k]->m_projections.push_back(every);
					rows[k].emplace(ibRowsOneLevelDown{ *inners[k], name });
				}
				rows[k]->Carry(*e);
				return;
			}
		};
		read(s.m_joins[j].m_on);
	}

	for (size_t k = 0; k < sources.size(); ++k) {
		if (!inners[k])
			continue;
		ibQuerySource read;
		read.m_subquery = inners[k];
		read.m_alias    = ibQuerySourceName(*sources[k]);
		*sources[k] = read;
		ibJournalInfo(ibT("query.rewrite"), ibT("'%s' is read one level down for the walk a link reads"), read.m_alias);
	}
}

#undef LiftDecline

//////////////////////////////////////////////////////////////////////
// A reference's Presentation is the call
//////////////////////////////////////////////////////////////////////

// ⭐ `T.Employee.Presentation` IS `PRESENTATION(T.Employee)` (#743). A reference's presentation is read two ways, the call
// and the field at the end of a path — a virtual one, which no table stores, so a table asked for it answered "unknown
// attribute 'Presentation'". Spelled as the call before the rules that place a condition, so they and every road below
// meet one form: a question put to the value (AsksTheValue). The word is the call's own (ibFindQueryScalarFn); a source's
// `T.Presentation` walks through nothing and stays as written.
bool IsPresentationField(const ibQuerySelect& s, const ibQueryAstExpr& e)
{
	if (e.m_kind != ibQueryAstExprKind::Column || e.m_arg || e.m_path.size() < 2
	    || ibFindQueryScalarFn(e.m_path.back().Upper()) != ibQueryScalarFn::Presentation)
		return false;
	return e.m_path.size() > 2 || !NamesASource(s, e.m_path.front());
}

void SpellPresentationField(const ibQuerySelect& s, ibQueryAstExprPtr& e)
{
	if (!e)
		return;
	if (IsPresentationField(s, *e)) {
		auto of = std::make_shared<ibQueryAstExpr>(*e);
		of->m_path.pop_back();
		auto call = ibQueryAstExpr::Make(ibQueryAstExprKind::ScalarCall);
		call->m_scalar = ibQueryScalarFn::Presentation;
		call->m_args.push_back(of);
		call->m_line = e->m_line;
		call->m_col  = e->m_col;
		e = call;
		return;
	}
	ibQueryForEachOperand(*e, [&s](ibQueryAstExprPtr& operand) { SpellPresentationField(s, operand); });
	if (e->m_over) {
		for (ibQueryAstExprPtr& p : e->m_over->m_partitionBy)
			SpellPresentationField(s, p);
		for (ibQueryOrderItem& o : e->m_over->m_orderBy)
			SpellPresentationField(s, o.m_expr);
	}
}

void SpellPresentationFields(ibQuerySelect& s)
{
	for (ibQueryProjection& p : s.m_projections) {
		if (p.m_alias.empty() && p.m_expr && IsPresentationField(s, *p.m_expr))
			p.m_alias = ibQueryOutputName(p);   // the output keeps the name the field gave it
		SpellPresentationField(s, p.m_expr);
	}
	for (ibQueryAstJoin& j : s.m_joins)
		SpellPresentationField(s, j.m_on);
	SpellPresentationField(s, s.m_where);
	for (ibQueryAstExprPtr& g : s.m_groupBy)
		SpellPresentationField(s, g);
	SpellPresentationField(s, s.m_having);
	for (ibQueryOrderItem& o : s.m_orderBy)
		SpellPresentationField(s, o.m_expr);
	for (ibQueryTotalAggregate& a : s.m_totalsAggregates)
		SpellPresentationField(s, a.m_expr);
}

// …in every nested select as well, for the check (ibQueryRewrite::SpellPresentations), which has no pass to ride.
void SpellPresentationsInPlace(ibQuerySelect& s)
{
	if (s.m_from.m_subquery)
		SpellPresentationsInPlace(*s.m_from.m_subquery);
	for (ibQueryAstJoin& j : s.m_joins)
		if (j.m_source.m_subquery)
			SpellPresentationsInPlace(*j.m_source.m_subquery);
	for (const std::shared_ptr<ibQuerySelect>& u : s.m_unions)
		SpellPresentationsInPlace(*u);
	WalkInSubqueries(s.m_where, SpellPresentationsInPlace);
	WalkInSubqueries(s.m_having, SpellPresentationsInPlace);
	SpellPresentationFields(s);
}

//////////////////////////////////////////////////////////////////////
// The pass — bottom-up over every SELECT scope
//////////////////////////////////////////////////////////////////////

// The question itself is ibQueryMentionsAggregate, above the pass — a PROJECTION asks it too.

// ⭐ RULE: A CONDITION RUNS WHERE THE VALUE IT NAMES EXISTS, WHEREVER IT WAS WRITTEN.
//
// One over a FOLDED value is a HAVING; one over a GROUP KEY is a WHERE. Both readings are the same
// sentence, which is why they are one rule and not two passes that could disagree.
//
// `WHERE` filters ROWS and `HAVING` filters GROUPS — a real distinction, and one the author of a
// query should not have to carry. The constructor's Conditions tab offers the aggregate fields
// beside the plain ones (they are all fields of the result), so a condition over `SUM(Qty)` gets
// written where every other condition is written. Left there it reached the row filter, which has
// no aggregates to filter by, and came back as an error about a query the window itself composed.
//
// The move is per AND-TERM, because that is the granularity at which the two filters compose:
// `WHERE Warehouse = &W AND SUM(Qty) > 100` is a row filter and a group filter written together,
// and splitting it is not a change of meaning — a group filter applied after a row filter is what
// the query says either way.
//
// ⚠ AN `OR` ACROSS THE TWO MOVES WHOLE, AND IS NEVER SPLIT. `WHERE A = 1 OR SUM(x) > 5` is one
// term: splitting it into a row filter and a group filter would change which rows survive, and
// leaving it behind is not an option either — anything naming an aggregate can only be evaluated
// after the fold. So the whole term goes, and `A` must be a group key for it to resolve there,
// which is the engine's own check to make.
void SortConditionsByFold(ibQuerySelect& s)
{
	if (!s.m_where && !s.m_having)
		return;

	// ⭐ AND IT SORTS IN BOTH DIRECTIONS. The rule is "a condition runs where the value it names
	// exists", and that reads the same from either side: a term over `SUM(Qty)` written in WHERE has
	// to wait for the fold, and a term over a GROUP KEY written in HAVING never needed it. The
	// second half was missing, so `HAVING ISNULL(Balance, 0) < 0` — a plain condition on a key, which
	// is what a stock control writes — came back as "HAVING must compare an aggregate function to a
	// value", about a query that names one two columns to the left.
	//
	// Filtering on a group key BEFORE the fold instead of after removes exactly the same groups: the
	// key cannot vary inside its group, so no group is ever split by it. Same answer, one floor lower.
	//
	// So both filters are flattened into ONE list of terms and dealt back by what each term NEEDS.
	// Where the author happened to write a term is not what decides where it runs — which is the
	// whole point of the rule, and was already true of one direction.
	std::vector<ibQueryAstExprPtr> terms;
	ibQueryFlattenAnd(s.m_having, terms);   // first, so an existing HAVING keeps its place in the fold
	ibQueryFlattenAnd(s.m_where, terms);

	std::vector<ibQueryAstExprPtr> rows, groups;
	for (const ibQueryAstExprPtr& term : terms)
		(ibQueryMentionsAggregate(term) ? groups : rows).push_back(term);

	// Null when a side ends up empty, which is correct: no row filter / no group filter at all.
	s.m_where  = ibQueryFoldAnd(rows);
	s.m_having = ibQueryFoldAnd(groups);
}

// ⭐⭐ A LINK WRITTEN AS A CONDITION IS STILL A LINK.
//
// Two tables with nothing said about how they meet are MULTIPLIED — every row of one against every
// row of the other — and the way that product is narrowed is a condition: `FROM A, B WHERE A.x =
// B.y`, which is how a join was written before anyone spelled JOIN. It is also what the constructor
// produces when the author leaves the Links tab alone and writes the relation on the Conditions tab.
//
// The door underneath takes a join key as TWO COLUMNS and a filter as COLUMN <op> VALUE, so such a
// term could not go down the WHERE road at all: the engine answered "expected a literal or a
// parameter as the comparison value" about a perfectly ordinary sentence. Here it is moved to where
// the engine can read it — the ON of the join it relates — and the query means exactly what it said.
//
// TWO GUARDS, and both are about not changing what was written:
//   * ONLY A JOIN THAT HAS NO LINK YET. One that already carries an ON is the author's, untouched.
//   * ONLY AN INNER JOIN. In an OUTER one, ON and WHERE are genuinely different: ON pre-filters the
//     null-padded side, WHERE removes the padded rows afterwards. Moving the term there would give
//     a different answer, so it stays where it was written.
//
// And it never GUESSES: only a term that names both sides by their table (`A.x = B.y`) is moved. A
// bare column says nothing about which table it stands on, and this pass does not resolve names —
// that is the lowering's job, further down, with the metadata in hand.
void LiftJoinConditions(ibQuerySelect& s)
{
	if (s.m_joins.empty() || !s.m_where)
		return;

	const auto nameOf = [](const ibQuerySource& source) -> ibString {
		if (!source.m_alias.IsEmpty())
			return source.m_alias;
		return source.m_name.empty() ? ibString() : source.m_name.back();
	};

	std::vector<ibString> names;   // 0 = the FROM, i + 1 = joins[i]
	names.push_back(nameOf(s.m_from));
	for (const ibQueryAstJoin& join : s.m_joins)
		names.push_back(nameOf(join.m_source));

	const auto sourceOf = [&names](const ibQueryAstExpr& e) -> int {
		if (e.m_kind != ibQueryAstExprKind::Column || e.m_path.size() < 2)
			return -1;
		for (size_t i = 0; i < names.size(); ++i)
			if (!names[i].IsEmpty() && names[i].IsSameAs(e.m_path[0], false))
				return static_cast<int>(i);
		return -1;
	};

	std::vector<ibQueryAstExprPtr> terms;
	ibQueryFlattenAnd(s.m_where, terms);

	std::vector<ibQueryAstExprPtr> kept;
	for (const ibQueryAstExprPtr& term : terms) {
		bool lifted = false;
		if (term && term->m_kind == ibQueryAstExprKind::Compare && term->m_lhs && term->m_rhs) {
			const int left  = sourceOf(*term->m_lhs);
			const int right = sourceOf(*term->m_rhs);
			if (left >= 0 && right >= 0 && left != right) {
				// The LATER of the two is the one whose ON can hold it: a join relates its own source
				// to something already in the tree, and the tree is built left to right.
				const size_t later = static_cast<size_t>(left > right ? left : right);
				if (later > 0 && later <= s.m_joins.size()) {
					ibQueryAstJoin& join = s.m_joins[later - 1];
					if (!join.m_on && join.m_kind == ibQueryJoinKindAst::Inner) {
						join.m_on = term;
						lifted = true;
					}
				}
			}
		}
		if (!lifted)
			kept.push_back(term);
	}
	s.m_where = ibQueryFoldAnd(kept);
}

// ⭐⭐ …AND A CONDITION WRITTEN IN A LINK IS STILL A CONDITION. The pass above, the other way round.
//
// `INNER JOIN G ON G.Ref = S.Ref AND G.Number = G.Number`: the first term links the two tables, the second filters
// one of them, and on an INNER join a filter in ON and the same filter in WHERE say the same. The lowering did move
// it to the WHERE — after this rewrite, where nothing that reads a condition's rows one level down
// (ReadRowsOneLevelDown) could see it: a comparison of two fields over a JOIN was refused as "an arithmetic / CASE
// expression over a JOIN … SELECT * keeps them where they are", in a query with no CASE and no `*`, while the same
// term written in WHERE ran (CI 2026-12-21, QueryRunFix.WhatRunsIsDescribed). Moved here, it takes the WHERE's road.
//
// The same guards as the link's, and one of the join's own:
//   * ONLY AN INNER JOIN, and none of the joins after it pads its side with nulls (RIGHT / FULL): there the ON keeps
//     rows a WHERE would drop. The lowering refuses that case in its words.
//   * ONLY BY NAME: every field of the term names its table (`G.Number`, `G.Warehouse.Kind`), and the term holds no
//     nested query, whose fields this pass does not read. A bare field is left to the lowering, which resolves it.
//
// ⭐ …AND WHAT COMPARES NO TWO SIDES LINKS NOTHING, whatever tables it names: `ON B.Account = A.Account OR B.Parent = A.Account`
// is every pair it holds for, and so is `ON A.Debit + B.Debit > 100`, whose one side reads them both. It goes whole, and where
// nothing else links the tables the join is TRUE (2026-12-31).
void MoveJoinFiltersToWhere(ibQuerySelect& s)
{
	const auto nameOf = [](const ibQuerySource& source) -> ibString {
		if (!source.m_alias.IsEmpty())
			return source.m_alias;
		return source.m_name.empty() ? ibString() : source.m_name.back();
	};
	std::vector<ibString> names;   // 0 = the FROM, i + 1 = joins[i]
	names.push_back(nameOf(s.m_from));
	for (const ibQueryAstJoin& join : s.m_joins)
		names.push_back(nameOf(join.m_source));

	// The tables an expression's fields name; names.size() among them stands for a field that names none.
	const auto tablesOf = [&names](const ibQueryAstExprPtr& e) {
		std::set<size_t> tables;
		WalkColumns(e, [&](ibQueryAstExpr& column) {
			const auto table = std::find_if(names.begin(), names.end(), [&column](const ibString& name) {
				return !name.IsEmpty() && column.m_path.size() > 1 && name.IsSameAs(column.m_path[0], false); });
			tables.insert(static_cast<size_t>(table - names.begin()));
		});
		return tables;
	};
	// A filter: every field of the term names a table, and the term does not compare the table joined with those before it.
	const auto isFilter = [&](const ibQueryAstExprPtr& term, size_t joined) {
		bool nested = false;
		WalkInSubqueries(term, [&nested](ibQuerySelect&) { nested = true; });
		const std::set<size_t> tables = tablesOf(term);
		if (nested || tables.empty() || tables.count(names.size()) != 0)
			return false;
		if (term->m_kind != ibQueryAstExprKind::Compare)
			return true;
		const std::set<size_t> left = tablesOf(term->m_lhs), right = tablesOf(term->m_rhs);
		const std::set<size_t> own = { joined };
		return left.empty() || right.empty() || !((left == own && right.count(joined) == 0) || (right == own && left.count(joined) == 0));
	};

	std::vector<ibQueryAstExprPtr> moved;
	for (size_t at = 0; at < s.m_joins.size(); ++at) {
		ibQueryAstJoin& join = s.m_joins[at];
		if (!join.m_on || join.m_kind != ibQueryJoinKindAst::Inner)
			continue;
		bool paddedLater = false;
		for (size_t later = at + 1; later < s.m_joins.size(); ++later)
			paddedLater = paddedLater || s.m_joins[later].m_kind == ibQueryJoinKindAst::Right
			                          || s.m_joins[later].m_kind == ibQueryJoinKindAst::Full;
		if (paddedLater)
			continue;

		std::vector<ibQueryAstExprPtr> terms, filters, kept;
		ibQueryFlattenAnd(join.m_on, terms);
		for (const ibQueryAstExprPtr& term : terms)
			(isFilter(term, at + 1) ? filters : kept).push_back(term);
		if (filters.empty())
			continue;
		if (kept.empty()) {
			ibQueryAstExprPtr every = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
			every->m_literal = ibVariant(true);
			kept.push_back(every);
		}
		join.m_on = ibQueryFoldAnd(kept);
		moved.insert(moved.end(), filters.begin(), filters.end());
	}
	if (moved.empty())
		return;
	if (s.m_where)
		moved.insert(moved.begin(), s.m_where);
	s.m_where = ibQueryFoldAnd(moved);
}

// ⭐⭐ THE ORDER OF THE TABLES IS THE ENGINE'S BUSINESS, NOT THE AUTHOR'S.
//
// Sources are joined left to right, so a link may only relate tables already read. Add a table and
// then link it to one added AFTER it and the query is refused — correctly, but for a reason the
// author has no way to see: both are tables of the same query, and nothing on the screen says one
// of them is "later". Ordering them by hand is bookkeeping the engine can do.
//
// So a RUN of INNER joins is reordered until every link stands on tables already in scope.
//
// TWO THINGS IT WILL NOT DO, and both are about not changing what was written:
//   * AN OUTER JOIN NEVER MOVES, and it ends the run. Position IS meaning there: which side gets
//     null-padded, and what a later link sees of the padded rows, both depend on where it sits.
//     Only INNER commutes.
//   * A CYCLE IS LEFT ALONE. If no remaining join can be satisfied, the rest keep their order and
//     the consistency check says so in its own words — inventing an order for a query that has no
//     valid one would replace a clear complaint with a silent wrong answer.
//
// Names, not positions: a link mentions tables BY NAME, so what matters is which names are in scope
// when it is made. That also makes the pass safe to run twice (it is idempotent on a sound query).
void ReorderInnerJoins(ibQuerySelect& s)
{
	if (s.m_joins.size() < 2)
		return;

	const auto nameOf = [](const ibQuerySource& source) -> ibString {
		if (!source.m_alias.IsEmpty())
			return source.m_alias;
		return source.m_name.empty() ? ibString() : source.m_name.back();
	};

	// The names a link mentions — qualified paths only, for the same reason LiftJoinConditions reads
	// only those: a bare column says nothing about which table it stands on, and this pass does not
	// resolve names. Walks the whole predicate, so `a.x = b.y AND a.z = c.w` names all three.
	std::function<void(const ibQueryAstExprPtr&, std::vector<ibString>&)> mentions =
		[&mentions](const ibQueryAstExprPtr& e, std::vector<ibString>& out) {
		if (!e)
			return;
		if (e->m_kind == ibQueryAstExprKind::Column && e->m_path.size() >= 2)
			out.push_back(e->m_path.front());
		mentions(e->m_arg, out);  mentions(e->m_lhs, out);  mentions(e->m_rhs, out);
		mentions(e->m_low, out);  mentions(e->m_high, out); mentions(e->m_else, out);
		for (const ibQueryAstExprPtr& item : e->m_list) mentions(item, out);
		for (const auto& branch : e->m_cases) { mentions(branch.first, out); mentions(branch.second, out); }
		// A nested SELECT has its own scope — the names inside it say nothing about THIS query's order.
	};

	std::vector<ibQueryAstJoin> out;
	out.reserve(s.m_joins.size());

	std::vector<ibString> inScope;
	inScope.push_back(nameOf(s.m_from));

	size_t i = 0;
	while (i < s.m_joins.size()) {
		// An OUTER join is a fence: everything before it is settled, it stays where it is.
		if (s.m_joins[i].m_kind != ibQueryJoinKindAst::Inner) {
			inScope.push_back(nameOf(s.m_joins[i].m_source));
			out.push_back(s.m_joins[i]);
			++i;
			continue;
		}

		// The run of consecutive INNER joins starting here.
		size_t end = i;
		while (end < s.m_joins.size() && s.m_joins[end].m_kind == ibQueryJoinKindAst::Inner)
			++end;

		std::vector<ibQueryAstJoin> pending(s.m_joins.begin() + i, s.m_joins.begin() + end);
		while (!pending.empty()) {
			size_t pick = pending.size();   // none
			for (size_t k = 0; k < pending.size(); ++k) {
				std::vector<ibString> named;
				mentions(pending[k].m_on, named);
				const ibString own = nameOf(pending[k].m_source);
				bool satisfied = true;
				for (const ibString& n : named) {
					if (n.IsSameAs(own, false))
						continue;
					bool known = false;
					for (const ibString& have : inScope)
						if (have.IsSameAs(n, false)) { known = true; break; }
					if (!known) { satisfied = false; break; }
				}
				if (satisfied) { pick = k; break; }
			}
			if (pick == pending.size()) {
				// A cycle, or a link naming something outside this query. Leave the remainder as
				// written — the complaint belongs to the check, with the author's own order in it.
				for (const ibQueryAstJoin& rest : pending) {
					inScope.push_back(nameOf(rest.m_source));
					out.push_back(rest);
				}
				break;
			}
			inScope.push_back(nameOf(pending[pick].m_source));
			out.push_back(pending[pick]);
			pending.erase(pending.begin() + pick);
		}
		i = end;
	}

	s.m_joins.swap(out);
}

// ⭐ ALLOWED IS SAID ONCE, FOR THE WHOLE STATEMENT (2026-11-24): every read nested in it is read under it — a FROM's
// or a JOIN's nested query, a union's branch, an IN (SELECT …) wherever it stands. Handed down HERE, on the
// clone every lowering reads, so no road of them is told apart: each read its own word, and a refused table inside
// `SELECT ALLOWED … WHERE x IN (SELECT … FROM it)` refused the whole query. A nested query that says it where the outer
// does not keeps it as said.
void PassAllowedDown(ibQuerySelect& s)
{
	const auto allowed = [](ibQuerySelect& nested) { nested.m_allowed = true; };
	if (s.m_from.m_subquery) allowed(*s.m_from.m_subquery);
	for (ibQueryAstJoin& j : s.m_joins)
		if (j.m_source.m_subquery) allowed(*j.m_source.m_subquery);
	for (const std::shared_ptr<ibQuerySelect>& u : s.m_unions)
		allowed(*u);
	WalkInSubqueries(s, allowed);
}

// ⭐⭐ A WINDOW GOES THROUGH ITS ROWS IN THE ORDER A SORT BY ITS KEY GIVES. `ORDER BY D.Ref` of a query sorts documents by their date;
// the same words inside an OVER went to the server as the bare key, and a running total walked the documents in the order
// they were entered: lots written off by a cost of their own came out wrong in 464 figures of an application, the day one
// invoice was entered with an earlier date (2026-12-31). What the reference is sorted by is written before it, as the author would
// write it, and a walk among those is read with the rows (WindowReadsAWalk). Rows of one reference stay one another's
// peers: it settles every field before it.
void SpellWindowOrder(const ibQuerySelect& s, const ibQueryAstExprPtr& e, const ibQueryRewrite::ibAsks& asks)
{
	if (!e)
		return;
	if (e->m_over) {
		std::vector<ibQueryOrderItem> keys;
		for (const ibQueryOrderItem& item : e->m_over->m_orderBy) {
			if (item.m_expr && item.m_expr->m_kind == ibQueryAstExprKind::Column)
				for (const ibQueryAstExprPtr& by : asks.m_sortedBy(s, *item.m_expr)) {
					const ibString written = ibRenderQueryExpr(*by);
					if (std::any_of(keys.begin(), keys.end(), [&written](const ibQueryOrderItem& key) { return ibRenderQueryExpr(*key.m_expr) == written; }))
						continue;   // the author's word, or this pass's over a query nested in this one
					ibQueryOrderItem key = item;
					key.m_expr = by;
					keys.push_back(key);
				}
			keys.push_back(item);
		}
		e->m_over->m_orderBy = std::move(keys);
	}
	ibQueryForEachOperand(*e, [&s, &asks](const ibQueryAstExprPtr& operand) { SpellWindowOrder(s, operand, asks); });
}

// ⭐⭐ TWO REFERENCES ARE PUT IN ORDER AS A SORT PUTS THEM: documents by their date, items by their description, and of one
// date by the reference itself — what `ORDER BY`, a window and a comparison with a parameter go by. A field against a field was
// compared by the bare keys, which are in no order at all: `B.Ref < A.Ref` gave 9 839 pairs of documents where 20 100 stand
// before one another, with nothing said (2026-12-31).
//
// Written before the comparison as an author would write it, `B.Date < A.Date OR (B.Date = A.Date AND B.Ref < A.Ref)` — and what
// is written so already, by an author or by this pass over a query nested in this one, is left as it is. A term of a link is
// one comparison of its two sides, which an outer join takes and an OR it does not: it is written as two rows compared,
// `(B.Date, B.Ref) < (A.Date, A.Ref)` (keyPart, queryLowering.cpp).
ibQueryAstExprPtr ComparedInTurn(const ibQuerySelect& s, const ibQueryAstExprPtr& e, const ibQueryRewrite::ibAsks& asks, bool asRows)
{
	const bool ordered = e->m_kind == ibQueryAstExprKind::Compare && e->m_cmp != ibQueryCompareOp::Eq && e->m_cmp != ibQueryCompareOp::Ne
		&& e->m_lhs && e->m_rhs && e->m_lhs->m_kind == ibQueryAstExprKind::Column && e->m_rhs->m_kind == ibQueryAstExprKind::Column;
	if (!ordered)
		return e;
	const std::vector<std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>> before = asks.m_comparedBy(s, *e->m_lhs, *e->m_rhs);
	if (before.empty())
		return e;
	// …of nodes of its own: a side is said twice, and a pass that renames a field in place (OntoRows) carried the node they shared a
	// second time, as a field of the rows it had just made.
	const auto compared = [&e](ibQueryCompareOp op, const ibQueryAstExprPtr& lhs, const ibQueryAstExprPtr& rhs) {
		const ibQueryAstExprPtr made = ibQueryAstExpr::Make(ibQueryAstExprKind::Compare);
		made->m_cmp = op;
		made->m_lhs = CloneExpr(lhs);
		made->m_rhs = CloneExpr(rhs);
		made->m_line = e->m_line;
		made->m_col = e->m_col;
		return made;
	};
	if (asRows) {
		const ibQueryAstExprPtr lhs = ibQueryAstExpr::Make(ibQueryAstExprKind::Row), rhs = ibQueryAstExpr::Make(ibQueryAstExprKind::Row);
		for (const auto& [left, right] : before) {
			lhs->m_args.push_back(left);
			rhs->m_args.push_back(right);
		}
		lhs->m_args.push_back(e->m_lhs);
		rhs->m_args.push_back(e->m_rhs);
		return compared(e->m_cmp, lhs, rhs);
	}
	const ibQueryCompareOp strictOp = e->m_cmp == ibQueryCompareOp::Lt || e->m_cmp == ibQueryCompareOp::Le ? ibQueryCompareOp::Lt : ibQueryCompareOp::Gt;
	ibQueryAstExprPtr decided = e;
	for (auto by = before.rbegin(); by != before.rend(); ++by) {
		const ibQueryAstExprPtr either = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		either->m_isOr = true;
		either->m_lhs = compared(strictOp, by->first, by->second);
		either->m_rhs = ibQueryFoldAnd({ compared(ibQueryCompareOp::Eq, by->first, by->second), decided });
		decided = either;
	}
	return decided;
}

void CompareInOrder(const ibQuerySelect& s, ibQueryAstExprPtr& e, const ibQueryRewrite::ibAsks& asks, bool isLink = false)
{
	if (!e)
		return;
	if (e->m_kind == ibQueryAstExprKind::Logical && !e->m_isOr) {   // its terms are the link's as well
		CompareInOrder(s, e->m_lhs, asks, isLink);
		CompareInOrder(s, e->m_rhs, asks, isLink);
		return;
	}
	if (e->m_kind == ibQueryAstExprKind::Logical) {   // written in turn already: the comparison it ends with says how
		ibQueryAstExprPtr last = e;
		while (last && last->m_kind == ibQueryAstExprKind::Logical && last->m_isOr && last->m_rhs
			&& last->m_rhs->m_kind == ibQueryAstExprKind::Logical && !last->m_rhs->m_isOr)
			last = last->m_rhs->m_rhs;
		if (last && last != e && last->m_kind == ibQueryAstExprKind::Compare
			&& ibRenderQueryExpr(*ComparedInTurn(s, last, asks, false)) == ibRenderQueryExpr(*e))
			return;
	}
	if (e->m_kind == ibQueryAstExprKind::Compare) {
		const ibQueryAstExprPtr inTurn = ComparedInTurn(s, e, asks, isLink);
		if (inTurn != e) {
			e = inTurn;
			return;
		}
	}
	ibQueryForEachOperand(*e, [&s, &asks](ibQueryAstExprPtr& operand) { CompareInOrder(s, operand, asks); });
}

// …of a select's own clauses. What a group publishes is compared by its keys, and the date of a document is none of them: of a grouped
// select only what its folds are taken over reads the rows.
void CompareInOrder(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	const std::function<void(ibQueryAstExprPtr&)> overRows = [&](ibQueryAstExprPtr& e) {
		if (!e)
			return;
		if (s.m_groupBy.empty() || (e->m_kind == ibQueryAstExprKind::Func && !e->m_over))
			CompareInOrder(s, e, asks);
		else
			ibQueryForEachOperand(*e, overRows);
	};
	CompareInOrder(s, s.m_where, asks);
	for (ibQueryAstJoin& j : s.m_joins)
		CompareInOrder(s, j.m_on, asks, /*isLink*/true);
	for (ibQueryAstExprPtr& g : s.m_groupBy)
		CompareInOrder(s, g, asks);
	for (ibQueryProjection& p : s.m_projections)
		overRows(p.m_expr);
	overRows(s.m_having);
	for (ibQueryOrderItem& o : s.m_orderBy)
		overRows(o.m_expr);
}

// ⭐ RECORDAUTONUMBER() NUMBERS THE ROWS AS THEY ARE SHOWN: with no field of its own it goes by the statement's ORDER BY, an
// output named there read as what it is made of. An item that is itself worked out over the finished rows says nothing to a number of them.
void NumberByTheOrder(const ibQuerySelect& s, const ibQueryAstExprPtr& e)
{
	if (!e)
		return;
	if (e->m_kind == ibQueryAstExprKind::Func && e->m_func == ibQueryKeyword::RecordAutoNumber && e->m_over && e->m_over->m_orderBy.empty())
		for (const ibQueryOrderItem& item : s.m_orderBy) {
			// …a figure named by its output as well, which a sort of the statement reads by that name.
			const ibQueryProjection* const output = ibQueryFindOutput(s, item.m_expr);
			const ibQueryAstExprPtr by = output != nullptr && item.m_expr->m_path.size() == 1 ? output->m_expr : ibQuerySortTarget(s, item.m_expr);
			if (!by || IsWindowedCall(*by) || ComputesOverAWindow(by))
				continue;
			ibQueryOrderItem key = item;
			key.m_expr = CloneExpr(by);
			e->m_over->m_orderBy.push_back(key);
		}
	ibQueryForEachOperand(*e, [&s](const ibQueryAstExprPtr& operand) { NumberByTheOrder(s, operand); });
}

// ⭐⭐ OF A QUERY THAT GROUPS, A WINDOW'S ROWS ARE ITS GROUPS: the place of a buyer by the sum of what they bought, its share of all the
// sums. So the groups are made one level down, every figure and every key of them a field, and the window is computed over those as
// over any rows - what is written by hand without `RANK(SUM(Amount) DESC)`. Before every other rule: the level below is a select like
// any other, and the conditions are its own.
void ReadGroupsOneLevelDown(ibQuerySelect& s)
{
	const auto hasWindow = [](const ibQueryAstExprPtr& e) { return e && (IsWindowedCall(*e) || ComputesOverAWindow(e)); };
	if (s.m_hasTotals   // …whose select is read one level down by them already
	    || (std::none_of(s.m_projections.begin(), s.m_projections.end(), [&](const ibQueryProjection& p) { return hasWindow(p.m_expr); })
	        && std::none_of(s.m_orderBy.begin(), s.m_orderBy.end(), [&](const ibQueryOrderItem& o) { return hasWindow(o.m_expr); })))
		return;
	if (s.m_groupBy.empty() && !ibQueryFoldsRows(s))
		return;

	const auto inner = std::make_shared<ibQuerySelect>();
	inner->m_allowed = s.m_allowed;
	inner->m_from    = s.m_from;
	inner->m_joins   = s.m_joins;
	inner->m_where   = s.m_where;
	inner->m_groupBy = s.m_groupBy;
	inner->m_having  = s.m_having;
	ibRowsOneLevelDown groups{ *inner, ibT("q_groups") };

	std::vector<ibString> keys;
	for (const ibQueryAstExprPtr& key : s.m_groupBy)
		keys.push_back(ibRenderQueryExpr(*key));
	const std::function<void(const ibQueryAstExprPtr&)> read = [&](const ibQueryAstExprPtr& e) {
		if (!e)
			return;
		const bool isFold = e->m_kind == ibQueryAstExprKind::Func && !e->m_over && ibIsAggregateKeyword(e->m_func);
		if (isFold || e->m_kind == ibQueryAstExprKind::Column
		    || std::find(keys.begin(), keys.end(), ibRenderQueryExpr(*e)) != keys.end()) {
			groups.Carry(*e);
			return;
		}
		ibQueryForEachOperand(*e, read);
		if (e->m_over) {
			for (const ibQueryAstExprPtr& field : e->m_over->m_partitionBy) read(field);
			for (const ibQueryOrderItem& item : e->m_over->m_orderBy)       read(item.m_expr);
		}
	};
	// The outputs keep their names, and the order that goes by one of them keeps it.
	std::vector<ibQueryAstExprPtr> sorts;
	for (ibQueryProjection& p : s.m_projections)
		p.m_alias = ibQueryOutputName(p);
	for (const ibQueryOrderItem& o : s.m_orderBy)
		if (ibQueryFindOutput(s, o.m_expr) == nullptr)
			sorts.push_back(o.m_expr);
	for (const ibQueryProjection& p : s.m_projections)
		read(p.m_expr);
	for (const ibQueryAstExprPtr& sort : sorts)
		read(sort);

	s.m_from = ibQuerySource();
	s.m_from.m_subquery = inner;
	s.m_from.m_ownRows  = true;
	s.m_from.m_alias    = groups.m_alias;
	s.m_joins.clear();
	s.m_where = nullptr;
	s.m_groupBy.clear();
	s.m_having = nullptr;
	s.m_allowed = false;
	ibJournalInfo(ibT("query.rewrite"), ibT("the groups are read one level down for the windows over them"));
}

void RewriteSelectInPlace(ibQuerySelect& s, const ibQueryRewrite::ibAsks& asks)
{
	const auto nested = [&asks](ibQuerySelect& select) { RewriteSelectInPlace(select, asks); };
	// An order written after a UNION is the whole of it, and a branch numbers its own rows.
	if (s.m_unions.empty())
		for (const ibQueryProjection& p : s.m_projections)
			NumberByTheOrder(s, p.m_expr);
	ReadGroupsOneLevelDown(s);
	// Its ALLOWED to its nested reads before they are rewritten — so theirs reach their own.
	if (s.m_allowed)
		PassAllowedDown(s);
	// …and its conditions to the nested query it reads, so that query's rules place them as its own (rule 2b).
	PassConditionsDown(s, asks);

	// Children first: a flattenable child collapses before the parent looks at it.
	if (s.m_from.m_subquery) nested(*s.m_from.m_subquery);
	for (ibQueryAstJoin& j : s.m_joins)
		if (j.m_source.m_subquery) nested(*j.m_source.m_subquery);
	for (const std::shared_ptr<ibQuerySelect>& u : s.m_unions)
		nested(*u);
	WalkInSubqueries(s, nested);   // IN (SELECT …) — own scope

	// Before every rule over its own clauses: each of them reads the field as the question it is.
	SpellPresentationFields(s);

	// Before the WHERE is normalized, so what an INNER join's ON filtered is normalized with it.
	MoveJoinFiltersToWhere(s);

	if (s.m_where)
		s.m_where = NormalizeNeg(CaseComparedWithTrue(s.m_where));
	// A HAVING is a condition tree like any other and gets the same normalization — it can now be
	// MOVED into WHERE, and arriving there un-normalized would deny it the flat-AND road.
	if (s.m_having)
		s.m_having = NormalizeNeg(s.m_having);

	// ⭐ OUTSIDE THE WHERE BRANCH, because the rule is about BOTH filters. Standing inside it, a
	// query carrying only a HAVING was never sorted at all — so `GROUP BY Goods HAVING Goods = &G`
	// still reached the lowering as a HAVING and came back as "HAVING must compare an aggregate
	// function to a value". The rule read both clauses; its caller only asked when one of them
	// existed, which is the same defect one level up.
	SortConditionsByFold(s);

	// AFTER the sort (a fold belongs in HAVING and is nobody's join key; a key condition that just
	// arrived from HAVING may well BE a link) and BEFORE FlattenFrom, which may bring a subquery's
	// own joins up into this list.
	if (s.m_where)
		LiftJoinConditions(s);

	// AFTER the lift, because a term moved into an empty ON changes which tables that link names —
	// and therefore where it may stand.
	ReorderInnerJoins(s);

	FlattenFrom(s, asks);

	// …and before the rows are read one level down, which a walk it writes asks for.
	if (asks.m_sortedBy) {
		for (const ibQueryProjection& p : s.m_projections)
			SpellWindowOrder(s, p.m_expr, asks);
		for (const ibQueryOrderItem& o : s.m_orderBy)
			SpellWindowOrder(s, o.m_expr, asks);
	}
	if (asks.m_comparedBy)
		CompareInOrder(s, asks);

	// AFTER the flattening, over the links as they finally stand — a flattened nested query brought its joins up.
	ReadLinkedWalksOneLevelDown(s, asks);

	// LAST: over the WHERE as it finally stands — a flattened nested query brought its own conditions up with it.
	ReadRowsOneLevelDown(s, asks);
}

} // namespace

//////////////////////////////////////////////////////////////////////
// ibQueryRewrite
//////////////////////////////////////////////////////////////////////

ibQuerySelectPtr ibQueryRewrite::Rewrite(const ibQuerySelect& ast, const ibAsks& asks)
{
	ibQuerySelectPtr clone = CloneSelect(ast);
	RewriteSelectInPlace(*clone, asks);
	return clone;
}

// ⭐⭐ THE PLACEMENT — see the header. `LINK` declares relations as a SET; a query needs a TREE, and
// working the tree out is this function's whole job. It answers for every reader of it: the package
// running, the COMPOSER writing its settings over a linked package as text, and the constructor.
ibQueryRewrite::ibQueryFromTree ibQueryRewrite::PlacePackageLinks(
	const std::vector<ibQueryPackageLink>& links, const std::vector<ibString>& declared)
{
	ibQueryFromTree tree;

	const auto refuse = [](const ibString& why) { throw ibQueryRefusal(0, 0, ibString::Format(_("Query: %s"), why)); };
	auto isDeclared = [&declared](const ibString& name) {
		for (const ibString& had : declared)
			if (had.IsSameAs(name, false))
				return true;
		return false;
	};

	// A HALF-FILLED ROW SAYS NOTHING YET — the author opened it and has not written it, which is
	// an ordinary state of the window and not a mistake.
	//
	// ⚠ A NAME THIS PACKAGE DOES NOT DECLARE IS A MISTAKE, and it is said out loud: skipping it
	// quietly runs a DIFFERENT query — one link fewer — and hands back numbers nobody can explain.
	std::vector<const ibQueryPackageLink*> pending;
	for (const ibQueryPackageLink& link : links) {
		if (link.m_left.IsEmpty() || link.m_right.IsEmpty() || !link.m_on)
			continue;
		for (const ibString& side : { link.m_left, link.m_right })
			if (!isDeclared(side))
				refuse(ibString::Format(
					_("the link names '%s', which is not a result this package names"), side));
		pending.push_back(&link);
	}
	if (pending.empty())
		return tree;

	std::vector<ibString> present;
	auto reads = [&present](const ibString& name) {
		for (const ibString& had : present)
			if (had.IsSameAs(name, false))
				return true;
		return false;
	};

	// THE LINKS ARE A GRAPH, NOT A LIST, so they are placed until nothing else can be placed —
	// not in one pass down the vector. Written in any order, `[A-B, C-D, B-C]` is one chain; a
	// single pass drops the middle link (neither side placed yet when it is read) and D never
	// enters the query at all, silently.
	while (!pending.empty()) {
		bool placed = false;
		for (size_t i = 0; i < pending.size(); ) {
			const ibQueryPackageLink& link = *pending[i];

			if (present.empty()) {
				tree.m_head = link.m_left;
				present.push_back(link.m_left);
			}
			const bool hasLeft  = reads(link.m_left);
			const bool hasRight = reads(link.m_right);

			if (!hasLeft && !hasRight) { ++i; continue; }   // nothing to hang it off YET

			// ⭐ BOTH SIDES ALREADY IN — this is a SECOND condition between two selections that
			// are already joined, and it must not be dropped: dropping it widens the result by
			// exactly the rows the author wrote it to exclude. It is ANDed into the step that
			// brought the later of them in.
			if (hasLeft && hasRight) {
				for (ibQueryJoinStep& step : tree.m_steps) {
					if (!step.m_name.IsSameAs(link.m_left, false) && !step.m_name.IsSameAs(link.m_right, false))
						continue;
					if (step.m_on) {
						ibQueryAstExprPtr both = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
						both->m_isOr = false;
						both->m_lhs  = step.m_on;
						both->m_rhs  = link.m_on;
						step.m_on    = both;
					}
					else {
						step.m_on = link.m_on;
					}
					break;
				}
				pending.erase(pending.begin() + i);
				placed = true;
				continue;
			}

			ibQueryJoinStep step;
			step.m_name = hasLeft ? link.m_right : link.m_left;
			step.m_kind = link.m_kind;
			// SHARED, not copied: whoever lowers this rewrites a deep clone of what it is given, so
			// nothing downstream can reach back into the author's link.
			step.m_on   = link.m_on;
			present.push_back(step.m_name);
			tree.m_steps.push_back(std::move(step));
			pending.erase(pending.begin() + i);
			placed = true;
		}

		// ⚠ NOTHING MOVED AND SOMETHING IS LEFT: what remains relates selections this query does
		// not reach — a second, disconnected group. Joining it in would be a cross product
		// nobody asked for, so the package says so instead.
		if (!placed) {
			refuse(ibString::Format(
				_("the link between '%s' and '%s' relates selections this package does not join to the rest"),
				pending.front()->m_left, pending.front()->m_right));
		}
	}
	return tree;
}

// Each reader is asked by the rule itself: in a copy of it the table stands as a nested query of its own outputs
// (`FROM (SELECT Item AS Item, … FROM T) AS T`), and what the rule leaves in that query's WHERE is what this reader puts
// on the rows, said over the outputs. What every reader puts goes into the statement that makes them the same way. From
// the last statement back, so a table made from another hands on what it was given.
ibQueryPackage ibQueryRewrite::PassConditionsDown(const ibQueryPackage& package, const ibAsks& asks)
{
	ibQueryPackage passed = package;
	const auto nameOf = [](const ibQueryAstStatement& statement) {
		return !statement.m_select ? ibString()
			: statement.m_select->m_intoTemp.IsEmpty() ? statement.m_select->m_ontoName : statement.m_select->m_intoTemp;
	};
	for (size_t at = passed.m_statements.size(); at-- > 0; ) {
		const ibQuerySelectPtr maker = passed.m_statements[at].m_select;
		const ibString name = nameOf(passed.m_statements[at]);
		if (name.IsEmpty() || maker->m_selectAll || maker->m_top > 0 || maker->m_hasTotals)
			continue;
		ibQuerySelect outputs;
		outputs.m_from.m_name = { name };
		bool addressed = true;
		for (const ibQueryProjection& p : maker->m_projections) {
			const ibString output = ibQueryOutputName(p);
			addressed = addressed && !p.m_star && output.CmpNoCase(name) != 0;
			if (output.IsEmpty())
				continue;   // nothing names it, so nothing filters by it
			ibQueryProjection field;
			field.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
			field.m_expr->m_path = { output };
			field.m_alias = output;
			outputs.m_projections.push_back(std::move(field));
		}

		std::vector<ibQueryAstExprPtr> common;
		bool readYet = false;
		for (size_t later = at + 1; addressed && later < passed.m_statements.size(); ++later) {
			const ibQueryAstStatement& statement = passed.m_statements[later];
			addressed = !statement.IsLock() && !statement.IsLink() && nameOf(statement).CmpNoCase(name) != 0;
			if (!addressed || !statement.m_select)
				continue;
			const ibQuerySelectPtr reader = CloneSelect(*statement.m_select);
			std::vector<ibQuerySource*> reads;
			ibQueryForEachSelect(*reader, [&](ibQuerySelect& s) {
				const auto take = [&](ibQuerySource& source) {
					if (!source.m_subquery && !source.m_parameter && source.m_name.size() == 1 && source.m_name[0].CmpNoCase(name) == 0)
						reads.push_back(&source);
				};
				take(s.m_from);
				for (ibQueryAstJoin& join : s.m_joins)
					take(join.m_source);
			});
			if (reads.empty())
				continue;
			for (ibQuerySource* source : reads) {
				source->m_alias = ibQuerySourceName(*source);
				source->m_name.clear();
				source->m_subquery = CloneSelect(outputs);
			}
			ibQueryForEachSelect(*reader, [&asks](ibQuerySelect& s) { ::PassConditionsDown(s, asks); });
			for (const ibQuerySource* source : reads) {
				std::vector<ibQueryAstExprPtr> put;
				ibQueryFlattenAnd(source->m_subquery->m_where, put);
				if (!readYet)
					common = put;
				else
					std::erase_if(common, [&put](const ibQueryAstExprPtr& term) {
						const ibString text = ibRenderQueryExpr(*term);
						return std::none_of(put.begin(), put.end(), [&text](const ibQueryAstExprPtr& e) { return ibRenderQueryExpr(*e) == text; });
					});
				readYet = true;
			}
		}
		// ⚠ A TABLE'S ROWS ARE READ OUT OF MEMORY, where a value that is missing is an empty one: `Warehouse <> &W` passes a
		// row the maker's LEFT JOIN padded, and the server, meeting a NULL there, does not (2026-12-22: eight rows of 564).
		// So into a table goes a test no empty value passes, or one of fields that are never missing — a table's own, with
		// no LEFT, RIGHT or FULL join and no nested query among the maker's sources, and no walk through a reference.
		if (!maker->m_intoTemp.IsEmpty()) {
			std::vector<const ibQuerySelect*> branches{ maker.get() };
			for (const std::shared_ptr<ibQuerySelect>& branch : maker->m_unions)
				branches.push_back(branch.get());
			const auto neverMissing = [&](const ibString& output) {
				for (const ibQuerySelect* branch : branches) {
					bool whole = !branch->m_from.m_subquery;
					std::vector<ibString> sources{ ibQuerySourceName(branch->m_from) };
					for (const ibQueryAstJoin& join : branch->m_joins) {
						whole = whole && join.m_kind == ibQueryJoinKindAst::Inner && !join.m_source.m_subquery;
						sources.push_back(ibQuerySourceName(join.m_source));
					}
					const auto isSource = [&sources](const ibString& word) {
						return std::any_of(sources.begin(), sources.end(), [&word](const ibString& s) { return s.CmpNoCase(word) == 0; });
					};
					for (size_t k = 0; k < maker->m_projections.size() && k < branch->m_projections.size(); ++k)
						if (ibQueryOutputName(maker->m_projections[k]).CmpNoCase(output) == 0) {
							const ibQueryAstExprPtr& e = branch->m_projections[k].m_expr;
							whole = whole && e && (e->m_kind == ibQueryAstExprKind::Column || e->m_kind == ibQueryAstExprKind::Func);
							WalkColumns(e, [&](ibQueryAstExpr& col) {
								whole = whole && !col.m_arg && (col.m_path.size() == 1 || (col.m_path.size() == 2 && isSource(col.m_path[0])));
							});
						}
					if (!whole)
						return false;
				}
				return true;
			};
			std::erase_if(common, [&](const ibQueryAstExprPtr& term) {
				if (ibQueryRejectsEmpty(term, asks))
					return false;
				bool whole = true;
				WalkColumns(term, [&](ibQueryAstExpr& col) { whole = whole && col.m_path.size() == 1 && neverMissing(col.m_path[0]); });
				return !whole;
			});
		}
		if (!addressed || common.empty())
			continue;

		ibQuerySelect over;
		over.m_from.m_alias = name;
		over.m_from.m_subquery = CloneSelect(*maker);
		over.m_from.m_subquery->m_intoTemp.Clear();
		over.m_where = ibQueryFoldAnd(common);
		::PassConditionsDown(over, asks);
		SortConditionsByFold(*over.m_from.m_subquery);   // a test of a figure is one on the groups
		for (const std::shared_ptr<ibQuerySelect>& branch : over.m_from.m_subquery->m_unions)
			SortConditionsByFold(*branch);
		over.m_from.m_subquery->m_intoTemp = maker->m_intoTemp;
		passed.m_statements[at].m_select = over.m_from.m_subquery;
	}
	return passed;
}

namespace {

// `TSelect` is the select as the walk hands it over, to read or to change.
template <class TSelect>
void EachSelectOf(TSelect& select, const std::function<void(TSelect&)>& visit);

template <class TSelect>
void EachSelectIn(const ibQueryAstExprPtr& e, const std::function<void(TSelect&)>& visit)
{
	if (!e)
		return;
	if (e->m_subquery)
		EachSelectOf<TSelect>(*e->m_subquery, visit);
	ibQueryForEachChild(static_cast<const ibQueryAstExpr&>(*e), [&visit](const ibQueryAstExprPtr& child) { EachSelectIn<TSelect>(child, visit); });
	if (e->m_over) {
		for (const ibQueryAstExprPtr& key : e->m_over->m_partitionBy) EachSelectIn<TSelect>(key, visit);
		for (const ibQueryOrderItem& item : e->m_over->m_orderBy)     EachSelectIn<TSelect>(item.m_expr, visit);
	}
}

template <class TSelect>
void EachSelectOf(TSelect& select, const std::function<void(TSelect&)>& visit)
{
	visit(select);
	const auto within = [&visit](const ibQueryAstExprPtr& e) { EachSelectIn<TSelect>(e, visit); };
	const auto source = [&](const ibQuerySource& s) {
		if (s.m_subquery) EachSelectOf<TSelect>(*s.m_subquery, visit);
		for (const ibQueryAstExprPtr& arg : s.m_args) within(arg);
	};
	source(select.m_from);
	for (const ibQueryAstJoin& join : select.m_joins) {
		source(join.m_source);
		within(join.m_on);
	}
	for (const ibQueryProjection& p : select.m_projections)          within(p.m_expr);
	within(select.m_where);
	within(select.m_filter);
	for (const ibQueryAstExprPtr& key : select.m_groupBy)            within(key);
	within(select.m_having);
	for (const ibQueryOrderItem& item : select.m_orderBy)            within(item.m_expr);
	for (const ibQueryTotalAggregate& t : select.m_totalsAggregates) within(t.m_expr);
	const auto levels = [&within](const std::vector<ibQueryTotalDim>& dims) {
		for (const ibQueryTotalDim& dim : dims)
			for (const ibQueryTotalField& field : dim.m_fields) within(field.m_expr);
	};
	levels(select.m_totalsBy);
	for (const ibQueryTotalSplit& split : select.m_totalsSplits) levels(split.m_levels);
	for (const std::shared_ptr<ibQuerySelect>& branch : select.m_unions) EachSelectOf<TSelect>(*branch, visit);
}

} // namespace

void ibQueryForEachSelect(ibQuerySelect& select, const std::function<void(ibQuerySelect&)>& visit)
{
	EachSelectOf(select, visit);
}

void ibQueryForEachSelect(const ibQuerySelect& select, const std::function<void(const ibQuerySelect&)>& visit)
{
	EachSelectOf(select, visit);
}

std::map<ibString, ibTypeDescription> ibQueryParameterTypesOfText(const ibString& text,
	const std::function<std::vector<ibQuerySourceParameter>(const ibQuerySource&)>& parametersOf)
{
	std::map<ibString, ibTypeDescription> types;
	try {
		const auto place = [&types](const ibString& name, const ibTypeDescription& type) {
			const auto [known, first] = types.emplace(name, type);
			if (!first && !(known->second == type))
				known->second = ibTypeDescription();
		};
		const auto read = [&](const ibQuerySource& source) {
			if (source.m_parameter)   // `FROM &Goods` — the parameter is the table read
				place(source.m_name.front(), ibTypeDescription(g_valueTableCLSID));
			if (source.m_args.empty())
				return;
			const std::vector<ibQuerySourceParameter> declared = parametersOf(source);
			for (size_t i = 0; i < source.m_args.size() && i < declared.size(); ++i) {
				const ibQueryAstExprPtr& arg = source.m_args[i];
				if (!arg || arg->m_kind != ibQueryAstExprKind::Param || declared[i].m_condition || !declared[i].m_type.IsOk())
					continue;
				place(arg->m_paramName, declared[i].m_type);
			}
		};
		const ibQueryPackage package = ibQueryParser().ParsePackage(text);
		for (const ibQueryAstStatement& statement : package.m_statements)
			if (statement.m_select)
				ibQueryForEachSelect(*statement.m_select, [&read](ibQuerySelect& select) {
					read(select.m_from);
					for (const ibQueryAstJoin& join : select.m_joins)
						read(join.m_source);
				});
	}
	catch (const ibCoreException&) {   // half-typed text says nothing yet, as with its fields
		types.clear();
	}
	return types;
}

// The clone WITHOUT the rules — see the header. Same walker, so a copy can never drift from what
// the pass considers a complete tree.
ibQuerySelectPtr ibQueryRewrite::Clone(const ibQuerySelect& ast)
{
	return CloneSelect(ast);
}

ibQuerySelectPtr ibQueryRewrite::ReorderJoins(const ibQuerySelect& ast)
{
	ibQuerySelectPtr clone = CloneSelect(ast);
	ReorderInnerJoins(*clone);
	return clone;
}

ibQuerySelectPtr ibQueryRewrite::SpellPresentations(const ibQuerySelect& ast)
{
	ibQuerySelectPtr clone = CloneSelect(ast);
	SpellPresentationsInPlace(*clone);
	return clone;
}

bool ibQueryIsTrueLiteral(const ibQueryAstExprPtr& expr)
{
	return expr && expr->m_kind == ibQueryAstExprKind::Literal && expr->m_literal.GetBoolean();
}

void ibQueryFlattenAnd(const ibQueryAstExprPtr& expr, std::vector<ibQueryAstExprPtr>& out)
{
	if (!expr)
		return;
	// Anything that is not an AND is ONE condition — including an OR, which is a condition and not
	// a list of them. That is why an OR row shows in the constructor as a single (arbitrary) line.
	if (expr->m_kind == ibQueryAstExprKind::Logical && !expr->m_isOr) {
		ibQueryFlattenAnd(expr->m_lhs, out);
		ibQueryFlattenAnd(expr->m_rhs, out);
		return;
	}
	out.push_back(expr);
}

ibString ibQueryFieldsOf(const std::vector<ibQueryAstExprPtr>& terms, const ibQuerySelect& select)
{
	std::vector<ibString> fields;
	for (const ibQueryAstExprPtr& term : terms)
		WalkColumns(term, [&](ibQueryAstExpr& column) {
			ibString field;
			for (size_t i = column.m_path.size() > 1 && NamesASource(select, column.m_path[0]) ? 1 : 0; i < column.m_path.size(); ++i)
				field << (field.IsEmpty() ? ibT("") : ibT(".")) << column.m_path[i];
			if (!field.IsEmpty() && std::find(fields.begin(), fields.end(), field) == fields.end())
				fields.push_back(field);
		});
	ibString said;
	for (const ibString& field : fields)
		said << (said.IsEmpty() ? ibT("") : ibT(", ")) << field;
	return said;
}

bool ibQueryRejectsEmpty(const ibQueryAstExprPtr& term, const ibQueryRewrite::ibAsks& asks)
{
	const auto given = [&asks](const ibQueryAstExprPtr& e) { return IsKnownBeforeRows(e) && asks.m_hasValue && asks.m_hasValue(*e); };
	const auto field = [](const ibQueryAstExprPtr& e) { return e && e->m_kind == ibQueryAstExprKind::Column && !e->m_arg; };
	if (!term)
		return false;
	if (term->m_kind == ibQueryAstExprKind::Compare && term->m_cmp == ibQueryCompareOp::Eq)
		return (field(term->m_lhs) && given(term->m_rhs)) || (field(term->m_rhs) && given(term->m_lhs));
	return term->m_kind == ibQueryAstExprKind::In && !term->m_negated && field(term->m_lhs) && !term->m_list.empty()
	    && std::all_of(term->m_list.begin(), term->m_list.end(), given);
}

std::vector<std::pair<std::vector<ibString>, ibString>> ibQueryEquatedFields(const ibQuerySelect& select, const ibQuerySource& source)
{
	std::vector<std::pair<std::vector<ibString>, ibString>> equal;
	const ibString name = ibQuerySourceName(source);
	const auto field = [](const ibQueryAstExprPtr& e) {
		return e && e->m_kind == ibQueryAstExprKind::Column && !e->m_arg && e->m_path.size() == 2;
	};
	for (const ibQueryAstJoin& join : select.m_joins) {
		if (join.m_kind != ibQueryJoinKindAst::Inner && &join.m_source != &source)
			continue;
		std::vector<ibQueryAstExprPtr> terms;
		ibQueryFlattenAnd(join.m_on, terms);
		for (const ibQueryAstExprPtr& term : terms) {
			if (term->m_kind != ibQueryAstExprKind::Compare || term->m_cmp != ibQueryCompareOp::Eq
			    || !field(term->m_lhs) || !field(term->m_rhs))
				continue;
			const bool left  = term->m_lhs->m_path[0].CmpNoCase(name) == 0;
			const bool right = term->m_rhs->m_path[0].CmpNoCase(name) == 0;
			if (left != right)
				equal.emplace_back((left ? term->m_rhs : term->m_lhs)->m_path, (left ? term->m_lhs : term->m_rhs)->m_path[1]);
		}
	}
	return equal;
}

void ibQuerySortConditionsByFold(ibQuerySelect& select)
{
	SortConditionsByFold(select);
}

ibQueryAstExprPtr ibQueryFoldAnd(const std::vector<ibQueryAstExprPtr>& rows)
{
	ibQueryAstExprPtr folded;
	for (const ibQueryAstExprPtr& row : rows) {
		if (!row) continue;
		if (!folded) { folded = row; continue; }
		auto node = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		node->m_isOr = false;
		node->m_lhs = folded;
		node->m_rhs = row;
		folded = node;
	}
	return folded;
}

// ===========================================================================
//  NAMING — what the host calls when it ADDS, so CheckNames never has to refuse
// ===========================================================================

namespace {

// (The name a source answers to is ibQuerySourceName — queryRender.h, one answer for the whole
// product. It used to be written out here as well, and in six other places.)

// Does this segment name a SOURCE of the select, rather than open a walk?
bool NamesASource(const ibQuerySelect& select, const ibString& segment)
{
	if (ibQuerySourceName(select.m_from).IsSameAs(segment, false))
		return true;
	for (const ibQueryAstJoin& join : select.m_joins)
		if (ibQuerySourceName(join.m_source).IsSameAs(segment, false))
			return true;
	return false;
}

} // namespace

const ibQueryProjection* ibQueryFindOutput(const ibQuerySelect& select, const ibQueryAstExprPtr& written)
{
	if (!written || written->m_kind != ibQueryAstExprKind::Column || written->m_path.empty() || written->m_arg)
		return nullptr;
	if (written->m_path.size() > 1 && NamesASource(select, written->m_path.front()))
		return nullptr;
	for (const ibQueryProjection& p : select.m_projections)
		if (p.m_expr && !p.m_alias.IsEmpty() && p.m_alias.IsSameAs(written->m_path.front(), false))
			return &p;
	return nullptr;
}

ibQueryAstExprPtr ibQuerySortTarget(const ibQuerySelect& select, const ibQueryAstExprPtr& written)
{
	const ibQueryProjection* const output = ibQueryFindOutput(select, written);
	if (output == nullptr || ibQueryMentionsAggregate(output->m_expr))
		return written;
	if (written->m_path.size() == 1)
		return output->m_expr;
	if (output->m_expr->m_kind != ibQueryAstExprKind::Column)
		return written;   // computed: no field to walk on from
	const ibQueryAstExprPtr walk = std::make_shared<ibQueryAstExpr>(*output->m_expr);
	walk->m_path.insert(walk->m_path.end(), written->m_path.begin() + 1, written->m_path.end());
	walk->m_line = written->m_line;   // the diagnostics point at what was WRITTEN
	walk->m_col  = written->m_col;
	return walk;
}

ibString ibQueryProposedName(const ibQuerySelect& select, const ibQueryProjection& projection)
{
	if (!projection.m_alias.IsEmpty())
		return projection.m_alias;
	if (!projection.m_expr || projection.m_expr->m_kind != ibQueryAstExprKind::Column)
		return ibEmptyString;

	const std::vector<ibString>& path = projection.m_expr->m_path;
	if (path.empty())
		return ibEmptyString;

	// The qualifier goes; the walk stays. `Catalog1.Reference.PredefinedName` -> `ReferencePredefinedName`.
	const size_t first = (path.size() > 1 && NamesASource(select, path[0])) ? 1 : 0;

	// A legal identifier by construction: every segment already is one.
	ibString name;
	for (size_t i = first; i < path.size(); ++i)
		name += path[i];
	return name;
}

void ibQueryEnsureUniqueName(ibQuerySelect& select, ibQueryProjection& projection)
{
	auto taken = [&select, &projection](const ibString& name) {
		for (const ibQueryProjection& other : select.m_projections)
			if (&other != &projection && ibQueryProposedName(select, other).IsSameAs(name, false))
				return true;
		return false;
	};

	const ibString wanted = ibQueryProposedName(select, projection);
	if (wanted.IsEmpty()) {
		// The default NAME, not a default suffix: `Field` numbered from 1. The counter runs over
		// what is already there, exactly as the duplicate numbering below does, so the two cannot
		// hand out the same name.
		//
		// ⚠ AN IDENTIFIER, NOT A CAPTION — never translated: the query text is the language's, and a
		// Russian studio wrote `AS Поле1` into it (2026-12-16).
		for (unsigned int n = 1; ; ++n) {
			const ibString candidate = ibString::Format(ibT("Field%u"), n);
			if (!taken(candidate)) {
				projection.m_alias = candidate;
				return;
			}
		}
	}

	// ⚠ A NAME THAT IS NOT THE NATURAL ONE HAS TO BE WRITTEN DOWN.
	//
	// The natural name of a projection is the LEAF of its path (ibQueryOutputName) — that is what
	// the language reads it back by when no alias is given. For a WALK the leaf is the wrong word:
	// `Reference.PredefinedName` and `PredefinedName` are two different columns whose leaf is the
	// same, and leaving both unaliased makes the engine refuse the query for duplicate output names.
	//
	// So the walk's name is stored AS AN ALIAS even when nothing collides yet. Computing a name and
	// then not writing it was the whole defect: the query still said `Catalog1.Reference.PredefinedName`
	// with no alias, so everything downstream — the field map, the check, the result — went on calling
	// it `PredefinedName`.
	if (projection.m_alias.IsEmpty() && !ibQueryOutputName(projection).IsSameAs(wanted, false))
		projection.m_alias = wanted;

	if (!taken(wanted))
		return;

	for (unsigned int n = 1; ; ++n) {
		const ibString candidate = wanted + ibString::Format(ibT("%u"), n);
		if (!taken(candidate)) {
			projection.m_alias = candidate;
			return;
		}
	}
}

ibString ibQueryUniqueSourceAlias(const ibQuerySelect& select, const ibString& wanted,
                                  const ibQuerySource* except)
{
	if (wanted.IsEmpty())
		return wanted;

	std::vector<const ibQuerySource*> sources;
	sources.push_back(&select.m_from);
	for (const ibQueryAstJoin& join : select.m_joins)
		sources.push_back(&join.m_source);

	// THE NAME A SOURCE ANSWERS TO — its alias when it has one, else the last segment of its path.
	auto taken = [&sources, except](const ibString& name) {
		for (const ibQuerySource* source : sources) {
			if (source == nullptr || source == except)
				continue;
			if (ibQuerySourceName(*source).IsSameAs(name, false))
				return true;
		}
		return false;
	};

	if (!taken(wanted))
		return wanted;
	for (unsigned int n = 1; ; ++n) {
		const ibString candidate = wanted + ibString::Format(ibT("%u"), n);
		if (!taken(candidate))
			return candidate;
	}
}
