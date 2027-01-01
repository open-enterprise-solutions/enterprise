#ifndef __QUERY_AST_H__
#define __QUERY_AST_H__

// L4-1 — text query language AST. (Its `ibQueryAstExpr` expression sub-tree is SHARED with
// L4-2: the LINQ lambda recorder builds the SAME expr nodes — compiler/lambdaQueryAST — and
// lowers them through the same builders. `ibQuerySelect` below is L4-1-only.)
//
// A POD tree, L2/L3-FREE (it names ibVariant + wxString only, like the L2 IR names
// no metadata). The parser (queryParser.{h,cpp}) builds it; names are NOT yet
// resolved against metadata — resolution happens in lowering (queryLowering.{h,cpp})
// at Execute time, when &parameter values are known. So one parse → many executes
// (the parse is AOT-cacheable on the Query value object).
//
// Expressions are modelled richly (the parser accepts a full SQL-ish predicate);
// the lowering realizes the subset the L3 door supports and throws a clear
// "unsupported" otherwise — keeping the surface honest without bloating the door.
//
// See docs/private/query-language-arc.md §14 / §23.

#include "core/core.h"   // CORE_API
#include "core/variant.h"   // ibVariant — a constant as the text writes one
#include "core/query/queryKeywords.h"     // ibQueryKeyword (aggregate func tag)
#include "core/query/queryUnfold.h"       // ibQueryDimUnfold — the three unfold words, shared with L3
#include "core/query/queryBalanceRole.h"  // ibBalanceRole — what a projected field is in a balance (ROLE)
#include "core/query/queryAstExpr.h"      // ibQueryAstExprPtr — the expression's name, which every side hands about

#include <concepts>   // std::invocable — what a walk calls on each child
#include <vector>
#include <memory>

struct ibQuerySelect;   // an Expr may hold a nested SELECT (IN (subquery)); defined in full below

// (ibQueryDimUnfold — the three unfold words — moved to queryUnfold.h, included above: an L3
//  condition may now carry the word too, and this header stays L2/L3-free.)

// What an expression node IS.
enum class ibQueryAstExprKind
{
	Column,    // dotted path a.b.c  (m_path)
	Literal,   // constant           (m_literal)
	Param,     // &Name              (m_paramName)
	Value,     // value(<Kind>.<Name>.<Member>) — a literal reference / enum / predefined constant, resolved AT
	           // LOWERING against the application (m_path = the dotted meta-path). Behaves like a Param once resolved:
	           // EvalValue turns it into an ibValue that flows as a bound value. (Enum members land here too.)
	Func,      // SUM/MIN/MAX/AVG(arg) | COUNT(*|arg)   (m_func, m_arg / m_star)
	Arith,     // lhs <+ - * / %> rhs   (m_arith)
	Case,      // CASE WHEN p THEN e … [ELSE e] END   (m_cases, m_else)
	// ⭐ CAST(<expr> AS <Kind>.<Name>) — the expression in m_arg, the TARGET TYPE in m_path.
	//
	// It exists for one job, and it is not conversion: a COMPOSITE reference (a register's recorder,
	// a characteristic's value) names several types, so the engine refuses to walk THROUGH it —
	// there is no one set of fields behind it. Naming which type is meant makes the walk possible:
	//
	//     CAST(Recorder AS Document.Order).Number
	//
	// ⚠ A WALK AFTER A CAST IS A COLUMN, not a Cast: `CAST(x AS T).A.B` parses as a Column whose
	// m_path is {A, B} and whose m_arg is the Cast. That is deliberate — the resolver already walks
	// a Column's path from a starting queryable, and the cast only says WHICH queryable to start on.
	// One shape, and every dot-walk mechanism downstream (SelectPath, ExpandDotWalkJoins, the RAM
	// join) works on it unchanged.
	Cast,
	// ⭐ A SCALAR CALL — `YEAR(Date)`, `BEGINOFPERIOD(Date, Month)`, `DATEDIFF(a, b, Day)`,
	// `SUBSTRING(s, 1, 3)`, `VALUETYPE(x)`, `TYPE(Catalog.Goods)`. Held apart from Func, which is
	// the FOLD family (SUM/COUNT/… and the rankings): a fold turns many rows into one and travels to
	// the door as an aggregate item, a scalar call is an expression over ONE row and travels as one.
	// Two families under one node is how a lowering ends up asking "is this the folding kind?" at
	// every step. (m_scalar names it, m_args holds its arguments in written order.)
	ScalarCall,
	Compare,   // lhs <cmp> rhs      (m_cmp)
	// ⭐ `<expr> REFS <Kind>.<Name>` — DOES THIS COMPOSITE POINT AT THAT TABLE. A predicate, not a
	// narrowing: CAST says which type is meant and walks into it, this only ASKS. (m_lhs = the
	// expression, m_path = the type's dotted name, m_negated for `NOT REFS`.)
	Refs,
	Like,      // lhs [NOT] LIKE rhs (m_negated)
	In,        // lhs [NOT] IN (list | subquery)  (m_negated, m_list / m_subquery)
	IsNull,    // lhs IS [NOT] NULL  (m_negated)
	Between,   // lhs [NOT] BETWEEN low AND high
	Logical,   // lhs (AND|OR) rhs   (m_isOr)
	Not,       // NOT lhs
	// ⭐ A ROW — `(a, b)`, its elements in m_args. It stands only before [NOT] IN (SELECT …), compared with the
	// select's fields in their order (the parser refuses it anywhere else), and goes to the server as one EXISTS.
	Row,
};

// Comparison operator of a Compare node.
enum class ibQueryCompareOp { Eq, Ne, Lt, Le, Gt, Ge };

// Arithmetic operator of an Arith node (parsed with standard precedence; the column-based L3 door does
// not execute computed expressions yet, so the lowering rejects these — the parser stays complete).
enum class ibQueryArithOp { Add, Sub, Mul, Div, Mod };

// One expression node. A flat tagged struct (only the fields its kind needs are
// populated) — simpler than a class hierarchy for a small AST the lowering walks once.
struct ibQueryAstExpr
{
	ibQueryAstExprKind m_kind = ibQueryAstExprKind::Literal;

	std::vector<ibString> m_path;        // Column: dotted segments
	// Literal — a constant as the text writes one (Undefined, Null, a flag, a number, a date, a text). No run puts
	// a value here: a captured one goes to the lowering as a parameter, by the Param's name.
	ibVariant             m_literal;
	ibString              m_paramName;   // Param

	// ⭐⭐ WHERE A CAPTURED LOCAL LIVES — the address the compiler already worked out.
	//
	// `&Name` means two different things wearing one node. In the text query language it is a
	// PARAMETER the caller supplies by name at run time, and a name is all there is. In a LINQ
	// lambda it is a local of an enclosing function, and the body's own instruction says exactly
	// where: `so many frames out, this cell` — which is also, verbatim, how the invoked lambda
	// reads it (ibValueFunction::m_capturedFrames[frame - 1]->m_pRefLocVars[slot]).
	//
	// Recording only the name threw that away and made the fold LOOK FOR IT: every captured frame,
	// every local of it, a case-insensitive string compare — per name, per fold, for a value whose
	// address was in hand at compile time. It also gave the capture a way to FAIL (a name not
	// found drops the whole step to RAM), which an address does not have.
	//
	// m_capturedFrame == 0 means "by name" — a capture is always at least one frame out, so zero
	// is not a coordinate a lambda can produce, and the text-query road keeps working untouched
	// without a second flag saying which kind of Param this is.
	long                  m_capturedFrame = 0;
	long                  m_capturedSlot  = 0;

	ibQueryKeyword        m_func = ibQueryKeyword::None;  // Func: Sum/Count/Min/Max/Avg
	// ScalarCall: which call, and its arguments IN WRITTEN ORDER. The unit of a period call
	// (`BEGINOFPERIOD(x, Month)`) arrives here as an ordinary Column node holding one name — it is
	// read as a unit at LOWERING, where a wrong word can be refused with the position it was written
	// at. Reading it in the lexer would have meant making `Month` a keyword, which is exactly what
	// the scalar table exists to avoid.
	ibQueryScalarFn       m_scalar = ibQueryScalarFn::None;
	std::vector<ibQueryAstExprPtr> m_args;
	bool                  m_star = false;                 // Func: COUNT(*)
	// Func: fold over DISTINCT values of the argument — `COUNT(DISTINCT Board)` asks how many
	// different boards, not how many rows have one.
	//
	// ⚠ NOT the SELECT's own DISTINCT (ibQuerySelect::m_distinct). That one asks whether two whole
	// ROWS are the same; this asks whether two VALUES of one column are — different questions, and
	// a query may perfectly well want one, the other, or both.
	bool                  m_distinctArg = false;
	ibQueryAstExprPtr        m_arg;                          // Func argument

	// Func: the OVER (…) that makes this call a WINDOW — a MODIFIER of the call, held as a field for
	// the same reason m_distinctArg is one, and mirroring how L2-1 carries it (ibQueryExpr::m_over).
	// Null = an ordinary call. Defined below, beside the sort item it holds.
	std::shared_ptr<struct ibQueryAstWindow> m_over;
	// …and inside a TOTALS figure the LEVEL this call is computed over, where it has one of its own: `SUM(Amount) * 100 / SUM(Amount) OVER
	// Product`, a share. Names of levels and not of fields, so nothing that walks the fields reads it; one area of every call is the
	// figure's own (ibQueryTotalAggregate::m_scope).
	ibString              m_scope;

	ibQueryCompareOp      m_cmp = ibQueryCompareOp::Eq;   // Compare
	ibQueryArithOp        m_arith = ibQueryArithOp::Add;  // Arith
	bool                  m_negated = false;              // Like/In/IsNull/Between negation
	bool                  m_isOr = false;                 // Logical: true=OR, false=AND

	// In: HOW FAR DOWN the operand reaches — the same three words a TOTALS-BY dimension unfolds by,
	// here as a modifier of the set-valued operator (`Account IN HIERARCHY (&Accounts)`). Elements —
	// which is a plain IN — for every other node kind and for every IN written without a word.
	//
	// ⚠ Nothing below L4 sees it: the lowering RESOLVES the subtree into the values it stands for and
	// emits the ordinary IN, so the door and all four drivers keep the one set-valued operator they
	// already render. The word lives where the question is asked, not where the rows are read.
	ibQueryDimUnfold      m_unfold = ibQueryDimUnfold::Elements;

	ibQueryAstExprPtr        m_lhs, m_rhs;                   // Compare/Like/Logical/Not/Arith
	ibQueryAstExprPtr        m_low, m_high;                  // Between
	std::vector<ibQueryAstExprPtr> m_list;                  // In list (value list form)
	std::shared_ptr<ibQuerySelect> m_subquery;           // In (subquery form): lhs IN (SELECT …)

	// CASE: searched WHEN -> THEN pairs (in order) + optional ELSE.
	std::vector<std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>> m_cases;
	ibQueryAstExprPtr        m_else;

	unsigned int          m_line = 0, m_col = 0;          // source span (diagnostics)

	static ibQueryAstExprPtr Make(ibQueryAstExprKind kind) {
		auto e = std::make_shared<ibQueryAstExpr>();
		e->m_kind = kind;
		return e;
	}
};

// ==========================================================================
// ⭐⭐ WHAT THE CHILDREN OF A NODE ARE — asked in ONE place, by everyone who walks the tree.
//
// The node holds its children in eight separate fields, and every walker used to spell the list out
// for itself. That is a list that has to be extended in N places the day a node kind gains a slot,
// and the one nobody remembers is silent: it does not fail, it simply stops SEEING part of the tree.
//
// 🛑 Measured 2026-09-05, one field (`m_args`, the scalar-call arguments) missed by all three
// walkers at once:
//   * ibQueryMentionsAggregate — `DATEDIFF(x, MIN(y), Day)` read as "folds nothing", so the
//     projection was taken for a GROUP KEY and died on a message about "an unsupported expression"
//     instead of the one written for exactly this case;
//   * ibQueryCollectFoldedAndFree — the GROUP BY completeness rule could not see a column inside
//     `YEAR(Period)`, so a free column beside a folded one went unreported there;
//   * CloneExpr — the arguments were SHARED between the clone and the original (the struct copy
//     copies the vector of shared pointers), so a rewrite of the copy reaches into the source tree.
//
// One walk, two spellings: const to READ the tree, non-const to REWRITE it in place. `m_subquery` is
// deliberately NOT a child — an aggregate inside a nested SELECT folds THAT query's rows and says
// nothing about this one, and every reader needs that exception.
// ==========================================================================
template <std::invocable<const ibQueryAstExprPtr&> Fn>
void ibQueryForEachChild(const ibQueryAstExpr& e, Fn visit)
{
	for (const ibQueryAstExprPtr& child : { e.m_lhs, e.m_rhs, e.m_arg, e.m_low, e.m_high, e.m_else })
		visit(child);
	for (const ibQueryAstExprPtr& item : e.m_list)  visit(item);
	for (const ibQueryAstExprPtr& item : e.m_args)  visit(item);
	for (const std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>& branch : e.m_cases) {
		visit(branch.first);
		visit(branch.second);
	}
}

template <std::invocable<ibQueryAstExprPtr&> Fn>
void ibQueryForEachChild(ibQueryAstExpr& e, Fn visit)
{
	for (ibQueryAstExprPtr* child : { &e.m_lhs, &e.m_rhs, &e.m_arg, &e.m_low, &e.m_high, &e.m_else })
		visit(*child);
	for (ibQueryAstExprPtr& item : e.m_list)  visit(item);
	for (ibQueryAstExprPtr& item : e.m_args)  visit(item);
	for (std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>& branch : e.m_cases) {
		visit(branch.first);
		visit(branch.second);
	}
}

// …AND THE SAME WALK WITHOUT THE WORDS. `DATEDIFF(a, b, Day)` holds `Day` as a Column node, and so
// does `TYPE(Catalog.Goods)` its type name (ibQueryScalarArgIsWord). Walking m_args made those two
// visible to the column readers as columns: `SUM(DATEDIFF(a, b, Day))` was refused with `Day`
// unknown (measured 2026-09-10 on the payroll demo). A reader of COLUMNS walks this; CloneExpr keeps
// the full walk above, because a copy copies the words too.
template <std::invocable<const ibQueryAstExprPtr&> Fn>
void ibQueryForEachOperand(const ibQueryAstExpr& e, Fn visit)
{
	ibQueryForEachChild(e, [&e, &visit](const ibQueryAstExprPtr& child) {
		if (e.m_kind == ibQueryAstExprKind::ScalarCall)
			for (size_t i = 0; i < e.m_args.size(); ++i)
				if (e.m_args[i] == child && ibQueryScalarArgIsWord(e.m_scalar, i))
					return;
		visit(child);
	});
}

// …and its spelling to REWRITE the operands in place, as ibQueryForEachChild has both.
template <std::invocable<ibQueryAstExprPtr&> Fn>
void ibQueryForEachOperand(ibQueryAstExpr& e, Fn visit)
{
	ibQueryForEachChild(e, [&e, &visit](ibQueryAstExprPtr& child) {
		if (e.m_kind == ibQueryAstExprKind::ScalarCall)
			for (size_t i = 0; i < e.m_args.size(); ++i)
				if (e.m_args[i] == child && ibQueryScalarArgIsWord(e.m_scalar, i))
					return;
		visit(child);
	});
}

// One SELECT output column: an expression (column path or aggregate) + an optional
// alias. `T.*` sets m_star (every field of T); a bare SELECT * is the select's m_selectAll.
struct ibQueryProjection
{
	ibQueryAstExprPtr m_expr;    // column path or aggregate func; under m_star, the path of the source it stands for
	ibString       m_alias;   // AS alias (empty => derived in lowering)
	bool           m_star = false;   // `T.*` — every field of the source m_expr names (WithStarsSpelled writes them out)

	// ⭐⭐ `<expr> ROLE <word> AS <name>` — WHAT THE FIELD IS IN A BALANCE, said in the query: the PERIOD a
	// balance is taken at, a DIMENSION it is kept apart by, its OPENING or its CLOSING (NONE takes a role
	// away). Optional — unsaid, the field is what its SOURCE says it is (a register's view marks its own
	// columns), and a field that reads nothing with a role is an ordinary value. A TOTALS SUM over a field
	// that is an opening or a closing is then taken at each key's first or last period rather than added up.
	// Contextual, not reserved: `ROLE` is this only when one of the five words follows it.
	// (docs/private/query-language-arc.md §37)
	bool           m_roleSaid = false;
	ibBalanceRole  m_role     = ibBalanceRole::None;
	// `ROLE PERIOD <n>` — the period's seniority: 1 is compared first. 0 = none written: the platform counts
	// it after the numbered ones, in the order the fields are read (Max, 2026-09-29).
	int            m_periodRank = 0;
};

// A FROM / JOIN source: EITHER a dotted metaobject path (m_name) OR a nested SELECT
// subquery (m_subquery, set => m_name is empty). "Catalog.Products" -> {Catalog, Products};
// "AccumulationRegister.Goods.Balance" -> {…, Goods, Balance} (the trailing segment may name a
// virtual table). A subquery source: FROM (SELECT …) AS s — lowered via ibSubqueryQueryable.
struct ibQuerySelect;
struct ibQuerySource
{
	std::vector<ibString>            m_name;       // dotted metaobject path (empty when m_subquery set)
	std::shared_ptr<ibQuerySelect>  m_subquery;   // nested SELECT (set => this source is a subquery)
	// …and it is the statement's OWN rows, which the rewrite reads one level down (queryRewrite.cpp, ReadRowsOneLevelDown):
	// a field named above is the field of the same name below, not a column of a query the author nested.
	bool                            m_ownRows = false;
	std::vector<ibQueryAstExprPtr>     m_args;        // source-call args: Balance(&Period, &Filter) — value exprs (param / literal)
	ibString                        m_alias;

	// ⭐ A TABLE HANDED IN FROM OUTSIDE: `FROM &Goods`, where `Goods` is a bound parameter holding a
	// value table. m_name still carries the name (one segment), and THIS says where it comes from.
	//
	// Why a sigil rather than "look it up and see": `&` already means "this came from outside" in
	// every other position in this language, so it means the same thing here — one mark, one
	// meaning. Without it a bare `FROM Goods` could be a temp table the package made, a bound table,
	// or a metaobject, and WHICH ONE would be decided by the order the resolver happens to look. A
	// query has to read as what it is.
	bool                            m_parameter = false;

	// ⭐ WHERE IT WAS WRITTEN. Every expression node carries its span and a source did not, so the
	// one refusal an author meets first — "metaobject 'X' not found or cannot be queried" — arrived
	// at line 0, position 0 while a mistyped FIELD three lines below reported its place exactly.
	// On a forty-line query that is the difference between being told and being sent looking.
	unsigned int                    m_line = 0, m_col = 0;
};

enum class ibQueryJoinKindAst { Inner, Left, Right, Full };

struct ibQueryAstJoin
{
	ibQuerySource      m_source;
	ibQueryJoinKindAst m_kind = ibQueryJoinKindAst::Inner;
	// ON predicate. NULL = no link — the two tables are multiplied (a cross join), which is what
	// "two tables and nothing said about how they meet" means. The one exception is a named
	// reference-path source (`JOIN root.ref AS x`), which carries the relation in its own name.
	ibQueryAstExprPtr     m_on;
};

struct ibQueryOrderItem
{
	ibQueryAstExprPtr m_expr;        // column path (or a reference to a projection alias)
	bool           m_ascending = true;
};

// `OVER Item`, `OVER (Item ORDER BY Date)`, `OVER OVERALL` — the rows a windowed call looks at. No fields = the whole
// result. An order makes a fold a running one: through this row and every row that stands beside it in that order, so rows
// of one date answer with one figure in whatever order they were entered. Of a RANK or a RECORDAUTONUMBER the order is the
// call's argument.
struct ibQueryAstWindow
{
	std::vector<ibQueryAstExprPtr> m_partitionBy;
	std::vector<ibQueryOrderItem>  m_orderBy;
};

// (ibQueryDimUnfold — the three unfold words — is declared above the expression node, which now
//  needs it too: the same words are a FILTER modifier as well as a grouping one.)

// ONE FIELD of a TOTALS-BY level: the dimension column + how it unfolds. The unfold belongs to
// the FIELD, not to the level — a level may group by a reference unfolded through its hierarchy
// and by a plain column beside it.
// ⭐⭐ PERIODS(<unit>[, <from>, <to>]) — the field is read as a CALENDAR PERIOD.
//
// `TOTALS SUM(Quantity) BY Period PERIODS(Month, &From, &To)`. Two things follow from that word and
// they are one idea: the level's key is the field TRUNCATED to the unit, and the level is PADDED —
// a month nothing happened in still gets its row. The padding is the reason the word exists at all:
// a report or a chart drawn from rows that only exist where something happened has a hole exactly
// where the reader is looking for a zero.
//
// The UNIT stays a WORD (Day / Month / Quarter / …) — the same vocabulary a register's `Turnovers`
// call takes, read back by the same reader. A periodicity is said in a call, not stored in a field,
// and one vocabulary for it is what keeps the two sayable in one language.
//
// The BOUNDS are OPTIONAL: given, the series is padded to them; left out, it is padded between the
// first and last period the data actually holds. Which is the honest default — with no bounds and
// no data there is no series to speak of.
struct ibQueryTotalPeriods
{
	ibString          m_unit;   // the word, verbatim — the lowering reads it (it owns that vocabulary)
	ibQueryAstExprPtr m_from;   // optional — null = the earliest period in the data
	ibQueryAstExprPtr m_to;     // optional — null = the latest
};

struct ibQueryTotalField
{
	ibQueryAstExprPtr   m_expr;                                  // dimension column path
	ibQueryDimUnfold m_unfold = ibQueryDimUnfold::Elements;
	// Set = this field is grouped BY PERIODS. A shared_ptr rather than a flag beside a unit: the
	// three parts are one answer, and a field either has that answer or has nothing to say.
	std::shared_ptr<ibQueryTotalPeriods> m_periods;
};

// One TOTALS-BY level. Levels apply IN ORDER (each yields a subtotal node; the root is the grand
// total) -> door TotalBy(col, dim).
//
// A level holds ONE OR MORE fields, and its key is the TUPLE of their values: `BY (Partner,
// Contract)` is a SINGLE level asking "partner and contract together", not two nested ones. Which
// of the fields add rows is the DATA's answer, not a distinction the engine draws — a partner's own
// attribute repeats the key it depends on and yields nothing new, a contract genuinely divides it.
// ⭐⭐ ONE RESOURCE OF A TOTALS — the figure and the name it is read back under. The TWIN of
// ibQueryTotalDim below, and it exists for the same reason: a totals tree is read BY NAME, and a
// name the engine derived from the argument is a guess about what the author meant.
//
// 🛑 THE AGGREGATE USED TO TRAVEL BARE, and the name was worked out in the lowering: `COUNT(Number)`
// reads back as `Number`, qualified to `CountNumber` when a LEVEL already claims that name. Which is
// how a cross-table grouped by Number came to head its figures "CountNumber" — a word nobody wrote,
// standing where the reader expects the name of their resource (Max, 2026-08-26: "it should be
// Number at minimum"). A derived name is a fallback; it is not an answer, and it must not out-vote
// one the author gave.
struct ibQueryTotalAggregate
{
	ibQueryAstExprPtr m_expr;    // the aggregate call — SUM(x), COUNT(DISTINCT y), … — or arithmetic between calls (SUM(a) - SUM(b))
	// AS name. Empty = derive it (the argument's own name), which is what every query written
	// before this says and what a person means when they do not name the column.
	ibString          m_alias;

	// ⭐⭐ `OVER <level>` — THE AREA THIS FIGURE IS COMPUTED OVER, and the whole of what the other
	// systems spell as "evaluate an expression in the context of a grouping".
	//
	// Empty = the ordinary aggregate: its area comes FROM THE LADDER, so it means one thing on each
	// heading and follows whatever grouping the reader set. Named = the figure is computed over that
	// level and is CONSTANT inside it — a share's denominator, a group's own total read from a row
	// below it.
	//
	// ⚠ THIS IS NOT A WINDOW OVER ROWS. `TOTALS` runs AFTER the ladder has sorted the rows into
	// levels, so an aggregate here folds NODES: `COUNT(x) OVER Item` answers "how many warehouses
	// has this item", not "how many rows" — a question the row storey cannot even ask, having no
	// nodes yet. That is why the area names a LEVEL and not a list of fields (fields describe an
	// area one storey down, in the selection, where a window lives).
	//
	// A branch QUALIFIES the level (`ByCharacteristic.Characteristic`) where two branches carry
	// levels of the same name — the role a table name plays before a column. A branch alone is not
	// an area: `SPLIT` does not narrow the rows, so "the total over a branch" is the total of the
	// node it hangs from. (docs/private/query-language-arc.md §27)
	ibString          m_scope;
};

struct ibQueryTotalDim
{
	std::vector<ibQueryTotalField> m_fields;                     // one or more; empty only mid-build
	// The name this LEVEL is read back under. A totals tree is walked by level and each level's
	// value is asked for by name, so a dimension needs one of its own — without it two levels over
	// the same column (Date by month, Date by day) answer to the same name and one of them wins.
	// Empty = the head field's own column name, which is right for the ordinary single-field case.
	ibString         m_alias;

	// THE HEAD — the level's first field. Callers that legitimately speak of "the level's field"
	// (its icon, the single-field paging gate) ask here rather than indexing into a vector that a
	// half-built level can leave empty.
	const ibQueryTotalField* Head() const { return m_fields.empty() ? nullptr : &m_fields.front(); }
	ibQueryTotalField*       Head()       { return m_fields.empty() ? nullptr : &m_fields.front(); }
	// How the level's head field unfolds. A window shows ONE unfold per level, and it is the head's:
	// only a single-field level can carry a hierarchy at all (the lowering refuses the other case).
	ibQueryDimUnfold HeadUnfold() const { return m_fields.empty() ? ibQueryDimUnfold::Elements : m_fields.front().m_unfold; }
	bool IsSingleField() const { return m_fields.size() == 1; }
};

// ⭐⭐ A NODE THE GROUPINGS SIT ON — `SPLIT … ONTO <name>`.
//
// One of these has always existed and was simply never named: the levels of `ibQuerySelect::m_totalsBy`
// hang on the HIDDEN node every report has. A split is the same thing made visible — it takes a name,
// groupings are hung on it, and the rows are folded down it exactly as they are down the hidden one.
//
// So the same fold runs once per node over ONE read of the source: common levels first, then each
// node's own ladder. Two nodes may group by the SAME field, each with its own totals underneath —
// which is the whole reason a person adds a second one.
struct ibQueryTotalSplit
{
	// What a reader asks this node by (`Selection.Select(ByGroups, "ByCharacteristic")`). Empty: the
	// node still folds, it is simply read by position — which is all an unnamed one can be asked for.
	ibString                     m_name;
	// Its groupings, in order. EMPTY IS LEGITIMATE and means "added, nothing hung on it yet": the
	// node is there to be filled, and a node with nothing on it writes nothing into the query text.
	std::vector<ibQueryTotalDim> m_levels;
};

// The whole SELECT statement.
struct ibQuerySelect
{
	bool                           m_distinct = false;
	bool                           m_selectAll = false;     // SELECT *
	// SELECT ALLOWED — "give me what I may see, do not refuse me". Where the access policy says NO
	// outright, the read yields nothing for that source instead of raising ibBackendAccessException.
	// DELIBERATELY not the default: a refusal is normally TOLD, never mimed as an empty selection, and
	// only the author of a list / a choice form / a composite-type report knows the quiet form is honest
	// here. (docs/private/query-constructor.md §5 — ALLOWED.)
	bool                           m_allowed = false;
	// INTO <name> — MATERIALISE this result under a name instead of returning it. The statement then
	// yields a ROW COUNT (there is no table to hand back — it went into the temp), and later statements
	// of the same package select FROM that name. Empty = an ordinary select. (docs §5 — query batch.)
	ibString                       m_intoTemp;
	// ONTO <name> — NAME THIS STATEMENT'S RESULT. The result still comes back (unlike INTO, which
	// puts it in a table and hands back a row count); the name is how a reader asks for it —
	// `package["Sales"]` rather than "the third statement" — and how a composition's output says
	// which result it shows. Optional, and usually absent: a lone select needs no name.
	ibString                       m_ontoName;
	// INDEX BY … — the columns the temp table this statement makes is indexed by, so the statements
	// that read it find rows instead of scanning for them. Meaningless without INTO (a table nobody
	// keeps cannot be looked things up in), and the parser says so rather than accepting it quietly.
	std::vector<ibQueryAstExprPtr> m_indexBy;
	long                           m_top = 0;               // SELECT TOP n — row limit on THIS core (0 = none).
	                                                        // On the first core of a UNION it limits the WHOLE
	                                                        // union (like the trailing ORDER BY); on a later
	                                                        // branch / a subquery it limits that branch.
	bool                           m_unionAll = false;      // set on a BRANCH select: attached with UNION ALL
	                                                        // (keep duplicates); plain UNION dedupes the
	                                                        // accumulated rows at that operator (SQL semantics)
	std::vector<ibQueryProjection> m_projections;           // empty + m_selectAll => SELECT *
	ibQuerySource                  m_from;
	std::vector<ibQueryAstJoin>       m_joins;
	ibQueryAstExprPtr                 m_where;                 // null = no filter
	// ⭐ WHAT A READER FILTERS THE FINISHED QUERY BY — a report's setting or a list's, laid on top of the statement with no
	// thought of where its fields come from: the engine follows each to its table when the statement runs and puts the
	// condition there, into a nested query or into the WHERE (docs/private/query-builder.md § 4.3). Never written in a
	// text: a WHERE the author wrote means what it means in SQL.
	ibQueryAstExprPtr                 m_filter;
	// …AND THE OUTPUTS THAT SAY WHICH ROW IS WHICH, where whoever reads the statement knows them (a list's query: its main
	// table's key): over a join nobody else can say, and rows read by pages go on from them. Never written in a text.
	std::vector<ibString>             m_rowKey;
	// …AND WHETHER ITS READER PICKS FIELDS OF IT, as a composition does of its author's query: a field nobody picks is then not
	// asked for at all, though a register's table would be cut by it. Never written in a text.
	bool                              m_picked = false;
	std::vector<ibQueryAstExprPtr>    m_groupBy;              // column-path expressions (flat GROUP BY)
	// SEVERAL GROUPINGS OF THE SAME ROWS — `GROUP BY GROUPING SETS ((Item, Warehouse), (Item), ())`. Each names its keys by
	// their place in m_groupBy, which holds every key of every set once; empty — the one grouping by all of them. A key is
	// taken away by ibQueryEraseGroupKeys, which keeps the two of one mind.
	std::vector<std::vector<size_t>>  m_groupingSets;
	ibQueryAstExprPtr                 m_having;                // null = none
	std::vector<ibQueryOrderItem>  m_orderBy;

	// TOTALS — hierarchical subtotals (report-style "TOTALS … BY …"). When m_hasTotals,
	// the result is a TREE (door SelectTotals): m_totalsAggregates roll IN-PLACE at
	// every level, m_totalsBy are the dimension levels in order. Distinct from the
	// flat GROUP BY above. (docs/private/query-language-arc.md §22.1b)
	bool                           m_hasTotals = false;
	std::vector<ibQueryTotalAggregate> m_totalsAggregates;     // SUM(x) [AS name], MAX(y), …
	std::vector<ibQueryTotalDim>   m_totalsBy;              // dimension levels (in order)
	// ⭐⭐ THE VISIBLE NODES — `SPLIT`. There has always been a node here: `m_totalsBy` above is the
	// levels of the one every report has, and nobody had to name it because there was only ever one.
	// A `SPLIT` is a node of exactly that kind, only visible: it carries a name, and groupings sit on
	// it the same way they sit on the hidden one (Max, 2026-08-27).
	//
	// Held as a LIST BESIDE the hidden node's levels rather than as a flag on a level, because that
	// is what it is — a query with no SPLIT has an empty list here and is untouched in every other
	// respect. It also makes an EMPTY node expressible, which is what "add a separator, then hang
	// groupings on it" needs: a node with no levels yet simply writes nothing into the text.
	//
	// ⚠ THE SAME FIELD MAY BE GROUPED IN TWO NODES, and that is the point of them: two splits may
	// each group by Item and roll their own totals underneath. Uniqueness of a grouping field is a
	// question INSIDE a node, never across them.
	std::vector<ibQueryTotalSplit> m_totalsSplits;
	// OVERALL — the level above every dimension: ONE row folding the whole result.
	//
	// ⚠ A FLAG, NOT A LEVEL IN THE LIST ABOVE, and deliberately. A dimension level is a column and a
	// place in an order; the overall is neither — it has no column, and its position is fixed (there
	// is nothing above "everything"). Putting it in the list would add a member whose expression is
	// absent and whose order carries no meaning, and every walk of the dimensions would have to step
	// around it.
	//
	// It asks the runtime for nothing new: the fold already computes the whole-snapshot aggregates
	// into the tree's ROOT (BuildDimensionTree — "grand total in-place"). What this
	// says is whether that root is WALKED as a row, instead of only being reachable by GetTotal().
	bool                           m_totalsOverall = false;

	// UNION — additional SELECT branches stacked vertically (same projection). The first branch is THIS
	// select (its core); each entry here is a further branch. ORDER BY / TOTALS on this select apply to
	// the whole union. (docs §23 — UNION; the composer already stacks leaves.)
	std::vector<std::shared_ptr<ibQuerySelect>> m_unions;
};

using ibQuerySelectPtr = std::shared_ptr<ibQuerySelect>;

// Takes away the keys a GROUP BY is not to have, out of its sets as well; what is left answers to its new places.
template <std::predicate<const ibQueryAstExprPtr&> Fn>
void ibQueryEraseGroupKeys(ibQuerySelect& select, Fn gone)
{
	for (size_t at = select.m_groupBy.size(); at-- > 0; ) {
		if (!gone(select.m_groupBy[at]))
			continue;
		select.m_groupBy.erase(select.m_groupBy.begin() + static_cast<std::ptrdiff_t>(at));
		for (std::vector<size_t>& set : select.m_groupingSets) {
			std::erase(set, at);
			for (size_t& key : set)
				key -= key > at ? 1 : 0;
		}
	}
}

// ==========================================================================
// ⭐⭐ LOCK — THE PACKAGE'S FIFTH OPERATOR (Max, 2026-11-26): INTO makes, DROP releases, ONTO names, LINK relates,
// LOCK holds.
//
//     LOCK [SHARED] FROM <table | its virtual table(…)> [AS a] { JOIN <table> [AS b] ON … } [WHERE …]
//
// FROM, not ON, stands before the tables, as a select's — ON is a join's (Max, 2026-11-26).
//
// It holds VALUES of every table it names — the fields its WHERE and ON tie to a value — until the transaction ends;
// outside a transaction, while the query runs (Max, 2026-12-17: "as a managed lock, only within the query" — nothing
// lets one go earlier, and nothing keeps one past its query: the UNLOCK, the lock's name and a TempDataManager holding
// it across queries are gone). A step like LINK: it takes its locks where it stands, and what the package
// reads after it is read under it. A lock is the query's own semantics, never an object written beside the query:
// such an object said the table and the fields a second time, and the two drifted apart without a word.
//
// It replaced `FOR UPDATE`, which held the rows a select RETURNED — not a balance (an aggregate), not a row that is
// not there yet — and was a second way to say "lock". docs/private/record-locks.md says which records it holds.
// ==========================================================================
enum class ibQueryLockModeAst { Exclusive, Shared };

struct ibQueryAstLock
{
	ibQueryLockModeAst          m_mode = ibQueryLockModeAst::Exclusive;
	// WHAT IT HOLDS, written as a query's FROM, JOIN and WHERE — and nothing else of a query: the first table (a virtual
	// table holds its table), every table joined to it, and the condition, any a query's WHERE is (`field = value` and
	// `IN` key the values, the rest narrows nothing; null = the whole tables). A select, so the query constructor's Tables, Links and Conditions tabs edit it and its names are
	// checked as a select's (Max, 2026-11-26: a LOCK allows joins and conditions, not fields, groups, order or totals).
	ibQuerySelectPtr            m_select;
};

// ==========================================================================
// A PACKAGE — several statements written together, sent in ONE trip and answered by an ARRAY of
// results addressed by position (docs/private/query-constructor.md §5 — query batch). Three properties make
// it more than a transport saving:
//
//   * statements run IN WRITTEN ORDER;
//   * each sees what the previous ones left — in practice a temp table (statement 2 selects INTO
//     `Sales`, statement 3 selects FROM `Sales`);
//   * the returned array is HETEROGENEOUS by position: a plain select yields its table, a
//     select-into-temp yields the row count.
//
// A statement is a select (possibly INTO a temp table), a drop, a link or a lock. The drop
// exists because a package's temp tables live for the WHOLE package: releasing early inside a long
// package has to be sayable out loud rather than left to scope.
// ==========================================================================
struct ibQueryAstStatement
{
	ibQuerySelectPtr m_select;     // the SELECT (null on a drop statement)
	ibString         m_dropTemp;   // DROP <name> — release a temp table early (empty on a select)

	// …OR A LOCK, a step like LINK (ibQueryAstLock): it holds what it names where it stands.
	std::shared_ptr<ibQueryAstLock> m_lock;

	// ⭐⭐ …OR A LINK, WHICH IS A STEP LIKE THE OTHER TWO. `LINK A INNER JOIN B ON …` RECONCILES two
	// named selections that already ran: rows on either side that found no partner are dropped, and
	// the step answers with HOW MANY it removed (Max, 2026-09-04: *"the LINK operator processes the
	// named selection and itself returns the number of rows it changed"*).
	//
	// It is a statement, and not a clause of the package, because the point of a package is the
	// SEQUENCE (Max: *"the idea of a package is in the sequence"*): a link runs where it is written —
	// after the selections it reconciles, before whatever reads them — and it occupies a position in
	// the returned array like everything else, so a reader can see what it did.
	//
	// ⚠ The package ALSO keeps the whole set in `m_links`: the composer and the query constructor ask
	// what relations exist without running anything (PlacePackageLinks). Two readings of one fact —
	// the step that RUNS it, and the set that DESCRIBES it — kept in step by the parser filling both.
	int              m_linkIndex = -1;   // >= 0: this statement IS the package's link at that index

	bool IsDrop() const { return !m_dropTemp.IsEmpty(); }
	bool IsLink() const { return m_linkIndex >= 0; }
	bool IsLock() const { return m_lock != nullptr; }
};

// ⭐⭐ A LINK BETWEEN TWO NAMED RESULTS — and it belongs to the PACKAGE, not to any statement in it.
//
// Max, 2026-08-21: mark two statements as named selections and set the links between them, and that
// is all — nothing is added to anybody's tables, nothing is materialised, nothing is substituted.
// A link written INSIDE a statement is an ordinary JOIN and stays what it always was; this is the
// other thing: a relation the package declares BETWEEN the results its statements named.
//
// Both sides are NAMES (`ONTO`), never sources: which statement produced a name is the package's
// own business, and a link that named a source would break the moment a statement moved.
struct ibQueryPackageLink
{
	ibString           m_left;    // the ONTO name on the left of the relation
	ibString           m_right;   // …and on the right
	ibQueryJoinKindAst m_kind = ibQueryJoinKindAst::Inner;
	ibQueryAstExprPtr  m_on;      // the condition; null = declared and not written yet
};

struct ibQueryPackage
{
	std::vector<ibQueryAstStatement> m_statements;

	// The relations between this package's NAMED results, in the order they were written. Empty for
	// every package that declares none, which is every package that existed before this.
	std::vector<ibQueryPackageLink>  m_links;

	// A package of one plain select is what an ordinary query IS — so a caller that
	// only ever wanted a single statement asks for it here rather than indexing.
	ibQuerySelectPtr SingleSelect() const {
		return m_statements.size() == 1 ? m_statements.front().m_select : nullptr;
	}
};

#endif
