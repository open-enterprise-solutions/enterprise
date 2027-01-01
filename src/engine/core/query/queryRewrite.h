#ifndef __QUERY_REWRITE_H__
#define __QUERY_REWRITE_H__

// L4 — optimizer rewrite pass: rule-based, pure AST -> AST, no metadata, no database.
//
// Sits between the parser and the lowering. The lowering entries (ibQueryLowering::
// Execute / ExecuteTotals) run it on the parsed tree before resolving names, so BOTH
// L4 front-ends (text now, LINQ push-down later) inherit every rule. Rules are
// SEMANTICS-PRESERVING simplifications that widen the executable subset and push more
// of the query into one server-side SELECT:
//
//   1. Negation normalization — NOT is pushed down and absorbed:
//      NOT (a = b)  ->  a <> b        (and the other comparison inversions)
//      NOT NOT p    ->  p
//      NOT (p AND q) -> NOT p OR NOT q   (De Morgan; recursed until absorbed)
//      NOT (x LIKE / IN / IS NULL / BETWEEN …) -> the node's own negated flag
//      NOT col      ->  col = FALSE   (truthy boolean column; OES attributes hold
//                                      typed empties, never SQL NULL, so this is exact)
//      Payoff: a Not-free WHERE is far more often a FLAT AND-chain (IsFlatAndWhere),
//      which rides the door's verb conditions — each one handed to the source it names,
//      which a source computed in memory takes as a narrowing of its own.
//
//   2. FROM-subquery flattening — FROM (SELECT cols FROM X WHERE p) AS s WHERE q
//      becomes FROM X WHERE q' AND p, with s's output names substituted back to the
//      inner paths (an aliased dot-walk projection re-expands into a dot-walk).
//      Conservative: the inner SELECT must be a plain projection (no aggregates /
//      GROUP BY / HAVING / DISTINCT / JOIN / UNION / TOTALS / ORDER BY) and the outer
//      a single source. Payoff: the query runs as ONE server-side SELECT instead of
//      RAM-materialising the inner through ibSubqueryQueryable.
//
// The pass deep-clones the input — the cached parse on the Query value object is
// NEVER mutated (one parse feeds many executes). (docs/private/query-language-arc.md §23)

#include "queryAST.h"
#include "querySourceParameter.h"   // ibQuerySourceParameter — what a table's argument takes

#include <functional>
#include <map>
#include <utility>
#include <vector>

class CORE_API ibQueryRewrite
{
public:
	// WHAT THE PASS CANNOT KNOW BY ITSELF, asked of whoever runs the query (the lowering: the values given, the
	// application). Unset, the answer is no, and a rule that needs it leaves the query as written.
	struct ibAsks
	{
		std::function<bool(const ibQueryAstExpr&)> m_hasValue;   // a parameter or a constant: given, and not empty
		std::function<bool(const ibQuerySelect&)>  m_resolves;   // every name of this select stands for a field
		std::function<ibQuerySelectPtr(const ibQuerySelect&)> m_spelled;   // the select, its stars written out; null — not known
		// …and whether what an expression of it answers with takes several fields: a reference, a value of one of several types.
		std::function<bool(const ibQuerySelect&, const ibQueryAstExpr&)> m_isComposite;
		// …and what a reference is sorted by before it is sorted by itself: a document by its date, an item by its description.
		std::function<std::vector<ibQueryAstExprPtr>(const ibQuerySelect&, const ibQueryAstExpr&)> m_sortedBy;
		// …and what two references of it are put in order by before themselves, a pair after a pair: what each is sorted by.
		std::function<std::vector<std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>>(const ibQuerySelect&,
			const ibQueryAstExpr&, const ibQueryAstExpr&)> m_comparedBy;
		// …and told what was done with the query, a step a line — where somebody keeps its plan (ibQueryProfiler::AddPlanStep).
		std::function<void(const ibString& step)>  m_tell;
	};

	// Deep-clone + apply all rules (recursing into FROM/JOIN subqueries, UNION
	// branches, and IN (subquery) trees). Always returns a valid tree.
	static ibQuerySelectPtr Rewrite(const ibQuerySelect& ast, const ibAsks& asks = {});

	// ⭐⭐ THE READER'S CONDITIONS GO DOWN INTO A PACKAGE'S OWN STATEMENTS TOO (docs/private/query-builder.md § 4.2). A
	// temporary table (INTO) and a named result (ONTO) are what a nested query is, written apart: a condition every
	// reader puts on its rows is put where the rows are made, by the rule that takes one into a nested query. A result
	// a LOCK or a LINK stands after, or one that is made twice, is left as written, and so is one nobody reads.
	//
	// ⚠ For a caller whose results are read by this package ALONE (a composer): a script sees an INTO's row count and
	// is handed an ONTO's rows.
	static ibQueryPackage PassConditionsDown(const ibQueryPackage& package, const ibAsks& asks = {});

	// ⭐⭐ WHERE EACH LINKED SELECTION STANDS IN THE FINAL QUERY — the placement, and the ONE answer
	// to it. `LINK` declares relations as a SET, in whatever order they were written; what a query
	// needs is a FROM TREE, which is an order. Working that out twice — once to run the package,
	// once to write the composer's text over it — is two answers to a question with one right one,
	// and they would drift the first time either side learnt something (a second condition between
	// the same pair, say). The text alone answers it, so the constructor asks it with no lowering.
	//
	// `declared` — the names this package gave its results. A link naming anything else is refused
	// (ibQueryRefusal): skipping it quietly runs a DIFFERENT query, one link fewer, and hands back
	// numbers nobody can explain. A HALF-FILLED link is not an error — it is a row somebody opened in
	// the window and has not written — and it is left out.
	//
	// Empty head = nothing to place (no usable link).
	struct ibQueryJoinStep
	{
		ibString           m_name;   // the selection joined at this step
		ibQueryJoinKindAst m_kind = ibQueryJoinKindAst::Inner;
		ibQueryAstExprPtr  m_on;     // the condition, ANDed if two links relate the same pair
	};
	struct ibQueryFromTree
	{
		ibString              m_head;    // the selection the tree starts from
		std::vector<ibQueryJoinStep> m_steps;   // …and what hangs off it, in the order it must be written
	};
	static ibQueryFromTree PlacePackageLinks(const std::vector<ibQueryPackageLink>& links,
	                                  const std::vector<ibString>& declared);

	// THE DEEP CLONE ALONE, no rules applied. The pass already owns one (it has to: the cached
	// parse must never be mutated), and a caller that wants a COPY of a query — the constructor
	// duplicating a union branch — wants exactly that and emphatically not the rewriting. Running
	// Rewrite() for a copy would hand the author back a query rephrased behind their back.
	static ibQuerySelectPtr Clone(const ibQuerySelect& ast);

	// THE JOIN REORDER ALONE — a clone whose runs of INNER joins are ordered so every link stands on
	// tables already read, and nothing else touched. Rewrite() does this as one of its rules; this
	// door exists for the CHECK, which must judge the query that will RUN rather than the text as
	// typed. Without it the constructor reports a forward reference the execution never sees.
	// An OUTER join never moves and a cycle is left as written — see the pass for why.
	static ibQuerySelectPtr ReorderJoins(const ibQuerySelect& ast);

	// THE PRESENTATION FIELD SPELLED AS THE CALL ALONE — `T.Employee.Presentation` as `PRESENTATION(T.Employee)`, in a
	// clone and in its nested selects, nothing else touched. For the CHECK, as the reorder above: no table holds the
	// field, and judged as typed it is "unknown" to a query the execution runs.
	static ibQuerySelectPtr SpellPresentations(const ibQuerySelect& ast);
};

// A PREDICATE'S TOP-LEVEL `AND` CHAIN, AND ITS INVERSE. A WHERE is a LIST of conditions to whoever
// reads it — that is how the constructor shows it, how one broken link is dropped without losing
// the rest, and how the lowering decides a filter is flat enough to push down.
//
// Written out three times before this (the conditions model, the constructor, the lowering), which
// is three chances for "what counts as one condition" to drift apart.
CORE_API void ibQueryFlattenAnd(const ibQueryAstExprPtr& expr, std::vector<ibQueryAstExprPtr>& out);
CORE_API ibQueryAstExprPtr ibQueryFoldAnd(const std::vector<ibQueryAstExprPtr>& rows);

// THE FIELDS A CONDITION IS ABOUT, as a person reads them — `Department.Code, Amount`, each once: what a step of a query's
// plan calls a filter by. Without the source of `select` they are written after.
CORE_API ibString ibQueryFieldsOf(const std::vector<ibQueryAstExprPtr>& terms, const ibQuerySelect& select);

// WHETHER A CONDITION MAY BE SAID OF A TABLE BEFORE A JOIN AS WELL — two facts, asked by the rule that takes one into a
// nested query (PassConditionsDown) and by the lowering that takes one into a virtual table (ResolveSource).
// No empty value passes the term, and no missing one: a field is one of named values, none of them empty (m_hasValue).
CORE_API bool ibQueryRejectsEmpty(const ibQueryAstExprPtr& term, const ibQueryRewrite::ibAsks& asks);
// The other sources' fields the ONs of `select` equate with fields of `source` — `G.Ref` -> `Item`: the ON that brings it
// in, and every INNER join's that names it.
CORE_API std::vector<std::pair<std::vector<ibString>, ibString>> ibQueryEquatedFields(const ibQuerySelect& select, const ibQuerySource& source);

// EVERY SELECT OF A SELECT, itself first: its nested tables, its UNION's branches, and those standing in an expression
// (`IN (SELECT …)`), however deep. As ibQueryForEachChild is the one walk of an expression.
CORE_API void ibQueryForEachSelect(ibQuerySelect& select, const std::function<void(ibQuerySelect&)>& visit);
CORE_API void ibQueryForEachSelect(const ibQuerySelect& select, const std::function<void(const ibQuerySelect&)>& visit);

// THE TYPE A PARAMETER'S PLACE GIVES IT, by the parameter's name: one that stands as a table's argument is of the
// argument's type — a period, a periodicity (`Turnovers(&From, &To, &Periodicity)`, ibQuerySourceParameter::m_type). One
// that stands in places of different types is given none. Text that does not parse gives none. What a table's arguments
// are is the application's to say: `parametersOf` answers it for a source.
CORE_API std::map<ibString, ibTypeDescription> ibQueryParameterTypesOfText(const ibString& text,
	const std::function<std::vector<ibQuerySourceParameter>(const ibQuerySource&)>& parametersOf);

// A CONDITION RUNS WHERE THE VALUE IT NAMES EXISTS — deal the AND-terms of WHERE and HAVING back
// out by what each one needs, in place. A term that mentions an aggregate becomes a HAVING wherever
// it was written; a term over a group key becomes a WHERE, for the same reason read the other way
// (filtering on a key before the fold removes exactly the same groups — a key cannot vary inside
// its group). An `OR` across the two kinds is left whole (splitting it would change which rows
// survive).
//
// ⚠ PUBLIC BECAUSE THE WINDOW HAS TO SEE IT HAPPEN. `Rewrite` applies this on a CLONE at execution
// time, which is right for a query typed by hand and wrong for one being BUILT: the constructor
// shows the author's own AST, so the condition it had just written stayed visibly in WHERE while
// the engine quietly ran it as HAVING. A window that shows a different query from the one that runs
// teaches people to distrust it. Same rule, one spelling, applied by whoever holds the AST.
CORE_API void ibQuerySortConditionsByFold(ibQuerySelect& select);

// …AND THE QUESTION THAT RULE TURNS ON: does this expression FOLD — is an aggregate call anywhere
// inside it (a nested SELECT excepted, it folds its own rows)?
//
// Public because the rule above is not its only reader. The LOWERING asks the same thing of a
// PROJECTION: a computed column built from group keys (`ISNULL(Balance, 0)`) IS a group key and
// groups by itself, while one built from the fold (`ISNULL(SUM(Qty), 0)`) can only be evaluated
// after it. Different decisions, one fact about the tree — kept in one place for the reason
// ibQueryFlattenAnd's note gives.
CORE_API bool ibQueryMentionsAggregate(const ibQueryAstExprPtr& expr);

// …AND THE CALLS THEMSELVES, one by one: `SUM(a) * 100 / SUM(a) OVER Item` holds two. What stands inside a call is its argument and no
// call of this expression.
template <class Fn>
void ibQueryForEachCall(const ibQueryAstExprPtr& expr, Fn visit)
{
	if (!expr)
		return;
	if (expr->m_kind == ibQueryAstExprKind::Func)
		visit(expr);
	else
		ibQueryForEachChild(std::as_const(*expr), [&visit](const ibQueryAstExprPtr& child) { ibQueryForEachCall<Fn&>(child, visit); });
}

// DOES THE SELECT FOLD ITS ROWS — an aggregate among its outputs or in its HAVING, a window's own fields included:
// `RANK(SUM(Amount) DESC)` is the place of a group. What its GROUP BY says is the caller's to read beside it.
CORE_API bool ibQueryFoldsRows(const ibQuerySelect& select);

// ⭐ WHICH COLUMNS A PROJECTION FOLDS, AND WHICH IT READS FREE — one walk, both halves of the grouping rule: a column
// under a GROUP aggregate is accounted for, a column outside every aggregate has to be a group key. The lowering asks
// it to refuse (CheckNames) and to complete a grouping (UngroupedProjections); the constructor asks it what not to
// offer — the desktop's and the thin client's, so it is written here, once.
//   · a WINDOW aggregate (`SUM(x) OVER Item`) folds nothing, and its fields and its order obey the same rule;
//   · `groupedExprs` — the COMPUTED group keys, as the text the execution matches them by: a subtree that is one reads
//     nothing free (`BEGINOFPERIOD(Date, Month)` grouped fixes `Date` for its group).
CORE_API void ibQueryCollectFoldedAndFree(const ibQueryAstExprPtr& expr, bool insideAggregate,
	std::vector<ibQueryAstExprPtr>& folded, std::vector<ibQueryAstExprPtr>& free,
	const std::vector<ibString>* groupedExprs = nullptr);
// A COLUMN NODE STANDING ON ITS OWN — a path the caller can resolve and report without holding the projection alive.
CORE_API ibQueryAstExprPtr ibQueryColumnCopy(const ibQueryAstExpr& column);
// THE COLUMNS A SELECT ALREADY FOLDS — those inside a GROUP aggregate, each a column of its own. They are accounted for:
// not missing from GROUP BY, and not to be PUT there (`SUM(Parent) … GROUP BY Parent` folds each group over one row).
// CheckNames reads it as a refusal, a constructor as "do not offer this one". It reads the written expressions, not
// what they resolve to, so it needs no sources and cannot fail.
CORE_API std::vector<ibQueryAstExprPtr> ibQueryAggregatedColumns(const ibQuerySelect& select);

// ⭐⭐ "NO LINK" IS SPELLED `TRUE`, and that is why these are here rather than written out wherever
// somebody needs a boolean.
//
// A join with NO condition at all is a hole in the text: the reader cannot tell whether the author
// meant every combination of rows or simply had not finished. So the engine refuses one, and the
// product is written down — `JOIN X ON TRUE` — which says the same thing out loud and reads the
// same to the parser, the constructor and the person.
//
// The constructor SHOWS such a join as an unlinked table (no row on the Links tab) and its cell as
// empty; the text carries the word. One shape, two honest readings.
//
// (The maker — `ibQueryTrueLiteral()` — is gone: nothing built one. What writes `ON TRUE` is the
//  PARSER, from the keyword; only the READING side had a caller, and that is this one.)
CORE_API bool ibQueryIsTrueLiteral(const ibQueryAstExprPtr& expr);

// ===========================================================================
//  NAMING — the other half of ibQueryLowering::CheckNames
// ===========================================================================
//
// The check REFUSES a query whose output names collide or whose sources answer to one name. These
// two make sure it never has to: they are what a host calls when it ADDS something, so the query is
// legal by construction rather than legal-if-the-author-notices.
//
// Backend on purpose. Assembling a query without typing it is not a desktop feature — the web front
// does it, a script that builds a query does it, a report's composer does it, and every one of them
// has to number a duplicate the same way or two hosts will disagree about what the same click
// produced. (It is also the rule the constructor could not have kept to itself: a name generated in
// the dialog has to match the one the engine checks for, and matching by copying is how they drift.)

// WHAT SHOULD THIS COLUMN BE CALLED — the one proposal, for every host and for the runtime.
//
//   * its ALIAS when it has one — the author said so, and nothing here overrides that;
//   * a WALK, glued: `Reference.PredefinedName` is `ReferencePredefinedName`. The leaf alone is the
//     obvious answer and it is wrong for the case that matters — every step of a walk ends in the
//     same word, so `PredefinedName` and `Reference.PredefinedName` both asked to be called
//     `PredefinedName`, which the engine then refuses as duplicate output names;
//   * a plain column: its own name;
//   * empty for anything with no natural name (an expression, a literal, an aggregate) — naming
//     THOSE is a different question, and ibQueryEnsureUniqueName answers it (`Field1`, `Field2`).
//
// ⚠ A LEADING SOURCE NAME IS NEVER PART OF IT. `Catalog1.Reference.PredefinedName` is
// `ReferencePredefinedName` — the qualifier says WHICH TABLE, which is a fact about where the column
// is read from, not about what it is. Gluing it in would name the table in front of every column
// (`Catalog1Code`, `Catalog1Description`) for the sake of the rare case where two tables contribute
// the same walk — and that case is what the numbering is for.
//
// It takes the SELECT because that is where the answer lives: whether the first segment names a
// SOURCE, or is the first hop of a walk, is a fact about the query and not about the projection.
CORE_API ibString ibQueryProposedName(const ibQuerySelect& select, const ibQueryProjection& projection);

// ⭐ THE NAME THE SELECTION GAVE A FIELD IS A NAME TO SORT BY — `SELECT G.Description AS D … ORDER BY D`, and a name to walk on
// from — `SELECT T.Unit AS U … ORDER BY U.Description` (#836). The projection whose explicit alias `written` is, or starts
// with; null when it is none's. The alias wins over an attribute of the same name, as an output name does in SQL; a path that
// starts with a source of the select is the source's.
CORE_API const ibQueryProjection* ibQueryFindOutput(const ibQuerySelect& select, const ibQueryAstExprPtr& written);

// …AND WHAT IS SORTED BY THEN: the output's expression as if it had been written out — a column, a walk, a computed sort —
// with the walk on from it; `written` itself where it names no output. A fold keeps its own road: by the output name,
// after the grouping.
//
// ⚠ EVERY ROAD THAT READS AN ORDER BY ASKS THIS — the read, the grouped levels, the prune, the check of names, the flattening
// of a nested query. The check already let an output name through, so the check said yes and the run said no.
CORE_API ibQueryAstExprPtr ibQuerySortTarget(const ibQuerySelect& select, const ibQueryAstExprPtr& written);

// EVERY OUTPUT COLUMN GETS A NAME, and no two get the same one.
//
// An expression with no natural name is called `Field1`, `Field2`, … — a column the author cannot
// refer to is a column they cannot order by, total by, or line a union branch up against. A name
// already in use is numbered the way a DBMS numbers it.
//
// The number goes on the ALIAS, because that is what an output name IS — and it is also what a
// UNION lines its branches up by, so a duplicate here would quietly break the branch map too.
//
// ⚠ `projection` is excluded from its own search: called on a projection already in the list, a
// plain scan finds itself, decides its own name is taken, and renumbers it — every time.
CORE_API void ibQueryEnsureUniqueName(ibQuerySelect& select, ibQueryProjection& projection);

// A NAME NO OTHER SOURCE IN THIS QUERY IS USING. `except` is the source being renamed, so its own
// current name does not count as taken — otherwise renaming a table to what it already is would
// number it. Two tables answering to one name makes every qualified field ambiguous, and the engine
// would be right to refuse the text; numbering the second is what a DBMS does.
CORE_API ibString ibQueryUniqueSourceAlias(const ibQuerySelect& select, const ibString& wanted,
                                              const ibQuerySource* except = nullptr);

#endif
