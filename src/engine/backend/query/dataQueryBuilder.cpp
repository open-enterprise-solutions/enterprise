////////////////////////////////////////////////////////////////////////////
//	Description : ibDataQueryBuilder — the L3 DOOR. Accumulates a metadata query
//	              (From / Where / OrderBy / GroupBy / aggregate / SetValue) over a
//	              borrowed holder and is L2- and BACKING-blind: it knows nothing of
//	              ibQueryIR, of DB vs RAM, of the attribute field-machinery. All of
//	              that lives behind the provider (query/provider/): the terminals
//	              here (Execute / SelectAggregate / SelectTotals / Upsert / Delete …)
//	              guard the read and hand the spec to the door's Execute* verbs,
//	              which the composer defines (provider/queryComposer.cpp). This TU
//	              holds the surface: the fluent verbs, the terminals and
//	              EffectiveSort. See docs/private/query-language-arc.md §18, §22.
////////////////////////////////////////////////////////////////////////////

#include "dataQueryBuilder.h"
#include "queryProvider.h"                                           // ibBackendQueryProvider abstraction (NO L2 — the door runs through it)
#include "querySelector.h"                                           // ibSelector — SelectTotals' tree comes out of a selection's Build
#include "queryRamTable.h"                                           // ibQueryRamTable — the empty selection an ALLOWED read yields on a refusal
#include "queryProfiler.h"                                           // ibQueryProfiler — what goes through the door is told to a measurement
#include "backend/session/session.h"                                 // ibSession::Current()->Holder()
#include "backend/backend_exception.h"                               // ibBackendAccessException
#include <algorithm>                                                 // std::any_of — a union's branches
#include "backend/query/queryException.h"                             // ibBackendQueryException — the row to rewrite is not there

// NOTE: this TU intentionally includes NO L2 (databaseQueryBuilder.h) and NO
// field-machinery (metaAttributeObject.h) — the door speaks columns + the provider
// ABSTRACTION it pulls from the queryable; the providers own the lowering to SQL.
// Keep it that way. The table right is not asked here either: the policy walks the
// sources and resolves their metaobjects already, so it asks — see ibRuntimeAccessPolicy.

// ==========================================================================
// ibDataQueryBuilder — construction + fluent accumulation (no execution here).
// ==========================================================================

ibDataQueryBuilder::ibDataQueryBuilder()
	:
	// Pull the RLS policy from the SAME session the holder comes from — no new
	// runtime include; the door still sees only the ibAccessPolicy interface.
	m_policy(ibSession::Current() != nullptr ? ibSession::Current()->GetAccessPolicy() : nullptr)
{
	m_spec.m_holder = ibSession::Current() != nullptr ? ibSession::Current()->Holder() : nullptr;
}

ibDataQueryBuilder::ibDataQueryBuilder(ibDatabaseConnectionHolder* holder)
{
	m_spec.m_holder = holder;
}

ibDataQueryBuilder& ibDataQueryBuilder::From(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& alias)
{
	m_spec.m_queryable = queryable;                              // primary source (single-source fast path)
	m_spec.m_root      = ibQueryNode::Source(queryable, alias); // the relational tree root
	return *this;
}

// A condition no row meets — the read AS ALLOWED of what may not be read (FoldPolicy): a column of the source is null
// and is not, which no value is twice. Null for a source with no column to ask.
static ibQueryPredicatePtr NoRowOf(const std::shared_ptr<const ibBackendQueryable>& source)
{
	if (source == nullptr)
		return nullptr;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : source->GetQueryColumns())
		if (col != nullptr)
			return ibQueryPredicate::Compose(ibQueryPredicateKind::And,
				ibQueryPredicate::Null(col, /*negated*/ false), ibQueryPredicate::Null(col, /*negated*/ true));
	return nullptr;
}

// ⭐ THE READER'S RIGHTS FOLDED INTO A READ THAT IS WRITTEN INTO ANOTHER STATEMENT — a relation (BuildRelation), a declared
// query (With), a semi-join's EXISTS: the policy's table stage on it, as Execute asks it, its roles' row filter folded in,
// and then it carries no policy, being restricted already. Refused, it is refused as a read is; read AS ALLOWED, it is the
// read of no row — a union's branch the reader may not read is empty and the others are read (Max, 2026-11-24).
void ibDataQueryBuilder::FoldPolicy()
{
	const ibAccessPolicy* const policy = m_policy;
	m_policy = nullptr;
	if (policy == nullptr || policy->CheckSelect(*this, ibAccessStage::Table))
		return;
	if (!m_allowed)
		ibBackendAccessException::Error(_("reading"));
	Where(NoRowOf(GetPrimarySource()));
}

// …A COPY THAT FOLDS AS IT IS MADE: the fold always came right after the copy, in every read that takes it (Max,
// 2026-11-24) — so it is the copy's own step, and no caller can copy without it or fold twice.
class ibGuardedDataQueryBuilder : public ibDataQueryBuilder {
public:
	explicit ibGuardedDataQueryBuilder(const ibDataQueryBuilder& read) : ibDataQueryBuilder(read) { FoldPolicy(); }
};

// A NAMED QUERY this statement declares. The inner door is copied whole — it is an ordinary door,
// and what makes it a CTE is being declared here rather than executed on its own.
//
// ⭐ …UNDER ITS READER'S RIGHTS, folded here — the one door every declaration passes. Its body is written into the
// statement from its spec (AttachNamedQueries), where no policy travels, and the read above it walks its own sources
// only: a declared query is a name to it. So the body read what its reader may not — the source of every composed
// report, `q_sub0`, among them (found 2026-11-24).
ibDataQueryBuilder& ibDataQueryBuilder::With(const ibString& name, const ibDataQueryBuilder& inner)
{
	if (name.IsEmpty())
		return *this;   // a nameless declaration cannot be read back — nothing to say
	// DECLARED ONCE. Two declarations of one name is a query the engine refuses, and the caller that
	// mentions a result twice means one declaration, not two.
	for (const ibNamedQuery& declared : m_spec.m_with)
		if (declared.m_name.IsSameAs(name, false))
			return *this;
	m_spec.m_with.push_back({ name, std::make_shared<ibGuardedDataQueryBuilder>(inner) });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Join(const std::shared_ptr<const ibBackendQueryable>& queryable,
	const std::shared_ptr<const ibBackendQueryColumn>& onLeft, const std::shared_ptr<const ibBackendQueryColumn>& onRight,
	ibQueryJoinKind kind, const ibString& alias)
{
	return Join(queryable, onLeft, onRight, ibJoinCompareOp::Eq, kind, alias);   // equality -> hash-join fast path
}

// The single point that appends a left-deep JOIN node (new source on the right) carrying the ON condition.
ibDataQueryBuilder& ibDataQueryBuilder::JoinNode(const std::shared_ptr<const ibBackendQueryable>& queryable, ibQueryJoinKind kind,
	const ibString& alias, const ibJoinOn& on)
{
	auto node = std::make_shared<ibQueryNode>();   // left-deep accumulation: (prior tree) joined with the new source
	node->m_kind     = ibQueryNode::Kind::Join;
	node->m_left     = m_spec.m_root;
	node->m_right    = ibQueryNode::Source(queryable, alias);
	node->m_joinKind = kind;
	node->m_on       = on;

	// ⭐⭐ THE SIDES OF A JOIN ARE NOT THE ORDER THE CONDITION WAS WRITTEN IN.
	//
	// `ON t.Goods = G.Ref` names the SOURCE BEING JOINED first and the accumulated tree second —
	// which is ordinary, symmetric, and the way people write it. But `m_colL` / `m_colR` mean the
	// node's LEFT and RIGHT, and every reader downstream takes them literally: the composite's
	// renderer qualifies each by its own side's table, the semi-join reduction reads each off its
	// own side's rows. Kept as typed, each side then asks its table for a column the OTHER one owns.
	//
	// 🛑 AND THAT DOES NOT FAIL — IT MULTIPLIES. A missing column reads as an EMPTY cell, not as an
	// error, so every row on the left carries the same empty key, every row on the right carries the
	// same empty key, and the hash join dutifully matches all of them: `Catalog.Goods INNER JOIN
	// (SELECT Goods, SUM(Qty) … GROUP BY Goods) ON t.Goods = G.Ref` came back with 40 rows for 4
	// items — every item against every fold, with the WRONG total beside each name and nothing
	// anywhere to say so (measured 2026-09-04; the journal's `join inner: on [Goods] x [Ref]` is
	// what made it visible).
	//
	// So the sides are decided by OWNERSHIP, here, at the one point that builds the node — never by
	// the callers, who would each have to remember. A column the new source owns belongs on the
	// right; if it was handed in as the left, the pair is simply the wrong way round.
	//
	// ⭐⭐ AND SWAPPING THE OPERANDS MIRRORS THE OPERATOR. `ON B.Period > A.Period` names the joined
	// source first, so the pair is turned round here — and `>` read from the other side is `<`. Left
	// as written it says the opposite of what the author wrote, with the SAME number of rows, which
	// is why it reads as correct: "the next rate of this currency" answers with the previous one.
	auto putSidesRight = [queryable](std::shared_ptr<const ibBackendQueryColumn>& left,
	                                 std::shared_ptr<const ibBackendQueryColumn>& right, ibJoinCompareOp& op) {
		if (left == nullptr || right == nullptr || queryable == nullptr)
			return;
		if (queryable->ContainColumn(left) && !queryable->ContainColumn(right)) {
			std::swap(left, right);
			op = ibMirrorJoinOp(op);
		}
	};
	putSidesRight(node->m_on.m_colL, node->m_on.m_colR, node->m_on.m_op);
	// …and every further pair of a composite key, each judged on its own: an author writing
	// `ON T.Goods = B.Goods AND B.Warehouse = T.Warehouse` has written one of them each way round,
	// which is neither wrong nor unusual — and each carries its OWN comparison, so each mirrors its own.
	for (auto& part : node->m_on.m_alsoOn)
		putSidesRight(part.m_colL, part.m_colR, part.m_op);

	m_spec.m_root = node;
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Join(const std::shared_ptr<const ibBackendQueryable>& queryable,
	const std::shared_ptr<const ibBackendQueryColumn>& onLeft, const std::shared_ptr<const ibBackendQueryColumn>& onRight,
	ibJoinCompareOp onOp, ibQueryJoinKind kind, const ibString& alias,
	const std::vector<ibJoinOn::ibJoinKeyPart>& alsoOn)
{
	ibJoinOn on; on.m_colL = onLeft; on.m_colR = onRight; on.m_op = onOp;   // onOp != Eq -> theta (RAM nested-loop)
	on.m_alsoOn = alsoOn;                                                  // the rest of a composite key
	return JoinNode(queryable, kind, alias, on);
}

ibDataQueryBuilder& ibDataQueryBuilder::Join(const std::shared_ptr<const ibBackendQueryable>& queryable,
	const ibQueryColumnExprPtr& onExprL, const ibQueryColumnExprPtr& onExprR,
	ibJoinCompareOp onOp, ibQueryJoinKind kind, const ibString& alias,
	const std::vector<ibJoinOn::ibJoinKeyPart>& alsoOn)
{
	// Computed ON (a.x+1 <op> b.y): no key columns -- both sides are exprs evaluated per row (RAM).
	// ⚠ A computed side is not turned round here: which source an expression reads is known to the
	// lowering, which writes `onExprL` over the sources joined so far and `onExprR` over this one.
	ibJoinOn on; on.m_exprL = onExprL; on.m_exprR = onExprR; on.m_op = onOp;
	on.m_alsoOn = alsoOn;                                                  // the rest of a composite key
	return JoinNode(queryable, kind, alias, on);
}

ibDataQueryBuilder& ibDataQueryBuilder::CrossJoin(const std::shared_ptr<const ibBackendQueryable>& queryable, ibQueryJoinKind kind, const ibString& alias)
{
	// CROSS / ON TRUE -- keyless cartesian; the statement writes it as a join on TRUE.
	ibJoinOn on; on.m_cross = true;
	return JoinNode(queryable, kind, alias, on);
}

ibDataQueryBuilder& ibDataQueryBuilder::Union(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& alias,
                                              bool keepDuplicates)
{
	// Stack vertically: extend an existing Union, else wrap the prior root + the new part.
	// m_partAll rides parallel to m_parts (parts[0] = true — no operator precedes the first branch).
	auto rhs = ibQueryNode::Source(queryable, alias);
	if (m_spec.m_root && m_spec.m_root->m_kind == ibQueryNode::Kind::Union) {
		m_spec.m_root->m_parts.push_back(rhs);
		m_spec.m_root->m_partAll.push_back(keepDuplicates);
	}
	else {
		auto node = std::make_shared<ibQueryNode>();
		node->m_kind = ibQueryNode::Kind::Union;
		if (m_spec.m_root) { node->m_parts.push_back(m_spec.m_root); node->m_partAll.push_back(true); }
		node->m_parts.push_back(rhs);
		node->m_partAll.push_back(keepDuplicates);
		m_spec.m_root = node;
	}
	return *this;
}

// Depth-first collect of every Source leaf under a node (Join -> both sides; Union -> all parts).
static void CollectQueryableSources(const std::shared_ptr<ibQueryNode>& node,
                                    std::vector<std::shared_ptr<const ibBackendQueryable>>& out)
{
	if (!node)
		return;
	switch (node->m_kind) {
	case ibQueryNode::Kind::Source:
		if (node->m_queryable != nullptr)
			out.push_back(node->m_queryable);
		break;
	case ibQueryNode::Kind::Join:
		CollectQueryableSources(node->m_left,  out);
		CollectQueryableSources(node->m_right, out);
		break;
	case ibQueryNode::Kind::Union:
		for (const auto& part : node->m_parts)
			CollectQueryableSources(part, out);
		break;
	}
}

bool ibDataQueryBuilder::GetSources(std::vector<std::shared_ptr<const ibBackendQueryable>>& sources) const
{
	sources.clear();
	if (m_spec.m_root)
		CollectQueryableSources(m_spec.m_root, sources);
	else if (m_spec.m_queryable != nullptr)
		sources.push_back(m_spec.m_queryable);   // single-source builder set via ctor, no tree yet
	return !sources.empty();
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibDataQueryBuilder::GetPrimaryKeyColumns() const
{
	if (!m_spec.m_rowKey.empty())
		return m_spec.m_rowKey;
	if (!m_spec.m_aggregates.empty() || !m_spec.m_groupBy.empty())
		return std::find(m_spec.m_groupBy.begin(), m_spec.m_groupBy.end(), nullptr) == m_spec.m_groupBy.end()
			? m_spec.m_groupBy : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();   // a computed key is no column
	std::vector<std::shared_ptr<const ibBackendQueryable>> sources;
	return GetSources(sources) && sources.size() == 1
		? sources.front()->GetPrimaryKeyColumns() : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();
}

// Whether an outer join above `source` may fill it with NULLs; `filled` — one above the node already does.
static bool FillsSource(const std::shared_ptr<ibQueryNode>& node, const std::shared_ptr<const ibBackendQueryable>& source, bool filled)
{
	if (node == nullptr)
		return false;
	if (node->m_kind == ibQueryNode::Kind::Source)
		return filled && node->m_queryable == source;
	if (node->m_kind == ibQueryNode::Kind::Join) {
		const bool full = node->m_joinKind == ibQueryJoinKind::Full;
		return FillsSource(node->m_left,  source, filled || full || node->m_joinKind == ibQueryJoinKind::Right)
		    || FillsSource(node->m_right, source, filled || full || node->m_joinKind == ibQueryJoinKind::Left);
	}
	return std::any_of(node->m_parts.begin(), node->m_parts.end(),
		[&](const std::shared_ptr<ibQueryNode>& part) { return FillsSource(part, source, filled); });
}

// The tree with `source` read under `condition` — the nodes on the way to it made anew: a builder copied to be guarded
// shares its tree with the one it was copied from.
static std::shared_ptr<ibQueryNode> WithRestriction(const std::shared_ptr<ibQueryNode>& node,
	const std::shared_ptr<const ibBackendQueryable>& source, const ibQueryPredicatePtr& condition)
{
	if (node == nullptr || (node->m_kind == ibQueryNode::Kind::Source && node->m_queryable != source))
		return node;
	auto out = std::make_shared<ibQueryNode>(*node);
	if (node->m_kind == ibQueryNode::Kind::Source) {
		out->m_restriction = node->m_restriction
			? ibQueryPredicate::Compose(ibQueryPredicateKind::And, node->m_restriction, condition) : condition;
		return out;
	}
	out->m_left  = WithRestriction(node->m_left,  source, condition);
	out->m_right = WithRestriction(node->m_right, source, condition);
	for (std::shared_ptr<ibQueryNode>& part : out->m_parts)
		part = WithRestriction(part, source, condition);
	return out;
}

bool ibDataQueryBuilder::IsNullable(const std::shared_ptr<const ibBackendQueryable>& source) const
{
	return FillsSource(m_spec.m_root, source, /*filled*/ false);
}

ibDataQueryBuilder& ibDataQueryBuilder::Restrict(const std::shared_ptr<const ibBackendQueryable>& source, const ibQueryPredicatePtr& condition)
{
	if (condition == nullptr)
		return *this;
	if (!IsNullable(source))
		return Where(condition);
	m_spec.m_root = WithRestriction(m_spec.m_root, source, condition);
	return *this;
}

bool ibDataQueryBuilder::LeaveEmpty(const std::shared_ptr<const ibBackendQueryable>& source)
{
	const ibQueryPredicatePtr none = m_allowed && IsNullable(source) ? NoRowOf(source) : nullptr;
	Restrict(source, none);
	return none != nullptr;
}

ibQueryPredicatePtr ibDataQueryBuilder::GetWherePredicate() const
{
	// The .Where(tree) predicate, then every .Where(col,op,val) condition AND-folded onto it — one tree
	// (null = no WHERE at all). Mirrors how the SQL builder AND-combines m_predicate with m_conditions.
	ibQueryPredicatePtr result = m_spec.m_predicate;
	for (const ibQueryCondition& c : m_spec.m_conditions) {
		ibQueryPredicatePtr leaf = ibQueryPredicate::Leaf(c);
		result = result ? ibQueryPredicate::Compose(ibQueryPredicateKind::And, result, leaf) : leaf;
	}
	return result;
}


ibDataQueryBuilder& ibDataQueryBuilder::Where(const std::shared_ptr<const ibBackendQueryColumn>& col,
                                              ibQueryFilterOp comparison, const ibValue& value)
{
	m_spec.m_conditions.push_back(ibQueryCondition{ col, comparison, value });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Where(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibValue& value)
{
	m_spec.m_conditions.push_back(ibQueryCondition{ col, ibQueryFilterOp::Equal, value });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereCompare(const std::shared_ptr<const ibBackendQueryColumn>& col,
                                                     ibQueryFilterOp op, const ibValue& value)
{
	return Where(col, op, value);   // identical now (one m_op) — kept as a named alias for ordered/LIKE callers
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereLike(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibValue& pattern)
{
	return WhereCompare(col, ibQueryFilterOp::Like, pattern);
}

ibDataQueryBuilder& ibDataQueryBuilder::Where(const ibQueryCondition& condition)
{
	m_spec.m_conditions.push_back(condition);
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereIn(const std::shared_ptr<const ibBackendQueryColumn>& col, const std::vector<ibValue>& values)
{
	ibQueryCondition c;
	c.m_col = col;
	c.m_op  = ibQueryFilterOp::In;
	c.m_values.reserve(values.size());
	for (const ibValue& v : values)
		if (!v.IsNull()) c.m_values.push_back(v);   // a NULL key joins nothing; IN (…, NULL) misbehaves
	m_spec.m_conditions.push_back(std::move(c));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereExpr(const ibQueryColumnExprPtr& expr,
                                                  ibQueryFilterOp comparison, const ibValue& value)
{
	if (!expr)
		return *this;
	ibQueryCondition c;
	c.m_op         = comparison;
	c.m_value      = value;
	c.m_expr       = expr;
	m_spec.m_conditions.push_back(std::move(c));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereExprCompare(const ibQueryColumnExprPtr& expr,
                                                         ibQueryFilterOp op, const ibValue& value)
{
	return WhereExpr(expr, op, value);   // identical now (one m_op) — kept as a named alias for ordered/LIKE callers
}

ibDataQueryBuilder& ibDataQueryBuilder::Where(const ibQueryPredicatePtr& predicate)
{
	// Full boolean WHERE tree. AND-combine if the door is handed more than one (each Where(tree)
	// adds a conjunct); the provider AND-folds it with the flat verb conditions / row-key filters.
	if (!predicate)
		return *this;
	m_spec.m_predicate = m_spec.m_predicate
		? ibQueryPredicate::Compose(ibQueryPredicateKind::And, m_spec.m_predicate, predicate)
		: predicate;
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Where(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	ibQueryFilterOp comparison, const ibValue& value)
{
	if (path.empty())
		return *this;
	ibQueryCondition c;
	c.m_col        = path.back();   // the leaf — carries the type for the provider's compare
	c.m_op         = comparison;
	c.m_value      = value;
	c.m_path       = path;
	m_spec.m_conditions.push_back(std::move(c));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereCompare(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	ibQueryFilterOp op, const ibValue& value)
{
	return Where(path, op, value);   // identical now (one m_op) — kept as a named alias for ordered/LIKE callers
}

// ⭐ WHAT A REFERENCE IS ORDERED BY, AND WHERE THAT LIES — the column its kind is ordered by (the provider's
// ResolveReferenceSortColumn) and the way to it: `{order}` in the source's own row, `{col, by}` through the reference.
// Empty — one source of several, or a kind with no order of its own: the reference stands for itself. One answer for
// a sort by it (OrderBy) and for its least and greatest (Aggregate), so the two cannot put references in two orders.
//
// THE SOURCE'S OWN REFERENCE is ordered by its own fields, where they lie — a document by its moment, the date and
// the reference in its own row. Walked like a foreign one, it joined the table to itself.
// ⚠ BY THE SOURCE'S OWN ORDER, not its kind's: a journal's reference is of the documents it lists, and their order
// lies in their tables — `fld1202_D` asked of the journal's row (2026-11-24). Of a document the two are the same
// column's; a source with no order of its own keeps its kind's.
// ⚠ …AND ONLY WHERE THAT ORDER LIES IN THE ROW. A declaration that does not publish its inner order — a catalog read
// one level down for its totals, `q_sub0` of its reference alone — was sorted by the catalog's column it never wrote
// (`-206 Column unknown FLD2588_S`, #744): it walks to it, as a foreign reference does.
static std::vector<std::shared_ptr<const ibBackendQueryColumn>> ReferenceOrderPath(const ibDataQuerySpec& spec,
	const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	const bool oneSource = spec.m_root == nullptr || spec.m_root->m_kind == ibQueryNode::Kind::Source;
	if (col == nullptr || !oneSource || spec.m_queryable == nullptr)
		return {};
	const std::shared_ptr<const ibBackendQueryColumn> by = spec.m_queryable->GetProvider().ResolveReferenceSortColumn(spec.m_queryable, col);
	if (by == nullptr || by == col)
		return {};
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = spec.m_queryable->GetPrimaryKeyColumns();
	const std::shared_ptr<const ibBackendQueryColumn> own = spec.m_queryable->GetSortColumn();
	if (keys.size() == 1 && keys.front() == col && (own != nullptr || spec.m_queryable->ContainColumn(by)))
		return { own != nullptr ? own : by };
	return { col, by };
}

// ⭐⭐ A SORT BY A REFERENCE IS A SORT BY WHAT ITS KIND IS ORDERED BY — the engine's own knowledge, so no caller
// writes `Account.Code` to have accounts in order (Max, 2026-09-29: "a sort by a reference must be understood by
// the engine without a tambourine"). Sorted by the column itself, a reference came out by its identity — 92, 64,
// 90, 28 — and a report's groupings with it: the class-6 folder of a chart stood below every other class. So the
// sort goes through the reference to the column its target is ordered by (the provider's
// ResolveReferenceSortColumn — the kind's order column: a catalog's presentation, a document's date, an
// enumeration's order, each then its reference), and the reference itself stays after it, as it stood. The walk is
// the one `Account.Code` makes, and every road already sorts by one: a join to the target on the server, a read of
// it in memory. Asked here, the door every sort goes through — a query's ORDER BY, a report's levels, a list's
// column, a script's ordering.
//
// ⚠ ONE SOURCE. A statement of several asks the provider in the lowering, and sorts by the same walk (PopulateBuilder).
// And in a GROUPED statement the walk is a key as well, since a sort may name only what it groups by — it decides
// nothing, the target's field being one per reference.
ibDataQueryBuilder& ibDataQueryBuilder::OrderBy(const std::shared_ptr<const ibBackendQueryColumn>& col, bool ascending)
{
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> order = ReferenceOrderPath(m_spec, col);
	if (!order.empty()) {
		const bool grouped = !m_spec.m_groupBy.empty() || !m_spec.m_aggregates.empty();
		if (!grouped || IsGroupedBy(col)) {
			if (order.size() == 1) {
				if (grouped)
					GroupBy(order.front());
				m_spec.m_sorts.push_back(ibQuerySortItem{ order.front(), ascending });
			}
			else {
				if (grouped)
					GroupBy(order);
				OrderBy(order, ascending);
			}
		}
	}
	m_spec.m_sorts.push_back(ibQuerySortItem{ col, ascending });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::OrderBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, bool ascending)
{
	if (path.empty())
		return *this;
	// …a walk that ENDS at a reference (`Doc.Counterparty`) sorts the same way, one step further on.
	const bool oneSource = m_spec.m_root == nullptr || m_spec.m_root->m_kind == ibQueryNode::Kind::Source;
	if (oneSource && m_spec.m_groupBy.empty() && m_spec.m_aggregates.empty() && m_spec.m_queryable != nullptr)
		if (std::shared_ptr<const ibBackendQueryColumn> by = m_spec.m_queryable->GetProvider().ResolveReferenceSortColumn(m_spec.m_queryable, path.back())) {
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> further(path);
			further.push_back(std::move(by));
			OrderBy(further, ascending);
		}
	// ⭐ …AND IN A GROUPED STATEMENT A WALK ON FROM A KEY IS A KEY AS WELL, as it is for the column overload above: the
	// lowering lets a sort walk on from a key (`GROUP BY T.Doc ORDER BY T.Doc.Date` — the key fixes everything it walks
	// into, so the groups stay the same), and the provider sorts only by what its statement groups by. Not grouped,
	// the sort was dropped without a word — through a reference of several kinds the rows came back in the order the
	// server liked (#410).
	//
	// ⚠ ONLY ON FROM A KEY, as the column overload asks `aKey`. The query language refuses any other sort of a grouped
	// statement itself (ridesAGroupKey); the door is everyone's — a report's levels, a list, a script — and a walk no
	// key fixes, grouped by, splits the groups: `SUM(…)` sorted by `Doc.Date` would come back a row per document.
	if (path.size() > 1) {
		bool aKey = false, onFromAKey = false;
		for (size_t i = 0; i < m_spec.m_groupBy.size(); ++i) {
			if (m_spec.m_groupExprs[i])
				continue;
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = m_spec.m_groupPaths[i].empty()
				? std::vector<std::shared_ptr<const ibBackendQueryColumn>>{ m_spec.m_groupBy[i] } : m_spec.m_groupPaths[i];
			bool walksOn = key.size() < path.size();
			for (size_t k = 0; k < key.size() && walksOn; ++k)
				walksOn = key[k] == path[k];
			aKey = aKey || key == path;
			onFromAKey = onFromAKey || walksOn;
		}
		if (onFromAKey && !aKey)
			GroupBy(path);
	}
	ibQuerySortItem s;
	s.m_col       = path.back();
	s.m_ascending = ascending;
	s.m_path      = path;
	m_spec.m_sorts.push_back(std::move(s));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::OrderByExpr(const ibQueryColumnExprPtr& expr, bool ascending)
{
	if (!expr)
		return *this;
	ibQuerySortItem s;
	s.m_ascending = ascending;
	s.m_expr      = expr;   // computed sort — the provider lowers it (BuildColumnExpr) and orders on the expression
	m_spec.m_sorts.push_back(std::move(s));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::OrderByOutput(const ibString& alias, bool ascending)
{
	if (alias.IsEmpty())
		return *this;   // an unnamed output cannot be sorted by name — the caller names it or does not sort
	ibQuerySortItem s;
	s.m_ascending   = ascending;
	s.m_outputAlias = alias;   // sorted AFTER the fold, by the name the projection published
	m_spec.m_sorts.push_back(std::move(s));
	return *this;
}

// ⭐ GROUPING BY A KEY TWICE IS GROUPING BY IT ONCE, so the second addition is dropped here rather
// than guarded at every caller. Two of them legitimately reach for the same key without being able
// to see each other: the author's own GROUP BY, and the lowering adding whatever a computed output
// reads so it has somewhere to read it from. A duplicate is not merely redundant downstream — the
// fold builds its result by adding one column PER KEY, and the same column id added twice is a
// column collision in the row it hands back.
ibDataQueryBuilder& ibDataQueryBuilder::GroupBy(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	if (col && !IsGroupedBy(col)) {   // plain key — empty parallel path / no expression
		m_spec.m_groupBy.push_back(col);
		m_spec.m_groupPaths.emplace_back();
		m_spec.m_groupExprs.emplace_back();
		m_spec.m_groupAliases.emplace_back();
	}
	return *this;
}

bool ibDataQueryBuilder::IsGroupedBy(const std::shared_ptr<const ibBackendQueryColumn>& col) const
{
	for (size_t i = 0; i < m_spec.m_groupBy.size(); ++i)
		if (m_spec.m_groupBy[i] == col && m_spec.m_groupPaths[i].empty() && !m_spec.m_groupExprs[i])
			return true;
	return false;
}

ibDataQueryBuilder& ibDataQueryBuilder::GroupBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
{
	if (path.empty()) return *this;
	if (path.size() == 1) return GroupBy(path.front());                  // not a dot-walk — plain key
	m_spec.m_groupBy.push_back(path.back());                                    // leaf is the grouped column
	m_spec.m_groupPaths.push_back(path);                                        // its reference path (provider joins it)
	m_spec.m_groupExprs.emplace_back();
	m_spec.m_groupAliases.emplace_back();
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::GroupBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, const ibString& alias)
{
	if (path.size() < 2 || alias.IsEmpty())
		return GroupBy(path);
	for (size_t i = 0; i < m_spec.m_groupBy.size(); ++i)
		if (m_spec.m_groupPaths[i] == path && m_spec.m_groupAliases[i] == alias)
			return *this;   // grouping by a key twice is grouping by it once — see GroupBy(col)
	m_spec.m_groupBy.push_back(path.back());
	m_spec.m_groupPaths.push_back(path);
	m_spec.m_groupExprs.emplace_back();
	m_spec.m_groupAliases.push_back(alias);
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::GroupByExpr(const ibQueryColumnExprPtr& expr, const ibString& alias)
{
	if (!expr || alias.IsEmpty())
		return *this;   // an unnamed computed key could not be read back — refuse it rather than group blind
	m_spec.m_groupBy.push_back(nullptr);        // no column: the slot is the expression's
	m_spec.m_groupPaths.emplace_back();
	m_spec.m_groupExprs.push_back(expr);
	m_spec.m_groupAliases.push_back(alias);
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Aggregate(AggregateFn fn,
	const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias, bool distinct)
{
	// Route to the current context: Totals() → the TotalBy common set, else the GroupBy set.
	AggregateItem item{ fn, col, alias, {} };
	item.m_distinct = distinct;
	if (fn == AggregateFn::Min || fn == AggregateFn::Max)
		item.m_orderPath = ReferenceOrderPath(m_spec, col);   // the least or greatest of a reference: by its order
	(m_aggInTotals ? m_spec.m_totalAggregates : m_spec.m_aggregates).push_back(std::move(item));
	return *this;
}

// ⭐ THE AREA, STATED ON AN AGGREGATE THAT IS ALREADY THERE — see the declaration for why it is not
// a parameter of the three Aggregate overloads. Applied to the LAST aggregate answering to this
// alias, which is the one just declared; an alias nobody claimed is left alone rather than raising,
// because the caller that resolves the name has already refused what it could not resolve.
ibDataQueryBuilder& ibDataQueryBuilder::AggregateOver(const ibString& alias,
	std::shared_ptr<ibTotalBranch> branch, int depth)
{
	std::vector<AggregateItem>& into = m_aggInTotals ? m_spec.m_totalAggregates : m_spec.m_aggregates;
	for (auto it = into.rbegin(); it != into.rend(); ++it)
		if (it->m_alias.IsSameAs(alias, false)) {
			it->m_scopeBranch = std::move(branch);
			it->m_scopeDepth  = depth;
			break;
		}
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::AggregateAsBalance(const ibString& alias, ibBalanceRole edge,
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> moments, std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys)
{
	std::vector<AggregateItem>& into = m_aggInTotals ? m_spec.m_totalAggregates : m_spec.m_aggregates;
	for (auto it = into.rbegin(); it != into.rend(); ++it)
		if (it->m_alias.IsSameAs(alias, false)) {
			it->m_balance        = edge;
			it->m_balanceMoments = std::move(moments);
			it->m_balanceKeys    = std::move(keys);
			break;
		}
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::AggregateReceiver(const ibString& alias,
	const std::shared_ptr<const ibBackendQueryColumn>& receiver)
{
	std::vector<AggregateItem>& into = m_aggInTotals ? m_spec.m_totalAggregates : m_spec.m_aggregates;
	for (auto it = into.rbegin(); it != into.rend(); ++it)
		if (it->m_alias.IsSameAs(alias, false)) {
			it->m_col      = receiver;
			it->m_receiver = receiver;
			it->m_fn       = AggregateFn::Min;   // constant inside the area, so MIN of it IS it
			break;
		}
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::AggregateDerived(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias,
	ibQueryColumnExprPtr expr)
{
	m_totalDerived.push_back({ col, alias, std::move(expr) });
	return *this;
}

// See the declaration: asked of THIS door's connection, never of the active database.
bool ibDataQueryBuilder::CanPushWindow() const
{
	if (m_spec.m_holder == nullptr)
		return false;
	// ⚠ ASKED OF THE LAYER ITSELF, not through L2-1's helper: this door deliberately does not include
	// the SQL tier (see the file's includes). The fact wanted here is a property of the ENGINE, which
	// the layer publishes, and the helper below is only the same read spelled once for the renderer.
	const std::shared_ptr<ibDatabaseLayer> layer = m_spec.m_holder->EnsureConnection();
	return layer != nullptr && layer->GetDialect().m_features.m_window;
}

ibDataQueryBuilder& ibDataQueryBuilder::Aggregate(AggregateFn fn,
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, const ibString& alias, bool distinct)
{
	if (path.empty()) return *this;
	if (path.size() == 1) return Aggregate(fn, path.front(), alias, distinct);   // not a dot-walk — plain input
	AggregateItem item{ fn, path.back(), alias, path };
	item.m_distinct = distinct;
	// …reached through a walk, its order lies past the reference the walk ends on: that walk, then the order.
	if (fn == AggregateFn::Min || fn == AggregateFn::Max) {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> order = ReferenceOrderPath(m_spec, path.back());
		if (order.size() == 2) {
			item.m_orderPath = path;
			item.m_orderPath.push_back(order.back());
		}
	}
	(m_aggInTotals ? m_spec.m_totalAggregates : m_spec.m_aggregates).push_back(std::move(item));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Aggregate(AggregateFn fn,
	const ibQueryColumnExprPtr& expr, const ibString& alias, bool distinct)
{
	// COMPUTED aggregate input — SUM(Qty * Price). The provider lowers m_expr via BuildColumnExpr.
	if (!expr) return *this;
	AggregateItem item{ fn, nullptr, alias, {} };
	item.m_expr = expr;
	item.m_distinct = distinct;
	(m_aggInTotals ? m_spec.m_totalAggregates : m_spec.m_aggregates).push_back(std::move(item));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::TotalByLevel(ibTotalLevel level)
{
	// A level with no field is not a level. Fields with no column are dropped here rather than
	// downstream, where a null column reads as "group everything into one" — the opposite answer.
	std::erase_if(level.m_fields,
		[](const ibTotalField& f) { return f.m_col == nullptr; });
	if (!level.m_fields.empty()) m_spec.m_totals.push_back(std::move(level));
	return *this;
}

// ⭐ THE DETAIL LEVEL — the rows themselves, under the deepest heading. It IS an empty level in the
// config (the fold reads "no fields" as "no group here"), and it has a verb of its own because the
// guard above must keep refusing an empty level that arrived by ACCIDENT: a level whose fields all
// failed to resolve is a level that did not resolve, not a request for detail rows. One shape
// downstream, two intents upstream, and no way to mistake the second for the first.
//
// Goes LAST, always — there is nothing to group below the rows.
//
// ⚠ LAST IN THE CONFIG IS NOT THE SAME AS DEEPEST IN THE TREE. In a cross-table the rows read down
// the page and the column keys stand across them, so a detail record hangs under the last ROW
// heading and carries cells of its own (Max, 2026-08-26: "its own line, cells by the columns").
// Where it hangs is the FOLD's answer — it is the one that knows which way each level reads — and
// keeping the level itself last is what makes every level's NUMBER mean the same thing it always
// did: the position of the dimension it belongs to, which is what the result's schema is numbered
// by too.
// ⭐ AND IT SAYS WHICH WAY IT READS, like every other level. Detail records are legitimate on BOTH
// axes (Max, 2026-08-25 and again 2026-08-26: "exactly as a detail record is in the rows, so in the
// columns"): down the page each record is a LINE of the table; across it each record is a COLUMN of
// its own. One level, one word of difference, and the fold hangs it accordingly.
ibDataQueryBuilder& ibDataQueryBuilder::TotalsDetails(ibTotalsAxis axis, std::shared_ptr<ibTotalBranch> branch)
{
	ibTotalLevel level;
	level.m_axis   = axis;
	level.m_branch = std::move(branch);   // null = the common ladder, which is every report without SPLIT
	m_spec.m_totals.push_back(std::move(level));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::TotalBy(const std::shared_ptr<const ibBackendQueryColumn>& col, ibDimensionKind dim)
{
	return TotalByLevel(ibTotalLevel::One(col, dim));
}

ibDataQueryBuilder& ibDataQueryBuilder::TotalBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, ibDimensionKind dim)
{
	if (path.empty()) return *this;
	if (path.size() == 1) return TotalBy(path.front(), dim);   // not a dot-walk — plain dimension column
	// A dot-walk dimension without a synthetic column would project the leaf under its own physical name and
	// CLASH with the main table on a self-reference (Parent.Code). The lowering must route through
	// TotalByDotWalk with a synthetic column; reaching here with a raw path is a programming error.
	ibASSERT_MSG(false, ibT("dot-walk TOTALS dimension must go through TotalByDotWalk (synthetic column)"));
	return *this;
}

ibTotalField ibDataQueryBuilder::DeclareDimDotWalk(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	const std::shared_ptr<const ibBackendQueryColumn>& dimCol, const ibString& alias, ibDimensionKind dim)
{
	if (path.size() < 2 || dimCol == nullptr) return ibTotalField{ nullptr, dim };
	m_spec.m_dimWalks.push_back(ibDotWalkColumn{ path, alias });    // provider projects the leaf under `alias`
	// A NON-SCALAR leaf is projected as a SPREAD under that alias and reassembles on the read — the
	// result has to be told, because only this call knows both halves (see StampResult).
	if (!path.back()->IsRawColumn())
		m_dimObjectReads.push_back({ dimCol->GetColumnId(), alias, path.back() });
	// The fold groups by dimCol's OWN unique model id, and the SQL names the leaf — so the field
	// carries the path that tells them apart (see ibTotalField).
	return ibTotalField{ dimCol, dim, path };
}

ibDataQueryBuilder& ibDataQueryBuilder::TotalByDotWalk(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	const std::shared_ptr<const ibBackendQueryColumn>& dimCol, const ibString& alias, ibDimensionKind dim)
{
	const ibTotalField field = DeclareDimDotWalk(path, dimCol, alias, dim);
	ibTotalLevel level; level.m_fields.push_back(field);
	return TotalByLevel(std::move(level));
}

ibDataQueryBuilder& ibDataQueryBuilder::Having(const ibQueryPredicatePtr& predicate)
{
	// Each Having(tree) adds a conjunct, as Where(tree) does.
	if (!predicate)
		return *this;
	m_spec.m_having = m_spec.m_having
		? ibQueryPredicate::Compose(ibQueryPredicateKind::And, m_spec.m_having, predicate)
		: predicate;
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::SelectPath(
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, const ibString& alias)
{
	if (!path.empty())
		m_spec.m_dotWalks.push_back(ibDotWalkColumn{ path, alias });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::Select(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias)
{
	if (col != nullptr)
		m_spec.m_selectCols.emplace_back(col, alias);
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::SelectExpr(const ibQueryColumnExprPtr& expr, const ibString& alias)
{
	if (expr != nullptr)
		m_spec.m_selectExprs.push_back(ibQueryColumnSelect{ expr, alias });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereKey(const ibGuid& rowGuid)
{
	// Row-key equality — m_col == nullptr means the row-key column in the IR builder.
	m_spec.m_conditions.push_back(ibQueryCondition{
		nullptr, ibQueryFilterOp::Equal, ibValue(ibString(rowGuid)) });
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereKeyIn(const std::vector<ibGuid>& rowGuids)
{
	for (const ibGuid& g : rowGuids)
		m_spec.m_keyIn.push_back(ibValue(ibString(g)));
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::WhereKeyIn(const std::vector<ibValue>& rowKeys)
{
	m_spec.m_keyIn.insert(m_spec.m_keyIn.end(), rowKeys.begin(), rowKeys.end());
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::SetValue(const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& value)
{
	m_spec.m_writeRows.back().emplace_back(column, value);
	m_spec.m_writeAdditive.back().push_back(false);   // index-aligned with the row — always pushed, never sparse
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::AddValue(const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& delta)
{
	m_spec.m_writeRows.back().emplace_back(column, delta);
	m_spec.m_writeAdditive.back().push_back(true);
	return *this;
}

ibDataQueryBuilder& ibDataQueryBuilder::NextRow()
{
	// An empty current row is not a row. A caller whose loop ends with NextRow() — the natural way
	// to write one — would otherwise stage a phantom line of nulls that the INSERT then wrote.
	if (m_spec.m_writeRows.back().empty())
		return *this;

	// Every staged row names the same columns as the one before it, so it is given that room up front: grown
	// cell by cell, a payroll's 72 234 movements reallocated each row's cells several times over (MEASURED
	// 2026-09-14: the largest single share of staging a set's lines, Debug).
	const std::size_t width = m_spec.m_writeRows.back().size();
	m_spec.m_writeRows.emplace_back().reserve(width);
	m_spec.m_writeAdditive.emplace_back().reserve(width);
	return *this;
}

std::vector<ibQuerySortItem> ibDataQueryBuilder::EffectiveSort(
	const std::shared_ptr<const ibBackendQueryable>& queryable, const std::vector<ibQuerySortItem>& userSorts)
{
	// Effective order = user sort ++ the queryable's PRIMARY KEY (a catalog/document's data-reference; a
	// register's recorder+line+period / period+dimensions). The primary key IS the cursor tie-breaker — the
	// same key the anchor node carries as its row-key — and a reference key now compares by its real _RRRef
	// BLOB (BuildAnchorPredicate::ReferenceKeyBlob), so `_RRRef OP blob` agrees with `ORDER BY _RRRef`. L3 just
	// appends what the user sort does not already cover, for a TOTAL order. There is no second identity
	// question beside the key: delete-by-key and key-IN read the SAME primary key (dbTableProvider's
	// RowKeyColumn).
	std::vector<ibQuerySortItem> effective = userSorts;
	for (const std::shared_ptr<const ibBackendQueryColumn>& pk : queryable->GetPrimaryKeyColumns()) {
		if (pk == nullptr) continue;
		bool dup = false;
		for (const ibQuerySortItem& e : effective)
			if (e.m_col == pk) { dup = true; break; }
		if (!dup) effective.push_back(ibQuerySortItem{ pk, true });
	}
	return effective;
}

// ==========================================================================
// Terminals — THIN delegators. The door hands its spec (what it accumulated) to the
// ibBackendQueryProvider it pulls from the queryable.
// It names NO concrete provider and NO L2 type — the provider owns all of that, and a
// computed source's provider realizes the read its own way. (docs §22.4)
// ==========================================================================

// The door runs the query through the COMPOSER (the tree executor) — never a concrete
// provider. For a single source the composer delegates to that source's provider;
// multi-source (Join / Union) it orchestrates. The door is blind to which.
// Columns a later result.Select(mode) must drain into the snapshot = the Select() output list +
// the aggregate inputs + the TotalBy dimension fields (deduped). The door knows them all; it stamps
// them on the result so a fold reads exactly what it needs from one snapshot.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibDataQueryBuilder::MaterialiseColumns() const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
	auto add = [&](const std::shared_ptr<const ibBackendQueryColumn>& c) {
		if (c == nullptr) return;
		for (const std::shared_ptr<const ibBackendQueryColumn>& e : cols) if (e == c) return;
		cols.push_back(c);
	};
	for (const auto& sc : m_spec.m_selectCols)              add(sc.first);
	for (const AggregateItem& a : m_spec.m_aggregates)       add(a.m_col);
	for (const AggregateItem& a : m_spec.m_totalAggregates)  add(a.m_col);   // totals aggregates roll from the snapshot
	for (const ibTotalLevel&  t : m_spec.m_totals)                            // TotalBy dimension fields
		for (const ibTotalField& f : t.m_fields)      add(f.m_col);   // every field of every level
	return cols;
}

// Stamp the materialise-columns + the totals config (TotalBy levels + common totals aggregates) so
// result.Select(kind) folds automatically from one snapshot.
void ibDataQueryBuilder::StampResult(ibDataQueryResult& r) const
{
	r.SetMaterialiseColumns(MaterialiseColumns());
	r.SetTotals(m_spec.m_totals, m_spec.m_totalAggregates, m_totalsOverall, m_totalDerived);
	// …and HOW a dot-walked object dimension is read back — see ibDataQueryResult::m_objectReads.
	for (const ibDimObjectRead& read : m_dimObjectReads)
		r.SetObjectRead(read.m_dimColumnId, read.m_alias, read.m_leaf);
	// …and the source recipe, WITH the ownership of the sources built for this query: the result runs
	// its lazy sub-selections against them after this builder is gone. (Max, 2026-08-19: "the two of
	// them own it — the query dies, the result still holds the skeleton".)
	r.SetSource(m_spec.m_holder, m_spec.m_queryable, m_spec.m_selectCols, m_spec.m_conditions);
}

// An empty temp table, as a result. Nothing here knows WHY the caller wants one — that
// judgement (a closed source under SELECT ALLOWED) belongs to the layer that read the flag.
ibDataQueryResult ibMakeEmptyQueryResult(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	return ibDataQueryResult(ibQueryRamTable{}, queryable);
}

namespace {

// ⭐ THE DOOR TELLS A QUERY MEASUREMENT (queryProfiler.h) WHAT WENT THROUGH IT, while one runs. Every read and every write
// of every front-end — the language, LINQ, the composers, an object's write, a policy's own reads — comes down through
// these terminals, so a measurement held here sees them all, whether they went to the database or stayed in memory.
// Told by what was done and to what: the verb and the sources' names. A terminal entered inside another — a policy's
// own read, the guarded copy going through again — is part of the outer one.
class ibProfiledQuery {
public:
	ibProfiledQuery(const ibDataQueryBuilder& query, const ibChar* verb) : m_told(ibQueryProfiler::IsRunning()) {
		if (m_told)
			ibQueryProfiler::Enter(SourceOf(query, verb));
	}
	~ibProfiledQuery() {
		if (m_told)
			ibQueryProfiler::Leave();
	}

	ibProfiledQuery(const ibProfiledQuery&) = delete;
	ibProfiledQuery& operator=(const ibProfiledQuery&) = delete;

private:
	static ibString SourceOf(const ibDataQueryBuilder& query, const ibChar* verb) {
		std::vector<std::shared_ptr<const ibBackendQueryable>> sources;
		if (!query.GetSources(sources) && query.GetPrimarySource() != nullptr)
			sources.push_back(query.GetPrimarySource());

		ibString text(verb);
		bool first = true;
		for (const std::shared_ptr<const ibBackendQueryable>& source : sources) {
			if (source == nullptr)
				continue;
			text += first ? ibT(" ") : ibT(", ");
			text += source->GetQueryName();
			first = false;
		}
		return text;
	}

	const bool m_told;
};

} // namespace

ibDataQueryResult ibDataQueryBuilder::Execute(const ibReadPageRequest& req) const
{
	const ibProfiledQuery profiled(*this, ibT("Select"));
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;                   // the restricted query carries no policy (no re-entrancy)
		// The policy folds its restriction and lets us through, or refuses — and a refusal is
		// told, never mimed as an empty selection: it either threw with its own words, or said
		// false and the same exception is raised here.
		//
		// UNLESS the author wrote SELECT ALLOWED, which is exactly the sentence "show me what I
		// may see": the refusal then becomes an empty read and the query carries on.
		if (!m_policy->CheckSelect(guarded, ibAccessStage::Table)) {
			if (m_allowed)
				return ibMakeEmptyQueryResult(m_spec.m_queryable);
			ibBackendAccessException::Error(_("reading"));
		}
		return guarded.Execute(req);                  // L4-1 + L4-2 both land here
	}
	ibDataQueryResult r = ExecuteRead(req);
	StampResult(r);
	return r;
}

ibQueryRelPtr ibDataQueryBuilder::BuildRelation() const
{
	// ⭐ A RESTRICTED READ IS FOLDED BEFORE IT IS HANDED OUT — on a copy, as Execute does it, and the relation is the
	// copy's: what goes into somebody else's FROM carries its reader's rights, so nothing is joined past them (FoldPolicy).
	// It answered null under a policy, and every reader that wanted a relation turned the policy off and asked the rights
	// by hand (the journal of documents did).
	if (m_policy != nullptr)
		return ibGuardedDataQueryBuilder(*this).BuildRelation();
	if (m_spec.m_queryable == nullptr)
		return nullptr;

	// …AND NEITHER IS A QUERY THAT STANDS ON ITS OWN DECLARATIONS. A relation goes INSIDE somebody
	// else's FROM, and a `WITH` cannot travel there: it belongs to the top of a statement, and this
	// one is not the top of anything. Handing the relation over regardless would render a name whose
	// declaration stayed behind — a statement the engine cannot parse rather than a slower plan.
	if (!m_spec.m_with.empty())
		return nullptr;

	// ⭐ WHICH LOWERING, DECIDED BY THE SHAPE OF THE QUERY — the same way the terminal endings are
	// chosen (`SelectAggregate()` against `Execute()`), and by the same evidence: a query that names
	// aggregates or group keys FOLDS, one that names neither PROJECTS. Two lowerings rather than one
	// with a flag, because a GROUP BY and a paged read are genuinely different trees.
	//
	// Asked of THIS source's provider. A computed / temp source answers null to both (the base
	// default), which is the honest "cannot be composed with" rather than an empty relation.
	const bool folds = !m_spec.m_aggregates.empty() || !m_spec.m_groupBy.empty();
	return folds ? m_spec.m_queryable->GetProvider().BuildAggregateRelation(m_spec)
	             : m_spec.m_queryable->GetProvider().BuildReadRelation(m_spec);
}

// ⭐ A SEMI-JOIN'S READ, FOLDED AS A RELATION IS — on a copy, and the WHERE is the copy's. It folded by hand: the
// session's policy fetched a second time beside the one the door holds, and the table stage asked of it (2026-11-24).
bool ibDataQueryBuilder::BuildReadPredicate(ibQueryPredicatePtr& where) const
{
	const ibGuardedDataQueryBuilder guarded(*this);
	std::vector<std::shared_ptr<const ibBackendQueryable>> read;
	guarded.GetSources(read);
	if (read.size() != 1)
		return false;
	where = guarded.GetWherePredicate();
	return true;
}

ibDataQueryResult ibDataQueryBuilder::Execute(const ibReadPageRequest& req,
                                             ibRenderedPageCache& cache,
                                             const ibPageSignature& signature) const
{
	const ibProfiledQuery profiled(*this, ibT("Select"));
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckSelect(guarded, ibAccessStage::Table)) {        // the list / paging path lands here too
			if (m_allowed)
				return ibMakeEmptyQueryResult(m_spec.m_queryable);
			ibBackendAccessException::Error(_("reading"));
		}
		return guarded.Execute(req, cache, signature);
	}
	ibDataQueryResult r = ExecuteReadCached(req, cache, signature);
	StampResult(r);
	return r;
}

// ONE ROW OF ZEROS — what a refused AGGREGATE yields under SELECT ALLOWED when there is nothing to
// group by. `SELECT SUM(x) FROM T` returns one row whatever T holds, so answering with NO rows says
// "there is no such question", while the honest answer to "sum of what you may see" over nothing you
// may see is a sum of nothing: zero. (With a GROUP BY the empty result IS right — no groups.)
static ibDataQueryResult MakeZeroAggregateResult(const std::vector<ibAggregateItem>& aggregates,
                                                 const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	ibQueryRamTable table;
	ibQueryId id = 1;
	for (const ibAggregateItem& aggregate : aggregates)
		table.AddColumn(id++, aggregate.m_alias, ibTypeDescription());

	const long row = table.AppendRow();
	id = 1;
	for (size_t i = 0; i < aggregates.size(); ++i)
		table.SetCell(row, id++, ibValue(ibNumber(0)));

	return ibDataQueryResult(std::move(table), queryable);
}

// THE POLICY GUARDS EVERY READ, and an AGGREGATE is a read. It was guarded on the plain terminals
// only, which meant `SELECT Amount FROM X` was refused while `SELECT SUM(Amount) FROM X` answered —
// an inference leak: totals and counts over rows the reader may not see, with SELECT ALLOWED
// silently inert on that path too. (Found by Max, 2026-08-06, by reading; confirmed by the absence
// of any policy mention in the spec and in the whole composer.)
//
// A read that must NOT be filtered says so where it is written, with WithAccessPolicy(nullptr) —
// the verb that already exists for the policy's own set computation. Totals regeneration is the
// case that matters: filtered by the caller's rights it would recompute stored totals from the rows
// that caller happens to see, and wrong totals do not look like an error.
ibDataQueryResult ibDataQueryBuilder::SelectAggregate() const
{
	const ibProfiledQuery profiled(*this, ibT("Aggregate"));
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckSelect(guarded, ibAccessStage::Table)) {
			if (m_allowed)
				return m_spec.m_groupBy.empty() && m_spec.m_groupExprs.empty()
					? MakeZeroAggregateResult(m_spec.m_aggregates, m_spec.m_queryable)
					: ibMakeEmptyQueryResult(m_spec.m_queryable);
			ibBackendAccessException::Error(_("reading"));
		}
		return guarded.SelectAggregate();
	}
	return ExecuteAggregate();
}

// GUARDED TOO. A read terminal with no policy on it is a loaded gun: the first caller gets an unchecked
// read and no one notices, because nothing looks wrong.
// ⭐ THE TOTALS, FOLDED BY THE DBMS — as a RESULT rather than as a bare tree, so a caller that
// speaks in results (the query lowering, and therefore every composition) can use the push-down it
// could not reach before.
//
// True only when the shape actually pushes down: single source, real DB queryable, keys the dialect
// can group by, and a driver that folds levels itself (Firebird 5 / PostgreSQL; SQLite does not).
// Anywhere else this answers false and the caller reads and folds as it always did — the two paths
// produce the same tree, so which one ran is a question of cost, never of the number.
bool ibDataQueryBuilder::TryTotalsPushdown(ibDataQueryResult& out) const
{
	bool paged = false;
	return TryTotalsPushdown(ibReadPageRequest{}, out, paged);   // no page asked: the levels whole
}

bool ibDataQueryBuilder::TryTotalsPushdown(const ibReadPageRequest& page, ibDataQueryResult& out, bool& paged) const
{
	const ibProfiledQuery profiled(*this, ibT("Totals"));
	paged = false;
	if (m_policy != nullptr) {
		// ⭐⭐ A POLICY DECIDES WHAT MAY BE READ, NEVER WHICH ROAD READS IT.
		//
		// This used to answer `false` on the mere PRESENCE of one — and the door's default ctor pulls
		// the session's policy, so in enterprise mode every door has one and the server-side fold
		// could not fire for ANY report, at any setting, on any engine. Nothing said so: the refusal
		// was ahead of the shape, ahead of the dialect, ahead of the flag (found 2026-08-22, after
		// the flag was forced true and still nothing reached Firebird).
		//
		// The house already has the answer, one function down: ask ONCE, then read plainly.
		// `CheckSelect` both authorises and NARROWS — it writes the policy's conditions into the
		// query handed to it — so the guarded copy carries the restriction and needs no policy of its
		// own. Same three lines as SelectTotals / Insert / Update, and the same reason: a restricted
		// query must not re-enter the policy that restricted it.
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckSelect(guarded, ibAccessStage::Table))
			return false;   // not allowed — the ordinary detail read raises it, as it always did
		return guarded.TryTotalsPushdown(page, out, paged);
	}
	// ⭐ DETAIL ROWS MAY BE ASKED FOR NOW. A level with no fields used to be refused here outright —
	// `GROUP BY ROLLUP` folds the rows away, so the answer would have looked right and been missing
	// everything under the last heading. It travels as the PHANTOM LEVEL instead (the row's own
	// identity as the deepest group key, dbTableProvider.cpp), and whether THAT is possible for this
	// source is a question for the tier that knows — the same one asked below. This file states no
	// opinion about it, which is why the check that used to live here is gone rather than moved.

	// ⚠ WHETHER it pushes down is asked of the COMPOSER, not decided here: this file deliberately
	// knows no L2 and no provider internals, and "can this dialect fold levels" is exactly such a
	// question. The door asks; the tier that owns the answer answers.
	ibSelectorTree folded;
	if (!TryFoldTotalsInDbms(page, folded, paged))
		return false;

	out = ibMakeEmptyQueryResult(m_spec.m_queryable);
	out.SetTotals(m_spec.m_totals, m_spec.m_totalAggregates, m_totalsOverall, m_totalDerived);
	out.SetReadyTree(std::move(folded));
	return true;
}

ibSelectorTree ibDataQueryBuilder::SelectTotals() const
{
	const ibProfiledQuery profiled(*this, ibT("Totals"));
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckSelect(guarded, ibAccessStage::Table)) {
			// A TOTALS TREE has no empty form to hand back that is not a lie about its shape, so
			// ALLOWED cannot soften this one: an empty tree and a tree of zeros say different
			// things, and neither is "you may not read this".
			ibBackendAccessException::Error(_("reading"));
		}
		return guarded.SelectTotals();
	}
	// ⭐ THE ROADS A REPORT'S TOTALS TAKE, AND NO OTHER: the source's provider folds the levels where it can
	// (TryTotalsPushdown), else the detail is read and the result folds it — and either tree comes out of the
	// selection's Build, where the figures made of figures are worked out once.
	// 🛑 This door had a fold of its own in memory, by the GROUP BY list, while TotalBy fills the levels: a source
	// whose provider could not fold came back as a tree with no level at all.
	ibDataQueryResult read = ibMakeEmptyQueryResult(nullptr);   // no default state — made as every empty result is
	if (!TryTotalsPushdown(read))
		read = Execute(ibReadPageRequest{});
	return read.Select(ibSelectKind::ibSelectKind_ByGroups).Build();
}

bool ibDataQueryBuilder::Insert() const
{
	const ibProfiledQuery profiled(*this, ibT("Insert"));
	// CREATE. The policy is asked before (the right, plus any check it folds onto the row being
	// made) and again after, with what the statement actually did.
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckCreate(guarded, ibAccessStage::Table))
			ibBackendAccessException::Error(_("creating a record"));
		const long affected = guarded.ExecuteWrite(WriteKind::Insert);
		if (!m_policy->CheckCreate(guarded, ibAccessStage::Value, affected))
			ibBackendAccessException::Error(_("creating a record"));
		return affected >= 0;
	}
	return ExecuteWrite(WriteKind::Insert) >= 0;
}

bool ibDataQueryBuilder::Upsert() const
{
	const ibProfiledQuery profiled(*this, ibT("Upsert"));
	// UPSERT — a "don't know if it exists" write, kept only for callers that do not (yet) emit an explicit
	// create-vs-rewrite event (constants). Row-restricted objects / documents / registers use Insert
	// (create) or Update (rewrite), so this path never carries an RLS predicate to enforce. One native
	// UPDATE-OR-INSERT statement, closed by the dialect.
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckUpdate(guarded, ibAccessStage::Table))
			ibBackendAccessException::Error(_("changing a record"));
		const long affected = guarded.ExecuteWrite(WriteKind::Upsert);
		if (!m_policy->CheckUpdate(guarded, ibAccessStage::Value, affected))
			ibBackendAccessException::Error(_("changing a record"));
		return affected >= 0;
	}
	return ExecuteWrite(WriteKind::Upsert) >= 0;
}

// A REWRITE THAT HIT NOTHING IS A MISS ON THE KEY, NOT A WRITE OF ZERO ROWS — AND IT MUST SAY SO.
//
// `Update()` used to answer `affected >= 0`, so nought rows read as success. The form said "saved",
// the object advanced its in-memory version marker on commit, and the row was never touched: the next
// save then compared the advanced marker against the untouched row and reported "data was changed by
// another user" — about a change that had never happened, on a base with one user. That was the
// visible half. The invisible half was worse: edits simply evaporated.
//
// It happens whenever the key bytes on hand do not match the key bytes stored. Live case: a table
// created before ibReference lost its trailing metaId keeps 20-byte _RRRef values with the old tag,
// the rewrite keys on that very column with today's 16-byte blob, and nothing matches — for those
// rows the object could be read and deleted (DELETE keys off uuid) but never changed.
//
// The distinction that keeps this honest: a rewrite keyed on the PRIMARY KEY alone addresses ONE
// named row, so nought means the row is gone or unreachable — raise. A caller that narrowed with
// .Where(...) asked a QUESTION about a set, and an empty set is a legitimate answer — stay quiet.
// (That is the shape of "clear my children's parent": no children is not a failure.)
void ibDataQueryBuilder::RaiseIfKeyedRewriteMissed(long affected) const
{
	if (affected != 0)
		return;                       // wrote something, or the driver reported failure (< 0) — not this question
	if (!m_spec.m_conditions.empty() || m_spec.m_predicate)
		return;                       // a narrowed rewrite: an empty set is an answer, not a miss

	// ⭐ AND IT NAMES THE ROW. "Not found by its key" without the key is a sentence one can only
	// answer by attaching a debugger: the statement is in the journal but its BOUND VALUES are not,
	// so the one fact that separates "this row is gone" from "we are asking with the wrong key" was
	// missing from the only place that had it in hand (2026-09-01 — a document whose row had just
	// been inserted in the same session refused its own rewrite, and nothing on either side could
	// say whether the two keys were the same key).
	ibString strKey;
	if (m_spec.m_queryable != nullptr && !m_spec.m_writeRows.empty()) {
		for (const std::shared_ptr<const ibBackendQueryColumn>& keyCol : m_spec.m_queryable->GetPrimaryKeyColumns()) {
			if (keyCol == nullptr) continue;
			for (const auto& assigned : m_spec.m_writeRows.front()) {
				if (assigned.first != keyCol) continue;
				if (!strKey.IsEmpty()) strKey += ibT(", ");
				strKey += assigned.second.GetString();
			}
		}
	}

	ibBackendQueryException::Throw(ibBackendQueryException::Kind::RowNotFound, ibBackendQueryException::Format(
		_("'%s': the row to rewrite was not found by its key%s - nothing was written"),
		m_spec.m_queryable != nullptr ? m_spec.m_queryable->GetQueryName() : ibString(ibT("?")),
		strKey.IsEmpty() ? ibString() : ibT(" ") + strKey));
}

bool ibDataQueryBuilder::Update() const
{
	const ibProfiledQuery profiled(*this, ibT("Update"));
	// REWRITE of an existing row — ONE guarded UPDATE: SET the columns, WHERE the key AND the folded RLS
	// predicate. Under a policy 0 rows affected = the row is not one this role may write (the row filter
	// excluded it) -> ACCESS DENIED (fail-closed, mirrors Delete). This is what makes a write Restrict BITE
	// on the object main row — a plain UPSERT (UPDATE OR INSERT, no WHERE) folds the predicate but ignores it.
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckUpdate(guarded, ibAccessStage::Table))   // the right on the table, plus the folded restriction
			ibBackendAccessException::Error(_("changing a record"));
		const long affected = guarded.ExecuteWrite(WriteKind::Update);
		// The SECOND question, the one only the result can answer: did the rewrite happen? Where
		// the right controls a row, nothing rewritten means the filter kept the statement off a row
		// that exists — the policy says so and this returns false or throws. Where it controls a
		// table, the count means nothing and the policy waves it through.
		if (!m_policy->CheckUpdate(guarded, ibAccessStage::Value, affected))
			ibBackendAccessException::Error(_("changing a record"));
		RaiseIfKeyedRewriteMissed(affected);
		return affected >= 0;
	}
	const long affected = ExecuteWrite(WriteKind::Update);
	RaiseIfKeyedRewriteMissed(affected);
	return affected >= 0;
}

bool ibDataQueryBuilder::Delete() const
{
	const ibProfiledQuery profiled(*this, ibT("Delete"));
	if (m_policy != nullptr) {
		ibDataQueryBuilder guarded(*this);
		guarded.m_policy = nullptr;
		if (!m_policy->CheckDelete(guarded, ibAccessStage::Table))   // the right on the table, plus the folded restriction
			ibBackendAccessException::Error(_("deleting a record"));
		const long affected = guarded.ExecuteWrite(WriteKind::Delete);
		// The door does not interpret this number — it hands it back. Deleting rows that are not
		// there is ordinary for a register set; for a row-controlled record it is the filter having
		// kept the statement off a row that exists. Which of the two it is, the policy knows.
		// -1 = the write itself threw (a DB error, not a denial).
		if (!m_policy->CheckDelete(guarded, ibAccessStage::Value, affected))
			ibBackendAccessException::Error(_("deleting a record"));
		return affected >= 0;
	}
	return ExecuteWrite(WriteKind::Delete) >= 0;
}
