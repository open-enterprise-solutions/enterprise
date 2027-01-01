#ifndef __QUERYABLE_H__
#define __QUERYABLE_H__

// 🛑 A QUERY KNOWS SOURCES AND COLUMNS. "Is it a register?", "is that a list, a row of a table?" asked in this folder by casting a
// metaobject or a value is asked of the wrong one: the SOURCE says it, by a virtual here, its PROVIDER
// (ResolveReferenceType — what refers to its rows, if anything), or the VALUE (ibValue::GetListValues). A cast to a class of
// metadata outside query/provider means that answer is missing — add it where it belongs (docs/writing-code.md section 7).

// ibBackendQueryable — the data-navigation interface L3 (ibDataQueryBuilder)
// reads a metaobject through. ONE contract, implemented by the two queryable
// metaobject families:
//   ibValueMetaObjectRecordDataRef  (catalog / document / charts / enums)
//   ibValueMetaObjectRegisterData   (information / accumulation / accounting)
//
// L3 stays family-blind: the physical table, the row-identity (keyset) tail,
// reference/attribute materialisation, and virtual-table availability all come
// through here, so the per-family fork in the query builder dies. This is the
// "internals of the catalog / register" door — and it is where L3 learns
// whether a metaobject has virtual tables (balances / turnovers / slices).
//
// The interface carries NO data and does NOT derive ibValue — it is a pure
// mixin. Implementers list it as a SECOND base (after the ibValue-deriving
// metaobject base) so ibValue stays at offset 0 (see the first-base PMF rule).
//
// See docs/private/query-language-arc.md §18 (name substitution) / §20 (this interface).

#include "core/tabular/tabularModelView.h"   // ibQueryId (via core.h) — NOT tabularModel.h, so that one can hold
                                        // ibDataDBComposer BY VALUE (breaks the dataComposer→queryLowering→queryable→
                                        // model include cycle). (ibComparisonType is no longer used here — the
                                        // L3 condition op is ibQueryFilterOp now, defined below.)
#include "backend/compiler/value.h"     // ibValue
#include "backend/uniqueKey.h"          // ibUniqueKey — GetQueryTableGuid hands out the source's key
#include "queryColumn.h"                // ibBackendQueryColumn (the column counterpart)
#include "core/query/queryUnfold.h"     // ibQueryDimUnfold — a condition may carry the word, so a source can FOLD by it
#include "core/query/queryPeriodUnits.h"   // ibPeriodUnits — the words of the unit a PeriodTrunc expression carries
#include "queryRamTable.h"              // ibQueryRamTable — ComputeRows produces the L3 table (no runtime type)
#include "backend/databaseLayer/databaseLayer.h"   // ibTotalsPeriod — the unit a PeriodTrunc expression carries

#include <map>
#include <memory>
#include <vector>

// The L2-1 relation tree (databaseQueryBuilder.h). Forward-declared: a queryable may DESCRIBE
// itself as a derived table without this header pulling in the whole L2-1 vocabulary.
struct ibQueryRel;
using  ibQueryRelPtr = std::shared_ptr<ibQueryRel>;

class ibBackendQueryProvider;   // the engine the queryable vends — defined in queryProvider.h; it IS the whole L3<->L2-1 layer
class ibDataQueryBuilder;       // the inner query a system subquery-queryable wraps (defined below) — full type only in its .cpp
class ibMetaData;               // the metadata context — the provider needs it to reconstruct reference / enum values column-based
class ibBackendQueryable;       // defined below — ibTempSourceScope shares it, no more

// ==========================================================================
// ibTempSourceScope — the AUXILIARY, per-query queryable registry (the L4 seam).
//
// The MAIN source factory resolves metaobjects BY NAME. A transient queryable —
// a RAM table (value table / tabular section) or a temp table — carries no
// metaobject and no registered name, so it cannot be re-resolved that way. The
// composer registers such a queryable HERE under a unique local name (t0, t1, …)
// and renders "FROM Temp.<name>"; ResolveSource consults this registry BEFORE the
// factory and returns the queryable directly. The L3 door then runs it unchanged —
// it already IS a complete L3 queryable, so nothing is registered down at L3.
//
// The registry is THREAD-LOCAL and RAII-scoped to ONE query execution: the composer
// installs it around Execute, and it vanishes when the query finishes — no trace
// left behind (the queryable stays held by whoever registered it — the composer, the
// package's store — and by whoever reads it). This is the temp-table feature: L5
// registers at L4, L4 resolves directly, L3 needs nothing.
class BACKEND_API ibTempSourceScope
{
public:
	explicit ibTempSourceScope(const std::map<ibString, std::shared_ptr<const ibBackendQueryable>>& sources);
	~ibTempSourceScope();

	// The active scope's queryable for `name`, or null (no scope / not a temp source) — shared with the registry.
	static std::shared_ptr<const ibBackendQueryable> Find(const ibString& name);

	ibTempSourceScope(const ibTempSourceScope&) = delete;
	ibTempSourceScope& operator=(const ibTempSourceScope&) = delete;

private:
	const std::map<ibString, std::shared_ptr<const ibBackendQueryable>>* m_prev;
};

struct ibQuerySelect;   // an AST select — a named result IS one, held as its statement holds it

// ==========================================================================
// ibNamedResultScope — THE RESULTS THIS PACKAGE HAS NAMED, for the statements that read them.
//
// `SELECT … ONTO Sales` names a result; a later statement reads it by writing `FROM Sales`. That
// name resolves to no metaobject and no temp table — it is a QUERY, and the reader may either take
// its rows (the old road: substitute it as a nested source, which materialises in RAM) or declare
// it to the DBMS (`WITH Sales AS (…)`) and let the server do the join.
//
// So the lowering has to know which bare names are named results, exactly as ibTempSourceScope tells
// it which are transient sources. Same shape, same lifetime, same reason: thread-local, RAII-scoped
// to ONE package execution, nothing left behind.
//
// It carries the AST rather than a queryable BECAUSE the choice is not made here: the reader's own
// lowering decides between the two roads (see BuildSourceTree — the engine must have WITH, and the
// named query must be one the server can read).
class BACKEND_API ibNamedResultScope
{
public:
	explicit ibNamedResultScope(const std::map<ibString, std::shared_ptr<ibQuerySelect>>& results);
	~ibNamedResultScope();

	// The named result for `name` (matched without regard to case), or null.
	static std::shared_ptr<ibQuerySelect> Find(const ibString& name);

	ibNamedResultScope(const ibNamedResultScope&) = delete;
	ibNamedResultScope& operator=(const ibNamedResultScope&) = delete;

private:
	const std::map<ibString, std::shared_ptr<ibQuerySelect>>* m_prev;
};

class ibMetaData;   // the application a query runs on behalf of — its factory resolves by-name metaobject sources
class ibQueryableFactory;

// ibSourceMetaDataScope — the APPLICATION a query runs ON BEHALF OF, for the duration of one execution. The composer sets
// it (from its metadata) before lowering; ResolveSource resolves a by-name metaobject source through THIS application's
// factory (sources register per-application), never the global one. Parallel to ibTempSourceScope; null outside a scope.
class BACKEND_API ibSourceMetaDataScope
{
public:
	explicit ibSourceMetaDataScope(const ibMetaData* metaData);
	~ibSourceMetaDataScope();

	// The application in force for THIS execution, or null (no scope / a sourceless composer).
	static const ibMetaData* Get();

	// THE factory a by-name source resolves through: this scope, else the active application, else the global
	// base one. Everything that resolves a source asks HERE — a hand-written query in a module sets no scope and
	// still means the application it lives in.
	static ibQueryableFactory* GetFactory();

	ibSourceMetaDataScope(const ibSourceMetaDataScope&) = delete;
	ibSourceMetaDataScope& operator=(const ibSourceMetaDataScope&) = delete;

private:
	const ibMetaData* m_prev;
};

// The shared stateless computed (RAM) provider, as a base reference — so a computed queryable
// here can vend it WITHOUT this header naming the concrete ibComputedProvider (which lives in
// provider/computed/computedProvider.h). Defined in computedProvider.cpp. (breaks the include cycle.)
BACKEND_API ibBackendQueryProvider& ibComputedProviderInstance();
// …and the database provider, the same way — the one a source with no engine of its own is read by, and the one
// that answers what only metadata knows: where a reference points, the references a list made. Defined in
// provider/database/dbTableProvider.cpp.
BACKEND_API ibBackendQueryProvider& ibDbTableProviderInstance();

// ==========================================================================
// query-native vocabulary — the language between L3 and a queryable. NOT the
// dynamic-list UI types (ibFilterRow / ibSortOrder): the list layer translates
// those into the conditions / sorts below. Field identification is BY
// ATTRIBUTE (already resolved; the L4 text parser converts a name string into
// the attribute / metaId).
// ==========================================================================

// A query-native WHERE condition: a resolved COLUMN, a comparison, a value.
// The field is the L3 COLUMN abstraction (ibBackendQueryColumn), not a concrete
// attribute — the DB provider resolves it back to an attribute (ResolveAttribute by
// name) only when it needs the field-machinery, so a future virtual/temp column with no
// attribute behind it fits the same shape. L3-native filter operators beyond the
// list layer's Equal / NotEqual. Kept here (not L2-1's ibQueryBinOp) so the metadata
// side carries no L2-1 dependency — the query builder translates these to physical IR
// operators. (L3 doesn't pull L2-1 includes; see docs/private/query-language-arc.md §20, §22.4b.)
// The L3 comparison/filter operator — ONE L3-native enum covering equality AND the ordered/LIKE ops, so the
// crippled 2-value ibComparisonType (Eq/Ne, a leftover from the legacy ibFilterRow) is GONE from the query
// path. Equal/NotEqual are the common case; the rest are the former WhereCompare/WhereLike ops. (Max: "why do you
// drag that clunky ibComparisonType everywhere".)
// `In` is the ONE set-valued op: it reads m_values, NOT m_value (every other op is the reverse). It exists
// for the SEMI-JOIN key reduction — a read in a base in memory copies one side of a join first, collects that
// side's DISTINCT key values, and pushes them as an `In` condition into the other leaf's read, so the leaf
// fetches only rows that can possibly join instead of the whole table. Appended LAST: the enum is runtime-only
// (never serialised), but keeping the existing ordinals stable costs nothing.
enum class ibQueryFilterOp { Equal, NotEqual, Like, Less, LessEqual, Greater, GreaterEqual, In };

struct ibQueryCondition
{
	std::shared_ptr<const ibBackendQueryColumn> m_col;   // null = the row-key column; with m_path = the path LEAF
	// THE comparison/filter operator — ONE field now (the former m_comparison Eq/Ne + the m_explicitOp toggle
	// + the m_op Like/Less/... are collapsed). Equal is the default; Where/WhereCompare/WhereLike all just set
	// this. Providers read it directly (FilterOpToBinOp / the RAM switch); no branch.
	ibQueryFilterOp             m_op = ibQueryFilterOp::Equal;
	ibValue                     m_value;

	// The `In` operand set — the ONLY op that reads this instead of m_value. An EMPTY set with m_op == In is
	// the empty IN, i.e. matches nothing (SQL `x IN ()` has no legal spelling, so both renderers short-circuit
	// to FALSE rather than emitting it). NULL never belongs here: a NULL key matches nothing in an equi-join,
	// and `IN (…, NULL)` is the classic SQL trap — the producer strips nulls before filling this.
	std::vector<ibValue>        m_values;

	// ⭐⭐ HOW FAR DOWN THE VALUES REACH — and, when it is not `Elements`, m_values holds the values AS
	// NAMED rather than the subtree they stand for.
	//
	// A condition handed to a SOURCE needs it — an accounting register asked for accounts «in hierarchy»
	// reports the subordinates UNDER the account that was named, and to fold like that it has to know which
	// account was named and how far down was asked. Expanded first, that question is unanswerable: twenty
	// accounts arrive and nothing says which one they roll into.
	//
	// And a condition that only SELECTS rows carries it too, down to whoever filters them (2026-09-29): the
	// database provider has the server walk the subtree (dbTableProvider BuildSubtreeIn, WITH RECURSIVE) or
	// reads it there when the driver cannot; the side that filters rows in memory reads it before any cell is
	// compared (queryProvider SubtreeResolved). The lowering expands it itself only inside an EXPRESSION (a
	// CASE's WHEN), which any side may evaluate. A cell that still meets one refuses in words
	// (RefuseNamedHierarchy): compared as named, the values would lose every subordinate.
	ibQueryDimUnfold            m_unfold = ibQueryDimUnfold::Elements;

	// Reference DOT-WALK: when non-empty, this condition filters the LEAF attribute of a reference
	// path (Producer.Region -> {Producer, Region}). Every non-leaf segment is a single-target
	// reference column the provider auto-joins (the SAME join SelectPath builds, deduped by prefix);
	// the leaf (== m_col) is compared on the joined target. Empty = a plain column on the main source.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;

	// SEMI-JOIN render tag (behavioural, like m_path — NOT provenance): render this dot-walk condition as a
	// correlated EXISTS instead of a projection JOIN, so it FILTERS (once/zero per row) without multiplying.
	// Raised by the RLS decorator (ibValueQueryDecorator) on every condition it folds — so an RLS restriction
	// is a semi-join on READS too, not just writes; a user's own dot-walk stays a JOIN. The provider ORs it
	// with the call-level pathAsExists: (pathAsExists || m_asExists). See access-policy-rls.md (read→EXISTS).
	bool m_asExists = false;

	// COMPUTED left-hand side (WHERE Qty * Price > value, a CASE …): when set, the provider lowers
	// the expression via BuildColumnExpr and compares it to m_value — m_col stays null, m_path empty.
	// The statement lowers it — the base's, or a base in memory's for a computed source; over a JOIN
	// the lowering computes it one level down (GateComputedExpr). Declared after m_path so the flat
	// struct stays POD-ordered.
	std::shared_ptr<struct ibQueryColumnExpr> m_expr;

	// …AND A COMPUTED RIGHT-HAND SIDE, when the other side is not a constant either: `WHERE
	// ActionPeriod < RegistrationPeriod` compares two fields of one row. Set only together with m_expr,
	// and m_value is then unused — the provider compares the two lowered expressions, the RAM evaluator
	// the two values it reads off the row.
	std::shared_ptr<struct ibQueryColumnExpr> m_valueExpr;

	// RLS `restrict … join …` SEMI-JOIN payload: when set, this condition IS a correlated EXISTS over the
	// inner permission source (m_col / m_value / m_path all unused). The provider renders it FIRST in
	// BuildConditionExpr, so it rides EVERY WHERE path (read single / co-located / write / aggregate) — no
	// missed site can leave a write or a join-query unrestricted. See ibSemiJoinExists + access-policy-rls.md.
	std::shared_ptr<struct ibSemiJoinExists> m_semiJoin;
};

// A query-native ORDER BY item: a COLUMN (null = the row-identity / reference
// sort, i.e. the queryable's row-key column) + direction. m_path (non-empty) sorts on the LEAF of a
// reference dot-walk path (== m_col), joined like a dot-walk filter / projection.
struct ibQuerySortItem
{
	std::shared_ptr<const ibBackendQueryColumn> m_col;   // null = row-key (reference/PK) sort; with m_path = the path LEAF
	bool                        m_ascending = true;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;     // reference dot-walk path (empty = plain column)

	// COMPUTED sort (ORDER BY <expression> — a CASE, arithmetic, or a bare value/&parameter): when set, the
	// provider lowers it via BuildColumnExpr and sorts on the resulting expression — m_col stays null, m_path
	// empty. Single-source DB reads only (the L4 lowering gates it), like the computed WHERE side; a computed
	// sort cannot be a keyset key, so a paged read cannot page by it (the text-query full read is the user).
	std::shared_ptr<struct ibQueryColumnExpr> m_expr;

	// ⭐⭐ SORTING BY A FOLD — `ORDER BY SUM(Qty) DESC`, i.e. "the biggest first", which is what a
	// TOP-N report is made of. It cannot be any of the three above: an aggregate is not a column of
	// the source (nothing to point at), and it is not an expression over one either — it exists only
	// AFTER the fold, under the name the projection gave it. So the sort names that OUTPUT.
	//
	// 🛑 Without it neither spelling worked: `ORDER BY SUM(M.Quantity)` answered "expected a column",
	// and `ORDER BY Qty` — the alias the query itself had just written — answered "unknown attribute
	// 'Qty' on source 'M'", because the resolver looks for attributes and an alias is not one
	// (measured 2026-09-04). A person asking for the top three items by turnover had no way to say it.
	//
	// Empty = an ordinary sort; the fields above say which of the three it is.
	ibString                    m_outputAlias;
};

// ==========================================================================
// ibQueryPredicate — an L3 WHERE predicate TREE (still L2-free: columns + values).
// The flat ibQueryCondition list AND-folds; this tree adds OR / NOT / IS NULL so L4 can
// express full boolean WHERE. The provider lowers it to the L2-1 IR (ibBinOp Or/And, ibNot,
// ibIsNull) — L3 stays L2-blind. IN expands to Or(Eq …) and BETWEEN to And(>=, <=) at the
// L4 lowering, so the tree needs no dedicated IN / BETWEEN node. (docs §23: door Where via L2-1.)
// ==========================================================================
// ⭐ `RefType` — DOES THIS COMPOSITE POINT AT THAT TABLE (`x REFS Document.Order`, and the
// `VALUETYPE(x) = TYPE(…)` that says the same thing). A predicate of its own rather than a leaf over
// a computed expression, because the two roads answer it from DIFFERENT MATERIAL and neither can
// borrow the other's: in SQL the answer is the reference's `_RTRef` field against the target's
// clsid, in RAM it is the cell VALUE's own class — a RAM table is keyed by column, and the physical
// fields a reference spreads into do not exist there at all. One question, two honest answers, and
// a kind is what lets each side give its own.
enum class ibQueryPredicateKind { Leaf, And, Or, Not, IsNull, RefType };

struct ibQueryPredicate;
using ibQueryPredicatePtr = std::shared_ptr<ibQueryPredicate>;

// …and the expression type, named here because an IS NULL may be asked ABOUT one (see m_expr below).
// The two are mutually recursive by nature — a CASE's arms are expressions and its WHENs predicates —
// so whichever is declared first forward-declares the other. (Defined in full further down.)
struct ibQueryColumnExpr;
using ibQueryColumnExprPtr = std::shared_ptr<ibQueryColumnExpr>;

struct ibQueryPredicate
{
	ibQueryPredicateKind m_kind = ibQueryPredicateKind::Leaf;

	ibQueryCondition            m_leaf;                 // Leaf — one col / op / value (Eq/Ne/ordered/LIKE)
	std::shared_ptr<const ibBackendQueryColumn> m_col;    // IsNull — the column (the path LEAF when m_path set)
	bool                        m_negated = false;      // IsNull — IS NOT NULL
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;    // IsNull / RefType — reference dot-walk path (empty = plain column)

	// ⭐ IsNull — …OR AN EXPRESSION, when what is asked about is not a column. `ISNULL(MIN(x), y)`
	// unfolds to `CASE WHEN MIN(x) IS NULL THEN y ELSE MIN(x) END`, and a FOLD is not a column: it is
	// read back by the name it was published under (ibQueryColumnExprKind::OutputRef). The same field
	// the neighbouring ibQueryCondition already carries for the same reason — a computed left-hand
	// side — so the two say "the thing being tested is an expression" the same way.
	//
	// ⚠ Set only inside an expression the RESULT evaluates (SetComputedOverRow); nothing hands such a
	// predicate to a provider, because the fold it reads has not happened when SQL is written.
	ibQueryColumnExprPtr        m_expr;

	// RefType — the TARGET TYPE, as the clsid a reference to it carries. A clsid rather than a
	// metaobject pointer: it is what is stored in the row and what a value answers with, so both
	// roads compare the same thing and neither has to reach for the metadata to do it.
	ibClassId                   m_refTypeClsid = 0;

	std::vector<ibQueryPredicatePtr> m_children;        // And / Or (N) · Not (1)

	static ibQueryPredicatePtr Leaf(const ibQueryCondition& cond) {
		auto p = std::make_shared<ibQueryPredicate>();
		p->m_kind = ibQueryPredicateKind::Leaf; p->m_leaf = cond; return p;
	}
	static ibQueryPredicatePtr Compose(ibQueryPredicateKind kind, ibQueryPredicatePtr a, ibQueryPredicatePtr b) {
		auto p = std::make_shared<ibQueryPredicate>();
		p->m_kind = kind; p->m_children = { a, b }; return p;
	}
	static ibQueryPredicatePtr Not(ibQueryPredicatePtr a) {
		auto p = std::make_shared<ibQueryPredicate>();
		p->m_kind = ibQueryPredicateKind::Not; p->m_children = { a }; return p;
	}
	static ibQueryPredicatePtr Null(const std::shared_ptr<const ibBackendQueryColumn>& col, bool negated,
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path = {}) {
		auto p = std::make_shared<ibQueryPredicate>();
		p->m_kind = ibQueryPredicateKind::IsNull; p->m_col = col; p->m_negated = negated;
		if (path.size() > 1) p->m_path = path;
		return p;
	}
	// …and the same test put to an EXPRESSION — see m_expr above.
	static ibQueryPredicatePtr NullExpr(ibQueryColumnExprPtr expr, bool negated) {
		auto p = std::make_shared<ibQueryPredicate>();
		p->m_kind = ibQueryPredicateKind::IsNull; p->m_expr = std::move(expr); p->m_negated = negated;
		return p;
	}
	// `<col> [NOT] REFS <type>` — the type test. The TARGET travels as its clsid, which is what both
	// roads compare against: the stored `_RTRef` in SQL, the value's own class in RAM.
	static ibQueryPredicatePtr RefType(const std::shared_ptr<const ibBackendQueryColumn>& col, ibClassId target, bool negated,
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path = {}) {
		auto p = std::make_shared<ibQueryPredicate>();
		p->m_kind = ibQueryPredicateKind::RefType; p->m_col = col; p->m_negated = negated;
		p->m_refTypeClsid = target;
		if (path.size() > 1) p->m_path = path;
		return p;
	}
};

// A SEMI-JOIN restriction — RLS `restrict s in Source join a in Inner on s.k <op> a.k`: the outer row
// passes IFF a permitting row EXISTS in the inner. Rendered as a CORRELATED EXISTS (a FILTER — once/zero
// per row — never a multiplying JOIN). The inner is a FULL query: its own WHERE / dot-walk / captured
// runtime Params ride along via m_where (lowered vs m_inner). The outer+inner key columns + op form the
// correlation. Held on the builder (parallel to the flat conditions) and appended to the WHERE by the
// provider, so it goes SERVER-SIDE in the one main statement. (docs/private/access-policy-rls.md — semi-join.)
struct ibSemiJoinExists
{
	std::shared_ptr<const ibBackendQueryable>   m_inner;                // the permission source (a real register / table)
	ibQueryPredicatePtr                         m_where;                // the inner's OWN conditions, lowered vs m_inner (null = none)
	std::shared_ptr<const ibBackendQueryColumn> m_outerKey;             // s.k — correlation column on the OUTER (main) source
	std::shared_ptr<const ibBackendQueryColumn> m_innerKey;             // a.k — correlation column on the INNER
	ibQueryFilterOp                             m_op = ibQueryFilterOp::Equal;   // correlation comparison (Equal default; FilterOpToBinOp at render)
	bool                                        m_negated = false;      // NOT EXISTS — `x NOT IN (SELECT k …)`; its form is the server's (ibSqlFeatures::m_antiJoin)
	// ⭐ …AND THE REST OF A ROW — `(a, b) IN (SELECT x, y …)`: each further pair is one more equality of the
	// correlation, held as the first pair is, the way a join holds its further key parts (ibJoinOn::m_alsoOn).
	struct ibSemiJoinKeyPart {
		std::shared_ptr<const ibBackendQueryColumn> m_outerKey;
		std::shared_ptr<const ibBackendQueryColumn> m_innerKey;
	};
	std::vector<ibSemiJoinKeyPart> m_alsoKeys;
};

// ==========================================================================
// ibQueryColumnExpr — an L3 COMPUTED-COLUMN expression TREE (L2-free: columns + values + ops). A plain
// projection is a single column; this lets a projection COMPUTE — arithmetic (a * b - c) and a searched
// CASE (CASE WHEN <predicate> THEN <expr> … ELSE <expr> END). The provider lowers it to the L2-1 IR
// (ibBinOp Add/Sub/Mul/Div/Mod, the L2-1 Case node) and projects it AS the output alias; the column-based
// door stays L2-blind. WHEN conditions reuse the ibQueryPredicate tree. (docs §23 — computed columns.)
// ==========================================================================
// PeriodTrunc — "the start of the <unit> containing m_lhs". Lowers to the L2-1 node of the same
// name, which the dialect's truncation map spells. It is here so a query can GROUP BY month
// without its author naming an engine — and so a totals REBUILD can group the movements by
// exactly the expression the maintenance trigger keys rows with. Two paths, one definition; a
// second notion of "start of the month" would silently split rows the trigger had merged.
// ⭐⭐ `WindowAgg` — AN AGGREGATE OVER AN AREA OF ITS OWN, computed by the SERVER.
//
// This is the one figure of a report the DBMS can compute even where the FOLD cannot be pushed down:
// `SUM(x) OVER (PARTITION BY <the levels above it>)` returns a value per ROW, so it needs neither
// ROLLUP nor GROUPING SETS — and windows are on in every engine we speak to (Firebird FB3+,
// PostgreSQL, SQLite 3.25+), while ROLLUP is PostgreSQL alone.
//
// Inside its area the value is CONSTANT, which is what makes it usable on a heading: the node folds
// it with MIN and gets the value itself back. (docs/private/query-language-arc.md §27)
// ⭐⭐ `OutputRef` — A COLUMN OF THE FINISHED RESULT, READ BY THE NAME IT WAS PUBLISHED UNDER.
//
// Every other kind here reads a SOURCE row. This one reads an OUTPUT: the figure an aggregate left
// behind. That is what lets an expression stand OVER a fold — `ISNULL(MIN(Period), &Till)`,
// `DATEDIFF(a, MIN(b), Day)`, `MAX(x) * 2` — without the fold learning anything: the aggregate is
// registered exactly as it would be on its own, and the expression is evaluated afterwards, over the
// group row, reading it by its alias.
//
// ⭐ BY NAME BECAUSE BOTH ROADS ALREADY PUBLISH IT THAT WAY. The RAM fold gives each aggregate a
// synthetic id and names it by alias ("aggregates read by alias NAME"); the server road reads it off
// the cursor under the alias the statement wrote. So the one thing the two agree on is the NAME —
// which is therefore what this node holds. Asking for a column object instead would need the fold to
// hand one back, and the two roads would have to agree on that too.
//
// ⭐⭐ `ValueAsk` — A QUESTION PUT TO THE VALUE, not to the database.
//
// `PRESENTATION(x)` is what the METATYPE says a value shows (GenerateDataDesc — it reads the loaded
// object and answers in its own words), and `VALUETYPE(x)` is the type the value carries. Neither is
// a reading of a field, so neither can be rendered into SQL at all: the input column is projected and
// the question is put here, to the value that came back.
//
// `CAST(x AS Number(15, 2))` is the fourth such question — what the value IS as that type — and it is
// answered the way a typed field answers it when a value is written into one (AdjustValue), so a query
// and a script bring a value to a type alike.
enum class ibQueryColumnExprKind { Column, Const, Arith, Case, PeriodTrunc, PeriodEnd, DateAdd, DateDiff,
                                  DatePart, Substring, WindowAgg, OutputRef, ValueAsk };

// WHAT IS ASKED OF THE VALUE. The questions differ in what is asked, never in how it is answered, and a
// separate kind each would be as many copies of the same walk. `AsType` reads its type from m_asType.
enum class ibQueryValueAsk { Presentation, RefPresentation, ValueType, AsType };

// ⭐ THE CALL A WINDOW MAKES — named as a CONCEPT here, spelled by the provider, exactly as
// ibTotalsPeriod is. The five folds and the two places sit in one enum because they differ
// only in whether they take an input, which the expression already says by having one or not.
enum class ibQueryWindowFn { Sum, Count, Min, Max, Avg, RowNumber, Rank };

// …AND WHICH ROWS IT FOLDS:
//
//   Whole   — all that share its fields: the denominator of a share.
//   Range   — of those, through THIS row and every row that shares its sort key: a running total, where three movements
//             stamped with one period are one period's worth of stock, in any order.
enum class ibQueryWindowFrame { Whole, Range };
// Concat is a '+' the lowering typed a string (TypeOfExpr): Firebird dialect 3 refuses '+' on VARCHAR.
enum class ibQueryColumnArithOp { Add, Concat, Sub, Mul, Div, Mod };

struct ibQueryColumnExpr;
using ibQueryColumnExprPtr = std::shared_ptr<ibQueryColumnExpr>;

struct ibQueryColumnExpr
{
	ibQueryColumnExprKind       m_kind = ibQueryColumnExprKind::Column;

	std::shared_ptr<const ibBackendQueryColumn> m_col;    // Column — the source column (its FIRST sql field)
	ibString                    m_field;                  // Column — ONE named physical field of it (empty = the first)
	ibValue                     m_const;                  // Const — a literal value

	ibQueryColumnArithOp        m_arith = ibQueryColumnArithOp::Add;   // Arith
	ibQueryColumnExprPtr        m_lhs, m_rhs;                          // Arith

	// Case — searched WHEN(predicate) -> THEN(expr) pairs in order, + optional ELSE.
	std::vector<std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>> m_cases;
	ibQueryColumnExprPtr        m_else;

	// PeriodTrunc / PeriodEnd / DateAdd / DateDiff — the unit the operation is measured in. Same
	// principle as everything else here: the expression names the CONCEPT, the dialect owns the
	// spelling.
	ibTotalsPeriod              m_periodUnit = ibTotalsPeriod::Month;

	// DatePart — WHICH piece of the date. A different enum from the unit above, for the reason its
	// declaration gives: "truncate to month" and "which month" share a word and no meaning.
	ibDatePart                  m_datePart = ibDatePart::Year;

	// DateAdd — how many units (m_args[0]); Substring — from where and for how long (m_args[0..1]).
	// A vector rather than more named fields: these are ordinary arguments in written order, and the
	// node that reads them knows what it asked for.
	std::vector<ibQueryColumnExprPtr> m_args;

	// OutputRef — the published NAME of the result column this node reads (an aggregate's alias).
	ibString                    m_outputName;
	// ValueAsk — which question is put to m_lhs's value, and for `AsType` the type it is brought to.
	ibQueryValueAsk             m_valueAsk = ibQueryValueAsk::Presentation;
	ibTypeDescription           m_asType;

	// WindowAgg — the call applied to m_lhs, partitioned by m_partition, ordered by m_windowOrder.
	//
	// ⭐ THE CALL, AS A CONCEPT — the provider spells it, exactly as it spells a period truncation.
	// A ranking call takes no input, and that is said by m_lhs being null rather than by a flag.
	//
	// 🛑 It was a wxString holding "SUM" / "ROW_NUMBER" for an hour, and that was a leak upward: the
	// word happened to be the same in the language and in SQL, which is a coincidence and not a
	// licence for this tier to carry the DBMS's spelling (Max, 2026-08-27: "no leaks between the
	// storeys").
	ibQueryWindowFn                       m_windowFn = ibQueryWindowFn::Sum;
	// An EMPTY partition is legitimate and means the whole result — the figure over everything, which
	// is what "the share of the report" is measured against.
	std::vector<ibQueryColumnExprPtr>     m_partition;
	// …and the ORDER within the partition, which is what makes "up to this row" mean anything. Empty
	// = the fold takes the partition whole, which is what a plain total over an area is.
	std::vector<std::pair<ibQueryColumnExprPtr, bool>> m_windowOrder;   // expression + ascending
	// The frame — this tier's own enum, mapped to the engine's by the provider (same leak, same fix).
	ibQueryWindowFrame                    m_windowFrame = ibQueryWindowFrame::Whole;

	// ⭐⭐ ONE FIELD OF A COMPOSITE COLUMN, NAMED. A plain Col() reduces to the column's FIRST value
	// field, which is the right answer for everything that has one value — a number, a date, a
	// reference read as a whole. It is the wrong answer for a column whose value is spread across
	// several fields and has to be REBUILT on the other side: a CASE over an accounting register's
	// dimension slot must be written once PER FIELD (the type tag, each admissible type's field,
	// a reference's pair), all projected under one prefix, so the reader can reassemble the value
	// through GetColumn(prefix, col). Reduced to the first field it would carry the type tag
	// and nothing else — a column that plainly reports a reference and returns a number.
	//
	// Empty name = the first value field, i.e. exactly what Col() has always meant.
	static ibQueryColumnExprPtr ColField(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& field) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::Column; e->m_col = col; e->m_field = field; return e;
	}
	static ibQueryColumnExprPtr Col(const std::shared_ptr<const ibBackendQueryColumn>& col) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::Column; e->m_col = col; return e;
	}
	// ⭐ `SUM(<arg>) OVER (PARTITION BY <partition>)` — see the note on the kind. The function is the
	// door's own enum, so nothing here re-spells what an aggregate is called; the partition is the
	// PREFIX of levels the figure belongs to, which the lowering derives from the area's ADDRESS.
	static ibQueryColumnExprPtr WindowAgg(ibQueryWindowFn fn, ibQueryColumnExprPtr arg,
	                                      std::vector<ibQueryColumnExprPtr> partition,
	                                      std::vector<std::pair<ibQueryColumnExprPtr, bool>> order = {},
	                                      ibQueryWindowFrame frame = ibQueryWindowFrame::Whole) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::WindowAgg;
		e->m_windowFn = fn;
		e->m_lhs = std::move(arg);
		e->m_partition = std::move(partition);
		e->m_windowOrder = std::move(order);
		e->m_windowFrame = frame;
		return e;
	}
	static ibQueryColumnExprPtr Const(const ibValue& v) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::Const; e->m_const = v; return e;
	}
	static ibQueryColumnExprPtr Arith(ibQueryColumnArithOp op, ibQueryColumnExprPtr a, ibQueryColumnExprPtr b) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::Arith; e->m_arith = op; e->m_lhs = a; e->m_rhs = b; return e;
	}
	static ibQueryColumnExprPtr PeriodTrunc(ibQueryColumnExprPtr expr, ibTotalsPeriod unit) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::PeriodTrunc; e->m_lhs = expr; e->m_periodUnit = unit; return e;
	}
	// ⭐ THE REST OF THE CALENDAR, on exactly the terms PeriodTrunc set: this tier names the
	// operation and its unit, the provider spells it, and the RAM evaluator answers the same thing
	// in C++. Four factories rather than one with a discriminator, because a caller that says
	// `DateDiff(a, b, Day)` should not have to name the kind twice.
	static ibQueryColumnExprPtr PeriodEnd(ibQueryColumnExprPtr expr, ibTotalsPeriod unit) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::PeriodEnd; e->m_lhs = expr; e->m_periodUnit = unit; return e;
	}
	static ibQueryColumnExprPtr DateAdd(ibQueryColumnExprPtr expr, ibTotalsPeriod unit, ibQueryColumnExprPtr count) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::DateAdd; e->m_lhs = expr; e->m_periodUnit = unit;
		e->m_args.push_back(std::move(count));
		return e;
	}
	static ibQueryColumnExprPtr DateDiff(ibQueryColumnExprPtr from, ibQueryColumnExprPtr to, ibTotalsPeriod unit) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::DateDiff; e->m_lhs = from; e->m_rhs = to; e->m_periodUnit = unit; return e;
	}
	static ibQueryColumnExprPtr DatePart(ibQueryColumnExprPtr expr, ibDatePart part) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::DatePart; e->m_lhs = expr; e->m_datePart = part; return e;
	}
	static ibQueryColumnExprPtr Substring(ibQueryColumnExprPtr expr, ibQueryColumnExprPtr from, ibQueryColumnExprPtr len) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::Substring; e->m_lhs = expr;
		e->m_args.push_back(std::move(from));
		e->m_args.push_back(std::move(len));
		return e;
	}
	// The figure a fold left behind, named by the alias it was published under — see OutputRef above.
	static ibQueryColumnExprPtr OutputRef(const ibString& name) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::OutputRef; e->m_outputName = name; return e;
	}
	// A question put to the value — see ValueAsk above.
	static ibQueryColumnExprPtr ValueAsk(ibQueryColumnExprPtr expr, ibQueryValueAsk ask) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::ValueAsk; e->m_lhs = std::move(expr); e->m_valueAsk = ask; return e;
	}
	// …and the one that carries a type: the value as `type` — see ibValueAsType.
	static ibQueryColumnExprPtr AsType(ibQueryColumnExprPtr expr, const ibTypeDescription& type) {
		ibQueryColumnExprPtr e = ValueAsk(std::move(expr), ibQueryValueAsk::AsType);
		e->m_asType = type; return e;
	}
	static ibQueryColumnExprPtr Case(std::vector<std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>> cases,
	                                 ibQueryColumnExprPtr otherwise) {
		auto e = std::make_shared<ibQueryColumnExpr>();
		e->m_kind = ibQueryColumnExprKind::Case; e->m_cases = std::move(cases); e->m_else = otherwise; return e;
	}
};

// One computed projection: an expression + its output alias (read back by GetColumn(alias)).
struct ibQueryColumnSelect
{
	ibQueryColumnExprPtr m_expr;
	ibString             m_alias;

	// ⭐⭐ …AND WHERE ITS INPUTS LANDED, for an expression the RESULT evaluates.
	//
	// A projected column does not come back under its own physical field names: the statement writes
	// `<its fields> AS <prefix>…`, and the reader takes it back by that PREFIX — one scalar field for
	// a primitive, the whole reassembled spread for a reference or an enum. An expression evaluated
	// over the finished row therefore cannot look its inputs up the way a source row would; it has to
	// be told where each one was put.
	//
	// 🛑 Without this the questions answered here came back EMPTY rather than wrong, which is worse:
	// `PRESENTATION(Currency)` returned seven blank cells and no complaint (measured 2026-09-06). The
	// value was in the row under a name nobody had told the evaluator about.
	struct Input {
		std::shared_ptr<const ibBackendQueryColumn> m_col;   // what the expression names
		ibString                    m_prefix;             // …and what the statement called it
		bool                        m_object = false;     // read as a whole value (reference / enum), not one field
	};
	std::vector<Input>   m_inputs;
};

// ⭐⭐ ONE PUBLISHED COLUMN OF A NESTED QUERY — the name the outer world uses, and how to read it.
//
// A nested table's columns ARE its output, and the lowering already computes that output exactly
// (the schema it hands back from every select). Deriving them a second time from the door's internals
// is what went wrong three times over: a plain column arrives under its own name, a DOT-WALK under an
// alias with no column of its own, a COMPUTED expression the same, and a GROUP BY key without ever
// entering the select list at all. Four shapes, four chances to miss one — and each miss looked like
// "unknown attribute" about a name the inner query plainly declares.
//
// So the wrapper is TOLD its output instead of guessing it.
struct ibSubqueryOutput
{
	ibString                    m_name;            // what the outer query writes
	// read through this column… Held: the inner SELECT's schema is a local of the function that builds this list, and
	// a wrapper holding a bare pointer to a column it minted read through freed memory (2026-08-19: the row values
	// came back EMPTY, which folded 56 rows into one group and printed a blank report).
	std::shared_ptr<const ibBackendQueryColumn> m_col;
	ibString                    m_alias;           // …or by this name, when the door has no column for it
	
	// …or, for a reference / enum / composite leaf, reassembled from the field spread projected under
	// this prefix. THE SAME THREE-WAY RULE the selection reader uses (queryLowering, MaterialiseInto):
	// prefix first, then alias, then the column. A nested table reads its rows the one way its own
	// schema is read, or the value arrives as one field of an object instead of the object.
	ibString                    m_objectPrefix;
	ibTypeDescription           m_type;            // empty = unknown (a computed expression)

	// ⭐ WHETHER WHAT IT READS MAY BE SHOWN (feature options) — the inner schema's answer
	// (ibQueryOutputColumn::m_available). `m_col` may be a walk's leaf, which answers for itself alone.
	bool                                  m_available = true;
	// …and what it is in a balance — the inner schema's answer too (ibQueryOutputColumn::GetBalanceRole): the query's
	// own `ROLE` where it said one, else the column's. With a period's seniority beside it.
	ibBalanceRole                         m_balanceRole = ibBalanceRole::None;
	int                                   m_periodRank  = 0;
};

// ==========================================================================

// ⭐ A READING IS BORN HELD, so it can hand ITSELF to what it builds — shared_from_this(), the same share its
// owner keeps — rather than a bare `this` the built thing would outlive.
class BACKEND_API ibBackendQueryable : public std::enable_shared_from_this<ibBackendQueryable>
{
public:

	virtual ~ibBackendQueryable() = default;

	// --- the queryable VENDS its provider ('the table generates its engine') ----
	// L3 (the door) is metadata-BLIND: it pulls a provider from here and runs the
	// query through the ibBackendQueryProvider ABSTRACTION — never naming a concrete
	// provider, never touching L2-1. The provider holds ALL the L2-1 + metadata->physical
	// lowering. The DB families share one default (a stateless static DB provider);
	// computed queryables (slice / balance / turnover) OVERRIDE this to vend their own
	// (a static computed provider). The default impl lives in queryable.cpp and hands back
	// ibDbTableProviderInstance(). (docs/private/query-language-arc.md §22.4)
	virtual ibBackendQueryProvider& GetProvider() const;

	// --- name resolution (COLUMNS — L3-clean) ---------------------------
	// The queryable resolves a reference to a COLUMN, never a metaobject attribute: the
	// attribute type belongs to ibBackendRowReader (the DB materialisation contract), not to
	// this L3 interface. The L4 text parser feeds a NAME; ResolveColumnByName yields the
	// source's own column object. Attribute-level resolution (the DB field machinery) is
	// reached, when needed, via AsRowReader(). (docs/private/query-language-arc.md §22.4b)

	// Does THIS source contain the column? — column->leaf routing for multi-source composition
	// (which leaf a Where / join-key / output column belongs to). Default: the column is one of
	// OUR columns (by name, then the id), as a type description contains a type (ContainType). (docs §22.1)
		// Identity by model-id, NOT merely by name: two joined sources can each expose an attribute with
		// the SAME name (e.g. "Reference"), and a name-only check would let BOTH claim the other's column —
		// a join would then read a foreign field off this leaf's own SELECT * (fld<id>_TYPE not found).
	// The model-id (attribute metaId) is unique within its package, and the column's package tells two
	// packages' apart, so each column belongs to exactly one. (Body in queryable.cpp.)
	virtual bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const;

	// What a column is called in THIS source's relation — the name its codec reads `<name><suffix>` under. Default: the
	// column's own; a composite answers a leaf's column with its twin's, under which its relation projects the leaf's
	// fields (composedQueryable.h). Asked by whoever reads a result of this source by the columns it was built from.
	virtual ibString GetPhysicalName(const std::shared_ptr<const ibBackendQueryColumn>& col) const {
		return col->GetPhysicalName();
	}

	// ALL columns this source exposes — for SELECT * (a nested subquery over `From(src)`
	// with no explicit Select list derives its columns from here), and the fields the query
	// constructor and the composer offer. A record source returns its attributes, a temp source
	// its temp columns. (docs §22 nested subquery)
	//
	// ⚠ EVERY SOURCE ANSWERS — no default. It had one, `{}`, and a source that resolved its one
	// column by name yet listed none (the constant) offered nothing to pick in the constructor, with
	// nothing to say why (2026-11-11). A source that cannot list its columns has none.
	//
	// ⭐ HANDED OUT AS THEY ARE HELD. Whoever keeps a column past the run keeps the share it was given; there is no
	// second question ("did you mint it — then give me its storage", ShareColumn) to ask the source first.
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const = 0;

	// The source's UNIQUENESS-KEY COLUMNS — the ONE authority for the write UPSERT match AND the
	// dot-walk self-reference key. The source owns its key: a record (catalog / document) returns
	// its DATA-REFERENCE attribute (the row's own _RRRef reference — unique; the provider reads
	// its Reference field for the join and its fields for the match); a register returns recorder
	// + line number + period (recorder-based) or period + dimensions (information register); a
	// constant its single RECORD_KEY column. It is ALSO the read keyset and the DELETE key: those
	// used to ask a second question (GetIdentitySort) that answered with a sort, and a sort stops
	// being a key the moment something else sorts first. Default: none. (docs §22.1)
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const { return {}; }

	// THIS source's own column with the given name — for UNION, where each branch supplies
	// the shared output columns BY NAME (catalog ∪ temp: each has its own "Code" column
	// object); null if absent.
	//
	// ⭐ A HELPER OVER THE LIST, NOT A SECOND ANSWER (Max, 2026-11-11: "you get the list of all the
	// columns anyway"). One of the columns GetQueryColumns lists, by name as the language compares
	// names (case aside) — and then the sort order, the one column a source has without listing it
	// (SELECT * must not carry it; a walk through a reference finds it by name). It was a virtual with
	// sixteen answers of its own, and the constant resolved a column it did not list: the constructor
	// offered nothing to pick. What a source can be asked by name is what it lists.
	std::shared_ptr<const ibBackendQueryColumn> ResolveColumnByName(const ibString& name) const;

	// --- physical layout -------------------------------------------------
	// The real backing table for the main row scan.
	virtual ibString GetQueryTableName() const = 0;

	// What this source IS inside a FROM clause, when it is not a plain table scan. Returning a
	// relation makes the provider emit `FROM (<that>) AS alias` instead of `FROM <table> alias` —
	// so the source becomes a DERIVED TABLE and everything around it (JOIN, WHERE, ORDER BY,
	// paging, RLS) stays ordinary SQL handled by the engine.
	//
	// Null (the default) = an ordinary table, scanned by GetQueryTableName().
	//
	// This is what keeps a parameterised reading on the server. A register's balance "as of a
	// date" is an aggregate over the totals view — the date cannot live in a view, so it lives in
	// this subquery; without the hook the whole result would have to be materialised into RAM
	// before it could be joined to anything, turning the most latency-critical reading in the
	// system into a transfer. The pattern is not new here: the information register's slice
	// already joins a nested MAX(period) aggregate through ibSubquery — this only lets a queryable
	// declare the same thing for itself.
	virtual ibQueryRelPtr GetSourceRelation(const ibString& alias) const { return nullptr; }

	// This source's guid — a metaobject-backed source answers its metaobject's, beside GetSourceMetaObject;
	// a temp table has a guid of its own; the base, a source with neither, has none. (queryable.cpp)
	virtual const ibUniqueKey& GetQueryTableGuid() const;

	// The USER-facing name (as in the metadata tree, e.g. "Enumeration3") — for the restructure change
	// ledger, NOT for SQL. A metaobject-backed source returns its metaobject's name; the default is the
	// physical table name (a temp / computed source has no friendlier name).
	virtual ibString GetQueryName() const { return GetQueryTableName(); }

	// This queryable's table id (the parent-reference blob / tree filter needs it) — answered the same way:
	// by the source that holds a metaobject, 0 by the base. The query layer's own number (core.h): a metaobject's is
	// its APPLICATION'S metaId (ibValueMetaObject::GetAppMetaId) — the application's factory and its schema hold every
	// package's tables, and two packages both number from 1000.
	virtual ibQueryId GetQueryTableId() const;
	// The metadata context the DB provider needs to reconstruct a column's value WITHOUT the
	// attribute: a reference column rebuilds its ibValueReferenceDataObject from (clsid, blob) via
	// metaData->GetTypeCtor, an enum its variant via metaData->Create*. A metaobject-backed source
	// returns its own metadata; a temp / subquery / computed source has none (column-based reads
	// over them are raw / primitive, no reference reconstruction). (docs/private/query-language-arc.md §22.4b)
	virtual const ibMetaData* GetMetaData() const { return nullptr; }

	// The metaobject BEHIND this queryable (a catalog / document / register …) — a metadata-backed queryable holds
	// it; a temp / subquery / computed source has none. The dynamic list forwards its GetSourceMetaObject THROUGH
	// here so the front reads the source's icon / presentation off the metaobject (as every source object does).
	virtual const class ibValueMetaObjectGenericData* GetSourceMetaObject() const { return nullptr; }

	// --- row identity ------------------------------------------------------
	// ⭐⭐ ONE KEY AUTHORITY — GetPrimaryKeyColumns below, and nothing beside it.
	//
	// There used to be a second answer here (GetIdentitySort: the columns that give a cursor a total
	// order, "the last one is unique"). Both described the same fact — what identifies a row — and the
	// duplicate did the damage a duplicate does: consumers wanting a KEY reached for the tail of a
	// SORT, which is the same thing only while nothing else sorts first. An enumeration ordering itself
	// by Order put a number there, and every reader of that tail read a number as identity.
	//
	// The keyset tail is now taken from the primary key directly (ibDataQueryBuilder::EffectiveSort),
	// which is where it always belonged: the key IS the tiebreaker, so there was never a second
	// question to ask. Likewise no GetRowKeyColumn / IsReferenceAttribute / GetReferenceKeyColumn.


	// Reference dot-walk target resolution moved to the PROVIDER (ibDbTableProvider — the one metadata
	// owner): callers use queryable->GetProvider().ResolveReferenceTarget(queryable, col). The queryable
	// names no metadata; it only vends GetMetaData(), which the provider reads. (docs §22 dot-walk)

	// The PARENT-reference column of a hierarchical record source (the parent attribute) — paired with
	// GetPrimaryKeyColumns().front() (the self-reference) it gives the source's own parent-ref hierarchy.
	// Null for a flat / non-record source. Used to unfold a TotalBy(refField, Hierarchy) dimension: the
	// target catalog's parent-map is read through ITS GetHierarchyColumn. (docs/private/query-language-arc.md §22.1b)
	virtual std::shared_ptr<const ibBackendQueryColumn> GetHierarchyColumn() const { return nullptr; }

	// ⭐⭐ THE ARRANGEMENT ITSELF — one value, four states (`ibHierarchyType`, backend_core.h), and
	// every caller reads off it the distinction it actually needs:
	//
	//   is there a parent to walk        — anything but `eNone`      (grouping, IN HIERARCHY)
	//   does a LIST walk it as a tree    — `eItems` / `eFolders`
	//   may an ITEM hold items           — `eItems`
	//
	// (`eItems` is the tree of peers — a chart of accounts, an account under an account; `eParentOnly`, no
	// longer offered, records a parent and builds nothing on it. Max, 2026-09-29.)
	//
	// It used to be handed out as booleans, one per question, and a boolean is a PROJECTION: it
	// answers what its author needed and silently answers something else for the next caller. Both
	// mistakes that came of it were the same mistake — asked through `GetHierarchyColumn() != nullptr`,
	// a source first said "no parent" to the grouping and later "yes, drill" to the list. Nothing to
	// decide here: the source states its arrangement and the caller names the state it cares about.
	// (Asked once per fetch, not per row.)
	virtual ibHierarchyType GetHierarchyType() const { return ibHierarchyType::eNone; }
	// (GetFolderColumn REMOVED — folders are a folder-first SORT / IsFolder FILTER set at list creation, not a
	//  structural queryable column; the special engine mechanism kept is the HIERARCHY, not folders. — Max.)

	// Auto-join support (Join(b) without explicit columns) needs NO dedicated virtuals: the
	// composer derives a null-key join from the COLUMNS — a referencing column (one whose
	// ResolveReferenceTarget is the other source) on one side, matched to the other side's
	// SELF-REFERENCE column (the front of its GetPrimaryKeyColumns — its data-reference, own
	// _RRRef). A non-reference source exposes no key, so a Join over it needs explicit keys.
	// (docs/private/query-language-arc.md §22.1)

	// --- DB-row materialisation: NOT here ---------------------------------
	// Materialising a value from a physical DB row needs the metaobject attribute + the L1
	// result set — neither of which this L3 interface may name. The whole concern lives in
	// the PROVIDER (the L3<->L2-1 layer): it receives the COLUMN, static_casts it to the
	// metaobject attribute internally, and calls the existing GetValueAttribute /
	// SetValueAttribute. L3 just names columns; the provider knows how. (docs §22.4b)

	// --- computed (RAM) queryables ---------------------------------------
	// The main queryable (and the record families) is read by a physical DB scan.
	// A COMPUTED virtual table — a calculation register's base, a turnover no surface keeps — is a
	// SELF-CONTAINED relation: its own filters (period, dimensions) are baked into
	// the instance's constructor, and it produces its rows in RAM. You construct
	// one, hand it to From(), and L3 reads it like any source — it vends the
	// computed provider (GetProvider; ibBackendQueryProvider::IsComputedInRam), which
	// builds the selection from ComputeRows() instead of a scan. So the same door
	// reads physical and computed sources alike, and the computed result is a RAM
	// relation L3 can join. The instance is call-scoped (it carries one query's
	// filters). `extra` is any further door conditions to compose on top
	// (post-filter) — ADVISORY: an implementation may push them into its own compute
	// to build fewer rows, but the caller (ibComputedProvider) applies them over the
	// result regardless, so ignoring them costs speed, never correctness. It is no
	// longer "empty for now": the semi-join key reduction pushes an `In` filter
	// through it. (docs/private/query-language-arc.md §22.4d, §22.6 — RAM-set.)
	//
	// Produces the computed rows as L3's OWN table (ibQueryRamTable) — NOT a runtime
	// ibValueModelTable. The register's Compute* builds it directly; a runtime-sourced temp
	// table converts its model into one at this boundary. (docs/private/query-language-arc.md §22.6)
	virtual ibQueryRamTable ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const { return ibQueryRamTable(); }
	// (The cell-UPSERT write path was removed: a RAM list now edits its LIVE storage rows directly — the node
	// IS the storage row — so there is no display-copy to write back through the queryable. See ibDataRamComposer.)

	// ⭐ WHAT THIS SOURCE IS CALLED INSIDE THE STATEMENT, when that differs from the table.
	//
	// Empty (the default) means "the table name is its own qualifier" — true of every source that
	// appears once. A source that is a SECOND reading of a table already in the FROM cannot be
	// qualified by the table name (both readings would answer to it), so it names itself here and
	// the SQL road scans it as `T AS <this>` and qualifies its columns with it. One question, asked
	// of the source, so no road has to know WHY a name differs. (ibAliasQueryable, below)
	//
	// ⚠ LAST IN THE CLASS ON PURPOSE — a virtual inserted among the others renumbers every slot
	// after it, and a partially-rebuilt tree then calls through the wrong one: the stack does not
	// unwind and the frame pointer reads as a code address. New optional virtuals go here.
	virtual ibString GetQueryTableAlias() const { return ibEmptyString; }

	// ⭐⭐ THE COLUMN THIS SOURCE'S ROWS ARE ORDERED BY — what a sort by a REFERENCE to it sorts by
	// (ibDataQueryBuilder::OrderBy). Not a field but the list of them, made a column the way a document's
	// moment is: a catalog by what it is presented by and then the reference, a document by its date and then
	// the reference, an enumeration by its declared order and then the reference (ibBackendColumnSortOrder).
	// Null (the default): no order of its own, and a reference to it sorts by its identity. (Appended after
	// the one above, for the same reason.)
	virtual std::shared_ptr<const ibBackendQueryColumn> GetSortColumn() const { return nullptr; }

	// ⭐ MAY THIS USER READ IT — the facade the access policy asks of a source no metaobject stands behind; where one
	// does, its own right answers (ibValueMetaObjectGenericData::AccessRight_Show). Such a source is only ever read, so
	// this is its one right whatever the query does to the others. A refusal is the door's to raise, or under SELECT
	// ALLOWED to read as no rows. True (the default): a table in memory, a temp table, a nested query — what they hold
	// was allowed where it came from. (Appended last, for the reason above.)
	virtual bool CanRead() const { return true; }

	// …AND WHETHER ITS ROWS (ComputeRows) MAY GO INTO THE BASE — a temp table of the base the read is sent to, where it
	// can hold one (ibDataQueryBuilder::TrySemiJoin, ibTempTableManager::CanMaterialise). A table in memory told to stay
	// there says no (ibTempTableMode::Ram): what its cells hold may be what no base holds. (Appended last, as above.)
	virtual bool CanMaterialise() const { return true; }

	// …AND THE TYPE OF ONE OF ITS ROWS — what a row restriction tells sources apart by (`Source.Type`): a reference's
	// for an object's table, a record key's for a register's, and its register's for a register's reading (a balance is
	// the register's rows folded). 0 (the default): rows of no type — a temp table, a nested query. (Appended last.)
	virtual ibClassId GetClassType() const { return 0; }

	// …AND WHETHER THE USER'S ROW RESTRICTION IS IN ITS ROWS ALREADY — taken when the reading was made, inside the
	// fold (ibQueryReadColumns::m_restriction). The access policy then lays none over it: the column it names may not
	// be published any more. False (the default): the policy lays it, as over any table. (Appended last.)
	virtual bool IsRestricted() const { return false; }

	// …AND WHAT A PERSON KNOWS IT BY, as a column's GetSynonym: the synonym of the object whose table it is, a section's under its
	// object's, a register's reading - its register's. Its name (the default): no person was told of it. (Appended last.)
	virtual ibString GetQuerySynonym() const { return GetQueryName(); }
};

// ==========================================================================
// ibBackendQueryableHolder — the common interface for anything that VENDS an
// ibBackendQueryable. Catalogs, documents, charts, enumerations, registers,
// constants AND tabular sections all implement it (a metaobject HAS-A queryable;
// it no longer IS one). L4 and the door reach a metaobject's data uniformly through
// holder->GetQueryable(), without knowing the concrete metaclass — null when the
// metaobject has no queryable. (docs/private/query-language-arc.md §22.4e — decouple)
// ==========================================================================
class BACKEND_API ibBackendQueryableHolder
{
public:
	virtual ~ibBackendQueryableHolder() = default;
	// The MAIN TABLE — the source the dynamic list builds on (composer.FromSource,
	// columns / identity / parent all come from it; family-blind, register ≡ ref).
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const = 0;

	// (`UseCustomQuery` / `GetQueryText` / `GetKeyFields` REMOVED 2026-08-07 — never overridden,
	// never called. They came from an earlier reading in which an arbitrary query REPLACED the main
	// table, so the holder had to be asked which of the two it was and, having no table, to be told
	// its key by hand. That reading is gone: the main table is ALWAYS there and the query lives over
	// it, so the key is the main table's PK by construction and there is no second case to ask about.
	// The arbitrary query itself lives on the LIST, as its own properties, which is where the thing
	// the user edits belongs. See docs/private/query-constructor.md §7c.)
};

// ==========================================================================
// ibSubqueryQueryable — a SYSTEM queryable (built-in, not metaobject-backed, like the temp
// table): a NESTED QUERY as a first-class source —
//     From( ibSubquery(inner), "sub" )  ->  SELECT * FROM (SELECT * FROM name) AS sub
// The inner query is RUN and its rows materialised into an ibQueryRamTable, so the outer
// query reads / filters / joins / unions / totals over it like any computed source. It is a
// pure L3 construct — it names no attribute, no L1 cursor (it is a computed/RAM source, so
// AsRowReader() stays null). Columns = the inner explicit Select(col, alias) list, or — for
// SELECT * — the inner PRIMARY source's full column set (GetQueryColumns). The bodies that touch
// ibDataQueryBuilder live out-of-line (queryComposer.cpp), so this header forward-declares
// the inner door only. (docs/private/query-language-arc.md §22 nested subquery)
// ==========================================================================
class BACKEND_API ibSubqueryQueryable : public ibBackendQueryable
{
public:
	// Copies the inner query (owned). topCount > 0 limits the materialised rows (SELECT TOP n in the
	// branch / subquery text). An AGGREGATE inner query (GroupBy / aggregates) is detected from the
	// builder: the exposed columns become its GROUP BY keys + one owned SYNTHETIC numeric column per
	// aggregate alias, ComputeRows runs SelectAggregate, and the outer's pushed-down conditions apply
	// as a RAM post-filter (they reference POST-aggregation output — HAVING semantics).
	explicit ibSubqueryQueryable(const ibDataQueryBuilder& inner, long topCount = 0);
	// …AND THE HONEST ONE: built from the inner select's OUTPUT SCHEMA, which is what this table
	// publishes. The derivation above stays for callers that have no schema at hand.
	ibSubqueryQueryable(const ibDataQueryBuilder& inner, long topCount,
	                    const std::vector<ibSubqueryOutput>& outputs);
	~ibSubqueryQueryable() override;                                 // out-of-line — unique_ptr of an incomplete type

	std::shared_ptr<const ibBackendQueryColumn> Column(const ibString& name) const {
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : m_columns)
			if (c != nullptr && c->GetName() == name) return c;
		return nullptr;
	}

	bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const override {
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : m_columns)
			if (c == col) return true;
		return false;
	}
	// The wrapper dies at the end of the run; whoever still needs a column it published keeps the share it was
	// handed, and the column lives on — the SAME column, same id, same type.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override { return m_columns; }
	// ⭐ …AND WHICH OF THEM IS THE ROW — the inner source's key, republished as THIS wrapper's own
	// columns. Same shape ibAliasQueryable answers with, for the same reason: a wrapper is the same
	// rows under new column identities, so "which column is the row" has to travel with them.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const override;   // out-of-line — needs the inner builder

	ibBackendQueryProvider& GetProvider() const override;            // out-of-line — its source's where it reads on the server, else the computed one
	ibQueryRamTable ComputeRows(const std::vector<ibQueryCondition>& extra) const override;   // out-of-line — runs the inner query
	// ⭐ …OR ITS READ AS A RELATION, a derived table in the statement around it — a union's branch among them, which is what
	// makes `SELECT ALLOWED … UNION ALL …` one statement (ReadsOnServer). Null where it is computed in memory.
	ibQueryRelPtr GetSourceRelation(const ibString& alias) const override;   // dbTableProvider.cpp, beside the composite's

	// no metadata guid; a table name only where it is read on the server — what its derived table goes under.
	ibString GetQueryTableName() const override;
	ibQueryId GetQueryTableId()    const override { return 0; }

	// ⭐ BUT IT DOES KNOW WHICH APPLICATION IT READS — the inner query's own. Answering "no
	// metadata" made every reference published by a subquery UNWALKABLE: resolving a reference to its
	// target needs the application the target lives in, so `Ref.Attribute1` over
	// `SELECT * FROM (SELECT Document1.Ref …)` came back as "'Ref' is not a single-target reference
	// (cannot walk)" — about a column whose type says exactly which document it points at
	// (2026-08-20). A wrapper is not a metadata-free source: it is a query over one.
	const ibMetaData* GetMetaData() const override;

	// ⭐ THE OUTPUTS NO ENGINE CAN BE ASKED FOR — an expression answered over the finished row (a CAST that re-types a
	// value, a PRESENTATION). Handed to every inner read, as the statement's own result is handed them
	// (ibDataQueryResult::SetComputedOverRow), so a column published by name is answered when it is read.
	void SetComputedOverRow(std::vector<ibQueryColumnSelect> columns) { m_computedOverRow = std::move(columns); }

private:
	// Whether the server writes its rows as one read: one source of a base, every published column that source's own.
	bool ReadsOnServer() const;

	std::unique_ptr<ibDataQueryBuilder>      m_inner;     // the nested query (owned by value via the heap)
	// exposed columns (select list / SELECT * / group keys + agg aliases) — the inner source's own and the ones this
	// wrapper minted for its folds and walks alike
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_columns;
	// WHERE EACH EXPOSED COLUMN'S VALUE COMES FROM — parallel to m_columns. They differ exactly where
	// the inner query gave an ALIAS: the outer world sees the alias, the row is read through the real
	// column. (Empty on the aggregate path, which reads by group key / alias itself.)
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_readFrom;
	// …and the ones read BY ALIAS instead: a dot-walked selection has no column of its own in the
	// door, only an output name. Non-empty here means "ask the result for this name".
	std::vector<ibString>                    m_readAlias;
	// …and the ones REASSEMBLED from a field spread: a reference / enum / composite leaf is not one
	// field but several, projected under this prefix. Non-empty wins over both of the above.
	std::vector<ibString>                    m_readPrefix;
	// AGGREGATE inner query support: the mode flag, and the optional row limit (SELECT TOP n in the branch).
	bool m_aggregate = false;
	long m_top = 0;
	std::vector<ibQueryColumnSelect> m_computedOverRow;   // SetComputedOverRow
};

// ibBackendQueryColumn — the column counterpart, lives in queryColumn.h (included
// above) so the fundamental attribute metaobject can derive from it lightly.

// ==========================================================================
// ibAliasQueryable / ibAliasColumn — THE SAME TABLE, READ A SECOND TIME.
//
// ⭐⭐ A SOURCE IS IDENTIFIED BY ITS COLUMNS, so two readings of one table need two sets of them.
//
// Everything in this tier routes a column to its source by ASKING THE SOURCES: `ContainColumn(col)`
// decides which leaf of a join a value is read from, which side of an ON a key belongs to, which
// table qualifies it in SQL. That question has one answer per column — and a self-join hands the
// same column object to both sides, so the answer is "the left one", always. Measured 2026-09-05 on
// `FROM ExchangeRates AS A JOIN ExchangeRates AS B ON B.Currency = A.Currency AND B.Period >
// A.Period`: the join itself was right (7 pairs, exactly the ones asked for) and every projected
// `B.Period` came back holding `A.Period`. A wrong number that looks right — the join had run.
//
// The alias is not a label on a shared column; it IS a second source. So it gets its own column
// objects, and every existing road answers correctly with nothing taught to it: `ContainColumn` tells
// the sides apart, the referenced-column set stops folding `A.Period` and `B.Period` into one entry,
// and the projection's duplicate-id machinery sees two distinct ids.
//
// The twin DELEGATES everything about the data — name, type, physical field, layout, read, write —
// because it IS that column; what it does not share is IDENTITY. Where the value actually comes from
// is asked of the source (`OriginOf`), in one place, so a read still goes through the real table with
// the real metadata column and nothing downstream meets a synthetic column it cannot resolve.
// ==========================================================================
class BACKEND_API ibAliasColumn : public ibBackendQueryColumn
{
public:
	// The twin takes the ORDINARY id — the one the column it stands for already has — and turns it
	// into its own inside: the Alias kind stamped on, which makes it negative. Nobody outside hands
	// it a number and nobody outside composes one; the class knows which kind it is.
	explicit ibAliasColumn(const std::shared_ptr<const ibBackendQueryColumn>& origin)
		: m_origin(origin), m_id(SyntheticId(SyntheticKind::Alias, m_origin->GetColumnId())) {}

	const std::shared_ptr<const ibBackendQueryColumn>& Origin() const { return m_origin; }

	// IDENTITY — the one thing that is this column's own. Everything below is the origin's.
	ibQueryId GetColumnId() const override { return m_id; }

	ibString           GetName()          const override { return m_origin->GetName(); }
	ibString           GetSynonym()       const override { return m_origin->GetSynonym(); }
	ibString           GetComment()       const override { return m_origin->GetComment(); }
	ibString           GetPhysicalName()  const override { return m_origin->GetPhysicalName(); }
	ibTypeDescription& GetTypeDesc()      const override { return m_origin->GetTypeDesc(); }
	ibTypeDescription& GetTypeValueDesc() const override { return m_origin->GetTypeValueDesc(); }
	bool               IsAllowed()        const override { return m_origin->IsAllowed(); }
	bool               IsAvailable()      const override { return m_origin->IsAvailable(); }
	ibPictureDescription GetColumnPicture() const override { return m_origin->GetColumnPicture(); }
	Kind               GetColumnKind()    const override { return m_origin->GetColumnKind(); }
	// …and WHAT IT STANDS FOR answers for it here too: a twin of a raw column IS that raw column for
	// every question about the data, and this is the one question a cast used to answer instead.
	const ibBackendColumnRawDB* AsRawColumn() const override { return m_origin->AsRawColumn(); }
	ibBalanceRole GetBalanceRole() const override { return m_origin->GetBalanceRole(); }
	int           GetPeriodRank()  const override { return m_origin->GetPeriodRank(); }

	std::vector<ibColumnSlot> DescribeLayout() const override { return m_origin->DescribeLayout(); }

	bool ReadValue(const ibString& fieldName, const class ibMetaData* metaData,
	               class ibValue& retValue, class ibQueryResult& result, bool createData = false) const override {
		return m_origin->ReadValue(fieldName, metaData, retValue, result, createData);
	}
	void BindValue(class ibQueryStatement& statement, const class ibMetaData* metaData,
	               const class ibValue& value, int& position) const override {
		m_origin->BindValue(statement, metaData, value, position);
	}
	ibValue CreateValue() const override                        { return m_origin->CreateValue(); }
	ibValue AdjustValue() const override                        { return m_origin->AdjustValue(); }
	ibValue AdjustValue(const ibValue& varValue) const override { return m_origin->AdjustValue(varValue); }
	const ibMetaData* GetMetaData() const override              { return m_origin->GetMetaData(); }

private:
	std::shared_ptr<const ibBackendQueryColumn> m_origin;
	ibQueryId                    m_id;
};

class BACKEND_API ibAliasQueryable : public ibBackendQueryable
{
public:
	// Mints one twin per column the origin publishes. `sqlAlias` is what SQL calls this reading — a word
	// an engine takes as an identifier, given by the lowering (the author's `AS B` may be one no engine
	// takes) — and it is what qualifies the twins there. The reading HOLDS its origin: it may outlive
	// the lowering that made it (a subquery, a named result).
	ibAliasQueryable(const std::shared_ptr<const ibBackendQueryable>& origin, const ibString& sqlAlias);

	const std::shared_ptr<const ibBackendQueryable>& Origin()   const { return m_origin; }
	const ibString&                                  SqlAlias() const { return m_sqlAlias; }

	// WHERE A TWIN'S VALUE ACTUALLY LIVES — the origin's own column, or null if this is not ours.
	// Asked by every road that has to READ rather than route: the leaf materialisation, the pushed
	// condition, the SQL projection.
	std::shared_ptr<const ibBackendQueryColumn> OriginOf(const std::shared_ptr<const ibBackendQueryColumn>& col) const {
		for (const std::shared_ptr<ibAliasColumn>& c : m_published)
			if (c == col) return c->Origin();
		return m_sort != nullptr && m_sort == col ? m_sort->Origin() : nullptr;
	}

	virtual bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const override {
		for (const std::shared_ptr<ibAliasColumn>& c : m_published)
			if (c == col) return true;
		return m_sort != nullptr && m_sort == col;
	}
	// ⭐ EVERY TWIN IS MINTED WITH THE READING — one per column the origin lists, and one for its sort
	// order, the column it answers to without listing it. A name is then found among them like on any
	// source (ResolveColumnByName); the ORIGIN's column, which belongs to the other side of the join, is
	// never handed out. (They were minted on demand while a source could resolve names it did not list;
	// since what it resolves is what it lists, there is nothing left to mint later — and no `mutable`.)
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override {
		return { m_published.begin(), m_published.end() };
	}
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const override;
	virtual std::shared_ptr<const ibBackendQueryColumn>              GetHierarchyColumn() const override;
	virtual std::shared_ptr<const ibBackendQueryColumn>              GetSortColumn() const override { return m_sort; }

	// …AND EVERYTHING ELSE IS THE ORIGIN'S, because it is the same table.
	virtual ibBackendQueryProvider& GetProvider()      const override { return m_origin->GetProvider(); }
	virtual ibString  GetQueryTableName()              const override { return m_origin->GetQueryTableName(); }
	// …UNDER THIS NAME. A second reading of one table exists in SQL only as `T AS b`, and every
	// qualification of its columns has to say `b`, not `T` — which is the whole reason the source
	// carries a name of its own down here; the author's alias stays in the statement.
	virtual ibString  GetQueryTableAlias()             const override { return m_sqlAlias; }
	virtual ibQueryRelPtr GetSourceRelation(const ibString& alias) const override { return m_origin->GetSourceRelation(alias); }
	virtual const ibUniqueKey& GetQueryTableGuid()     const override { return m_origin->GetQueryTableGuid(); }
	virtual ibQueryId  GetQueryTableId()                const override { return m_origin->GetQueryTableId(); }
	virtual ibString  GetQueryName()                   const override { return m_origin->GetQueryName(); }
	virtual ibString  GetQuerySynonym()                const override { return m_origin->GetQuerySynonym(); }
	virtual const ibMetaData* GetMetaData()            const override { return m_origin->GetMetaData(); }
	virtual const class ibValueMetaObjectGenericData* GetSourceMetaObject() const override { return m_origin->GetSourceMetaObject(); }
	virtual ibClassId GetClassType()                   const override { return m_origin->GetClassType(); }
	virtual ibHierarchyType GetHierarchyType()         const override { return m_origin->GetHierarchyType(); }
	virtual ibQueryRamTable ComputeRows(const std::vector<ibQueryCondition>& extra) const override;   // out-of-line — the origin's rows under the twins' ids
	virtual bool      CanRead()                        const override { return m_origin->CanRead(); }
	virtual bool      CanMaterialise()                 const override { return m_origin->CanMaterialise(); }
	virtual bool      IsRestricted()                   const override { return m_origin->IsRestricted(); }

private:
	std::shared_ptr<const ibBackendQueryable>   m_origin;
	ibString                                    m_sqlAlias;
	std::vector<std::shared_ptr<ibAliasColumn>> m_published;   // the SELECT * face — the origin's, twinned
	std::shared_ptr<ibAliasColumn>              m_sort;        // the origin's sort order, twinned (not published)
};

// ⭐ WHAT THIS SOURCE / COLUMN STANDS FOR — one door, asked by every road that READS.
//
// A plain source stands for itself, which is why these are free functions with a default rather than
// a virtual every source has to answer: aliasing is one shape, not a property of being a source.
// ⭐⭐ AND THEY WALK ALL THE WAY DOWN. A third reading of one table is a twin OF THE SECOND (that is
// what keeps their column ids apart — see the note in queryColumn.h on SyntheticId), so "what does
// this stand for" is a chain, not a hop. Answering after one hop would name another twin as the
// origin: two readings of one table would stop looking like the same table, and a read would reach
// the SQL road holding a column no table has.
inline std::shared_ptr<const ibBackendQueryable> ibOriginQueryable(const std::shared_ptr<const ibBackendQueryable>& q) {
	std::shared_ptr<const ibBackendQueryable> at = q;
	while (const std::shared_ptr<const ibAliasQueryable> a = std::dynamic_pointer_cast<const ibAliasQueryable>(at))
		at = a->Origin();
	return at;
}
inline std::shared_ptr<const ibBackendQueryColumn> ibOriginColumn(const std::shared_ptr<const ibBackendQueryable>& q,
                                                                  const std::shared_ptr<const ibBackendQueryColumn>& col) {
	std::shared_ptr<const ibBackendQueryable>   at     = q;
	std::shared_ptr<const ibBackendQueryColumn> column = col;
	while (const std::shared_ptr<const ibAliasQueryable> a = std::dynamic_pointer_cast<const ibAliasQueryable>(at)) {
		std::shared_ptr<const ibBackendQueryColumn> origin = a->OriginOf(column);
		if (origin == nullptr) break;   // not this reading's column — it is already the origin's own
		column = std::move(origin);
		at     = a->Origin();
	}
	return column;
}
// …AND THE FIELD OF A ROW OF THIS SOURCE IT IS, through every nested query it was carried by (GetDeclaredColumn): its origin
// where nothing carried it. Null: no column of this source — a field of another one joined to it.
inline std::shared_ptr<const ibBackendQueryColumn> ibDeclaredColumn(const std::shared_ptr<const ibBackendQueryable>& q,
                                                                    const std::shared_ptr<const ibBackendQueryColumn>& col) {
	if (q == nullptr || !q->ContainColumn(col))
		return nullptr;
	const std::shared_ptr<const ibBackendQueryColumn> origin = ibOriginColumn(q, col);
	const std::shared_ptr<const ibBackendQueryColumn> declared = origin->GetDeclaredColumn();
	return declared != nullptr ? declared : origin;
}

// ==========================================================================
// ibComputedRegisterQueryable<TReg> — the shared base for a register's call-scoped,
// RAM-computed virtual table (the information-register SLICE, the accumulation-register
// BALANCE / TURNOVER). All of them are the same shape: they vend the computed provider and the
// navigation methods FORWARD to the register's OWN queryable (a computed table returns the
// register's columns), so a concrete subclass adds only its call-scoped filters (ctor) +
// ComputeRows (the register's compute). TReg = ibValueMetaObjectInformationRegister /
// ibValueMetaObjectAccumulationRegister — both vend GetQueryable(). It is a template over an
// unknown TReg, so it lives in this header alongside the interface; GetProvider() vends the
// shared computed provider through ibComputedProviderInstance() (so this header still names no
// concrete provider / L2-1 type). (docs/private/query-language-arc.md §22.4)
// ==========================================================================
template <typename TReg>
class ibComputedRegisterQueryable : public ibBackendQueryable
{
public:
	explicit ibComputedRegisterQueryable(const TReg* reg) : m_reg(reg) {}

	// ⭐ WHICH ROAD — can THIS call be read off the server, as a relation of the statement it stands in? No by default: a
	// calculation register's reading is computed. A slice answers yes (the register's own table, cut by the moment), and
	// a register that keeps totals (the accumulation and the accounting one) answers per call, and makes it pure there,
	// so no reading of theirs inherits a silent no.
	virtual bool CanReadOnServer() const { return false; }

	// …and the provider that follows from it, written once for every register: the ordinary PHYSICAL one when the
	// call can go to the server, so the source behaves like any relation; the shared computed one when it cannot —
	// the door runs the read through it and the rows come from ComputeRows() (the concrete subclass overrides it).
	virtual ibBackendQueryProvider& GetProvider() const override {
		return CanReadOnServer() ? ibBackendQueryable::GetProvider() : ibComputedProviderInstance();
	}

	// L3 navigation forwards to ONE source, named here so a subclass can redirect the whole set at
	// once. By default that is the register's own queryable: a computed table carries the
	// register's columns, so it navigates exactly like the register.
	//
	// A subclass backed by a materialised VIEW overrides this single method and every forward below
	// follows — the columns it exposes then describe the VIEW (opening / receipt / turnover …),
	// which is what its rows actually contain. Without one point of substitution each forward would
	// have to be overridden separately, and the one missed would report the movement table's
	// columns for a totals row.
	virtual std::shared_ptr<const ibBackendQueryable> NavigationSource() const { return m_reg->GetQueryable(); }

	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override { return NavigationSource()->GetQueryColumns(); }
	virtual ibString GetQueryTableName() const override { return NavigationSource()->GetQueryTableName(); }
	virtual ibString GetQueryName()       const override { return NavigationSource()->GetQueryName(); }
	virtual ibString GetQuerySynonym()    const override { return m_reg->GetQueryable()->GetQuerySynonym(); }
	virtual const ibMetaData* GetMetaData() const override { return m_reg->GetQueryable()->GetMetaData(); }
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const override { return NavigationSource()->GetPrimaryKeyColumns(); }
	// Its rows are the register's folded: they are of the register's type, and read as the register's are.
	virtual ibClassId GetClassType() const override { return m_reg->GetQueryable()->GetClassType(); }
	virtual bool CanRead() const override { return m_reg->GetQueryable()->CanRead(); }

protected:
	const TReg* m_reg;
};

#endif
