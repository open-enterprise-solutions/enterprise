////////////////////////////////////////////////////////////////////////////
//	L4 — lowering: BOTH front-ends land here — L4-1 text (Execute / ExecuteTotals) and
//	L4-2 LINQ (LowerLambda*) -> ibDataQueryBuilder, executed (queryLowering.h)
////////////////////////////////////////////////////////////////////////////

#include "backend/query/queryLowering.h"
#include "queryLoweringInternal.h"         // the words this file shares with the name check and the package

#include "backend/query/queryException.h"  // ibBackendQuerySourceException — L3 refuses in its own variety
#include "core/query/queryRewrite.h"                 // ibQueryRewrite — optimizer pass (AST -> AST)
#include "core/query/queryRender.h"                  // ibQueryOutputName — the ONE answer to "what is this field called"
#include "core/query/queryLexer.h"                   // ibQueryLexer::ParamNames — which words of a query are its parameters
#include "core/query/queryParser.h"                  // ibQueryCastType — the primitive a CAST converts to, as the parser read it
#include "backend/query/queryProfiler.h"                          // ibQueryProfiler::AddPlanStep — what was decided, for whoever measures
#include "backend/query/queryRamTable.h"                          // ibQueryRamTable — a package's temp table IS a snapshot
#include "backend/query/resultSource.h"                           // EvalOverNoRow — a call over constants, worked out
#include "backend/query/queryTempStore.h"                         // ibQueryTempDataStore — WHO keeps the temp tables alive
#include "backend/query/tempTableQueryable.h"                     // ibTempTableQueryable — a table handed in as a PARAMETER is a source
#include "backend/query/queryable.h"                              // ibBackendQueryColumn / ibQueryFilterOp
#include "backend/query/composedQueryColumn.h"                    // ibComposedQueryColumn — a join's output read under its alias
#include "backend/query/columnLayout.h"                           // ColumnFieldNames — a declared query publishes only what it can write
#include "core/query/queryPeriodUnits.h"                       // ibPeriodUnits — the grains Auto offers
#include "backend/query/registerEnum.h"          // ibTurnoverWord — a periodicity given as a value
#include "backend/query/queryHierarchy.h"                         // ibQueryHierarchyScope / ibQueryHierarchyNamedValues — «IN HIERARCHY»
#include "backend/query/queryableFactory.h"                       // ibQueryableFactory — source-namespace resolution; ibQueryableSourceDescriptor — the source that consumes its own condition
#include "backend/query/queryProvider.h"                          // ibBackendQueryProvider — what a source's provider is asked (CanDeclareNamedQuery, ResolveReferenceTarget…)
#include "backend/appData.h"                                      // ibApplicationInstance::GetQueryableFactory
#include "backend/tabularModel.h"     // ibComparisonType
#include "core/fiber/fiber.h"                                     // StackLow — a nested query is native recursion with no count
#include "backend/system/value/valueType.h"   // ibValueTypeDescription::AdjustValue — a field's empty value, for a NULL key
#include "core/query/queryAggregates.h"                           // ibQueryAggregatesFor — CheckNames refuses what a type does not admit

// ⚠ NAMED, NOT INHERITED. std::find / std::remove_if arrived in this file with the grouping and
// prune passes; MSVC hands <algorithm> over transitively and GCC/Clang do not, so the Windows build
// stayed green while the other three CI jobs could not compile it. See docs/portability.md.
#include <algorithm>
#include <set>          // the aggregate inputs already claimed in one TOTALS clause
#include <optional>     // a condition that reads no field is known before any row is — or is not
#include <functional>   // the recursive walks over an expression (std::function)
#include <iterator>     // std::back_inserter — a star written out in its place
#include <unordered_set>                  // the link step matches rows by a key tuple

#include "core/stringTokenizer.h"   // the OVER area may name several groupings, comma-separated

using namespace ibLowering;

// --- the AUXILIARY per-query temp-source registry (decl in queryable.h) ------------
// Thread-local so concurrent sessions don't see each other's transient sources; RAII so a
// query leaves no trace once it finishes. ResolveSource consults it before the metaobject
// factory, returning a registered RAM / temp queryable directly. (Max: L5 registers at L4.)
static thread_local const std::map<ibString, std::shared_ptr<const ibBackendQueryable>>* t_tempSources = nullptr;

ibTempSourceScope::ibTempSourceScope(const std::map<ibString, std::shared_ptr<const ibBackendQueryable>>& sources)
	: m_prev(t_tempSources)
{
	t_tempSources = &sources;
}

ibTempSourceScope::~ibTempSourceScope()
{
	t_tempSources = m_prev;
}

std::shared_ptr<const ibBackendQueryable> ibTempSourceScope::Find(const ibString& name)
{
	if (t_tempSources == nullptr)
		return nullptr;
	const auto it = t_tempSources->find(name);
	return it != t_tempSources->end() ? it->second : nullptr;
}

// --- the results a PACKAGE has named, for the statements that read them (decl in queryable.h) ---
// Same shape and the same lifetime as the temp sources above, and separate from them for a reason:
// a temp table HAS rows, a named result is a QUERY — and which of the two roads a reader takes
// (declare it to the server, or take its rows) is decided by the reader's own lowering.
static thread_local const std::map<ibString, ibQuerySelectPtr>* t_namedResults = nullptr;

ibNamedResultScope::ibNamedResultScope(const std::map<ibString, ibQuerySelectPtr>& results)
	: m_prev(t_namedResults)
{
	t_namedResults = &results;
}

ibNamedResultScope::~ibNamedResultScope()
{
	t_namedResults = m_prev;
}

ibQuerySelectPtr ibNamedResultScope::Find(const ibString& name)
{
	if (t_namedResults == nullptr || name.IsEmpty())
		return nullptr;
	// NAMES IN THIS LANGUAGE MATCH WITHOUT REGARD TO CASE, and the package stores them lower-cased —
	// asked here so every caller says the name the author wrote.
	const auto it = t_namedResults->find(name.Lower());
	return it != t_namedResults->end() ? it->second : nullptr;
}

// The application a query runs on behalf of, for one execution — the composer threads its metadata in through here (parallel
// to the temp-source scope), so ResolveSource resolves by-name metaobject sources against THIS application's factory.
static thread_local const ibMetaData* t_sourceMetaData = nullptr;

ibSourceMetaDataScope::ibSourceMetaDataScope(const ibMetaData* metaData)
	: m_prev(t_sourceMetaData)
{
	t_sourceMetaData = metaData;
}

ibSourceMetaDataScope::~ibSourceMetaDataScope()
{
	t_sourceMetaData = m_prev;
}

const ibMetaData* ibSourceMetaDataScope::Get()
{
	return t_sourceMetaData;
}

// WHOSE sources this query sees: the application in scope, else the global base factory (common / plugin
// sources only — launcher, coderunner before it opens anything). Nothing process-wide is consulted in
// between ON PURPOSE: "which application" is a question the CALLER can always answer, and every
// caller now does — the composer and the dynamic list from their own metadata, the constructor from
// the open one, a script query from the session it runs in. One place asks, so a new caller that
// forgets fails the same way everywhere instead of quietly resolving against someone else's application.
ibQueryableFactory* ibSourceMetaDataScope::GetFactory()
{
	if (ibQueryableFactory* factory = GetSourceFactory(t_sourceMetaData))
		return factory;

	return ibApplicationInstance::GetQueryableFactory();
}

// --- the fields a CAST narrowed, for one query (decl in queryLowering.h) ------------------------------------------
namespace {
// The field a CAST reached on the type it named — the field in every respect, its id included, and the
// type besides. A twin by construction (it answers as its origin), with the identity left as the origin's:
// it is not a second reading of the table, it is the same reading that is not to be taken anywhere else.
class ibCastLeafColumn final : public ibAliasColumn
{
public:
	ibCastLeafColumn(const std::shared_ptr<const ibBackendQueryable>& target, const std::shared_ptr<const ibBackendQueryColumn>& leaf)
		: ibAliasColumn(leaf), m_target(target) {}
	ibQueryId GetColumnId() const override { return Origin()->GetColumnId(); }
	const std::shared_ptr<const ibBackendQueryable>& Target() const { return m_target; }
private:
	std::shared_ptr<const ibBackendQueryable> m_target;
};

// The field a walk through a reference of several types ends on, of every type the walk's ends hold: the field of the type
// that stands for the rest, its id included, read and laid out by its own type. A row brings the value of its own kind's
// field, and typed as another kind's alone it came back empty.
class ibWalkLeafColumn final : public ibAliasColumn
{
public:
	ibWalkLeafColumn(const std::shared_ptr<const ibBackendQueryColumn>& leaf, const ibTypeDescription& type)
		: ibAliasColumn(leaf), m_type(type) {}
	ibQueryId          GetColumnId()      const override { return Origin()->GetColumnId(); }
	ibTypeDescription& GetTypeDesc()      const override { return m_type; }
	ibTypeDescription& GetTypeValueDesc() const override { return m_type; }
	std::vector<ibColumnSlot> DescribeLayout() const override { return ibBackendQueryColumn::DescribeLayout(); }
	bool ReadValue(const ibString& fieldName, const ibMetaData* metaData, ibValue& retValue, ibQueryResult& result, bool createData = false) const override {
		return ibBackendQueryColumn::ReadValue(fieldName, metaData, retValue, result, createData);
	}
	void BindValue(ibQueryStatement& statement, const ibMetaData* metaData, const ibValue& value, int& position) const override {
		ibBackendQueryColumn::BindValue(statement, metaData, value, position);
	}
	ibValue CreateValue() const override                        { return ibBackendQueryColumn::CreateValue(); }
	ibValue AdjustValue() const override                        { return ibBackendQueryColumn::AdjustValue(); }
	ibValue AdjustValue(const ibValue& varValue) const override { return ibBackendQueryColumn::AdjustValue(varValue); }
private:
	mutable ibTypeDescription m_type;
};
} // namespace

// The query a thread is lowering, for the fields its CASTs narrowed (ibCastLeafScope) — null outside every door.
static thread_local ibCastLeafScope* t_castLeafScope = nullptr;

ibCastLeafScope::ibCastLeafScope()
{
	if (t_castLeafScope == nullptr) {
		t_castLeafScope = this;
		m_outermost     = true;
	}
}

ibCastLeafScope::~ibCastLeafScope()
{
	if (m_outermost)
		t_castLeafScope = nullptr;
}

// Made once per (type, field) in the query's scope (ibCastLeafScope), so a walk named twice in one query — grouped by
// and sorted by — is one column, and the paths compare as one. The column holds nothing of its own but the two —
// whatever it is asked, it asks them — and the field and the table it stands for are held by the column itself.
std::shared_ptr<const ibBackendQueryColumn> CastLeaf(const std::shared_ptr<const ibBackendQueryable>& target,
	const std::shared_ptr<const ibBackendQueryColumn>& leaf)
{
	if (target == nullptr || leaf == nullptr)
		return leaf;
	if (t_castLeafScope == nullptr)
		return std::make_shared<ibCastLeafColumn>(target, leaf);
	std::shared_ptr<const ibBackendQueryColumn>& slot = t_castLeafScope->m_leaves[{ target, leaf }];
	if (slot == nullptr)
		slot = std::make_shared<ibCastLeafColumn>(target, leaf);
	return slot;
}

std::shared_ptr<const ibBackendQueryColumn> WalkLeaf(const std::shared_ptr<const ibBackendQueryColumn>& leaf,
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& ends)
{
	if (leaf == nullptr)
		return leaf;
	ibTypeDescription type = leaf->GetTypeValueDesc();
	for (const std::shared_ptr<const ibBackendQueryColumn>& end : ends) {
		if (end->GetColumnKind() != ibBackendQueryColumn::Kind::Composite)
			return leaf;   // a field that reads itself is of one type wherever it stands
		type = type.Union(end->GetTypeValueDesc());
	}
	if (type == leaf->GetTypeValueDesc())
		return leaf;
	if (t_castLeafScope == nullptr)
		return std::make_shared<ibWalkLeafColumn>(leaf, type);
	std::shared_ptr<const ibBackendQueryColumn>& slot = t_castLeafScope->m_ends[{ leaf, type.GetClsidList() }];
	if (slot == nullptr)
		slot = std::make_shared<ibWalkLeafColumn>(leaf, type);
	return slot;
}

std::shared_ptr<const ibBackendQueryable> CastTarget(const std::shared_ptr<const ibBackendQueryColumn>& next)
{
	const std::shared_ptr<const ibCastLeafColumn> cast = std::dynamic_pointer_cast<const ibCastLeafColumn>(next);
	return cast != nullptr ? cast->Target() : nullptr;
}

// Compared by the table behind the two, not by pointer alone: the type the CAST resolved and the target a reference
// resolves may be two queryables over one table. The table is the source's own id (GetQueryTableId — a metaobject's,
// 0 for a source with none), so the lowering asks the face and names no metaobject.
bool WalkEnters(const std::shared_ptr<const ibBackendQueryable>& target, const std::shared_ptr<const ibBackendQueryColumn>& next)
{
	const std::shared_ptr<const ibBackendQueryable> named = CastTarget(next);
	if (named == nullptr || named == target)
		return true;
	return target != nullptr && named->GetQueryTableId() != 0
	    && named->GetQueryTableId() == target->GetQueryTableId();
}

// Asked ONCE, of the whole tree, because it is a property of the tree (queryLowering.h).
bool ExprIsAnsweredHere(const ibQueryColumnExprPtr& e)
{
	if (e == nullptr) return false;
	if (e->m_kind == ibQueryColumnExprKind::ValueAsk || e->m_kind == ibQueryColumnExprKind::OutputRef)
		return true;
	if (ExprIsAnsweredHere(e->m_lhs) || ExprIsAnsweredHere(e->m_rhs)
	 || ExprIsAnsweredHere(e->m_else)) return true;
	for (const ibQueryColumnExprPtr& a : e->m_args) if (ExprIsAnsweredHere(a)) return true;
	for (const auto& wt : e->m_cases)               if (ExprIsAnsweredHere(wt.second) || ibProvider::PredicateAsksTheValue(wt.first)) return true;
	return false;
}

namespace ibLowering {

// ⭐ THE NAME A GROUPED WALK IS PROJECTED AND READ BACK UNDER — spelled from the walk itself, so the GROUP BY
// that adds the key and the projection that reads it arrive at one name without handing it to each other.
// Two walks ending in one field (`AccountDr.Code`, `AccountCr.Code`) are one COLUMN, and a grouped read
// that asked the result by the column read the first twice; by the walk they are `gw_AccountDr_Code` and
// `gw_AccountCr_Code` (measured 2026-09-16, the ledger's correspondence matrix grouped by codes).
ibString GroupedWalkAlias(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
{
	ibString alias = ibT("gw");
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : path)
		if (col != nullptr)
			alias += ibT("_") + col->GetName();
	return alias;
}

// (queryLoweringInternal.h says what it is for.)
void ThrowQueryException(unsigned int line, unsigned int col, const ibString& msg)
{
	// ⚠ NO PLACE IS SAID AS NO PLACE. A refusal raised without a span used to print "(line 0,
	// position 0)", which reads as a place — the first line of the query, where the mistake
	// usually is not. Nothing is printed instead, and the reader is not sent to a line that
	// answers nothing.
	//
	// And the number a person reads is 1-BASED, as it already is on the syntax path (queryParser):
	// the raw offset travels as DATA to ErrorAt, where a caret wants it, and only the SENTENCE is
	// shifted. Printing both spellings of the same number was one of the two ways a position here
	// could mislead.
	// THE NAME VARIETY, not the syntax one: everything raised through here is the LOWERING refusing —
	// the text read perfectly and the application refuses it, a name that is not there or a rule the
	// names break. The lexer and the parser raise the other (queryException.h).
	if (line == 0)
		ibBackendQueryNameException::Error(_("Query: %s"), msg);
	else
		ibBackendQueryNameException::ErrorAt(line, col,
			_("Query: %s (line %u, position %u)"), msg, line, col + 1);
}

// A nested predicate, expression or subquery is native recursion. The
// interpreter's count does not see it. Refuse while the refusal still fits.
static void RefuseIfQueryStackLow(unsigned int line, unsigned int col)
{
	if (ibFiber::StackLow())
		ThrowQueryException(line, col, _("it is nested deeper than the stack allows"));
}

// `DATETIME(y, m, d[, h, mi, s])` as the date it denotes - the wall-clock reading of the parts
// (fdatetime.h), settled once for the two roads that fold it (a parameter's value and a projected
// constant). A day the calendar does not have is refused with the query's own line and column;
// a month or day written as 0 is read as 1, as it always was.
static ibValue DateTimeOfParts(const int parts[6], const ibQueryAstExpr& e)
{
	const int year = parts[0], month = parts[1] > 0 ? parts[1] : 1, day = parts[2] > 0 ? parts[2] : 1;
	const int hour = parts[3], minute = parts[4], second = parts[5];
	if (hour < 0 || minute < 0 || second < 0
		|| !ibDateTime::IsADate(year, static_cast<unsigned>(month), static_cast<unsigned>(day),
		                        static_cast<unsigned>(hour), static_cast<unsigned>(minute), static_cast<unsigned>(second)))
		ThrowQueryException(e.m_line, e.m_col, _("DATETIME was given a date that does not exist"));
	return ibValue(ibDateTime(year, static_cast<unsigned>(month), static_cast<unsigned>(day),
		static_cast<unsigned>(hour), static_cast<unsigned>(minute), static_cast<unsigned>(second)));
}

// ⭐⭐ WHO ANSWERS `IN HIERARCHY` decides how the word leaves the lowering — not what the query's sources are.
//   Door   — a WHERE handed to the door: the values go AS NAMED, with the word on the leaf, and the side that
//            filters the rows answers it — the database has the server walk the subtree (dbTableProvider
//            BuildSubtreeIn), rows in memory get it read where they are filtered (queryProvider SubtreeResolved).
//   Here   — a condition inside an EXPRESSION (a CASE's WHEN): whoever evaluates the expression — the server,
//            a base in memory, the result over its rows — is handed a list, so the subtree is read here.
//   Source — a condition handed to a SOURCE, which folds by the word (queryable.h, ibQueryCondition::m_unfold).
enum class ibHierarchyAnswer { Door, Here, Source };

ibQueryPredicatePtr BuildWherePredicate(const std::vector<ibSourceBinding>& sources,
                                        const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params,
                                        bool allowDotWalk, ibHierarchyAnswer answer = ibHierarchyAnswer::Door);   // defined below
static ibQueryPredicatePtr BuildSourceCondition(const std::vector<ibSourceBinding>& scope, const ibQueryAstExprPtr& condition,
                                                const std::map<ibString, ibValue>& params, bool runs);   // defined below

ibQueryJoinKind MapJoinKind(ibQueryJoinKindAst k);   // defined below — the source resolver asks it of the reader's joins

// `JOIN root.ref AS x` — no ON: a join named by the reference it walks, when `root` is a source of the query. Whose
// source it is, the one asking knows.
static bool NamesReferencePath(const ibQueryAstJoin& join)
{
	return !join.m_on && !join.m_source.m_subquery && join.m_source.m_name.size() > 1;
}

// ⭐ THE NAMES ONE SELECT READS OF ONE OF ITS SOURCES — ibQueryReadColumns, taken from the text.
//
// Every column path contributes its first segment, and its second when the first is the source's name:
// `T.CorrAccount.Code` reads `CorrAccount`, a bare `CorrAccount` reads it too: a bare name is
// a field of the one source that has it (OwnerOfBareColumn), so to a table without it the name says nothing.
// ⚠ A NAME THAT IS AN OUTPUT'S IS NO FIELD: counted as one, `ORDER BY Warehouse` over an output called so cut the
// balance by the warehouse nobody read. A nested SELECT is read for the paths qualified by this source (the rest
// are its own). `*` in any form reads everything.
void CollectReadNames(const ibQueryAstExprPtr& e, const ibString& sourceName, bool qualifiedOnly,
                      ibQueryReadColumns& read);

// Every expression of one SELECT's clauses that can name a column — one list, for the select itself and for a
// select nested inside it, so the two readings cannot come to walk different clauses.
void CollectReadNamesOfSelect(const ibQuerySelect& select, const ibString& sourceName, bool qualifiedOnly,
                              ibQueryReadColumns& read)
{
	const auto walk = [&](const ibQueryAstExprPtr& e) { CollectReadNames(e, sourceName, qualifiedOnly, read); };
	for (const ibQueryProjection& projection : select.m_projections) walk(projection.m_expr);
	for (const ibQueryAstJoin& join : select.m_joins) {
		walk(join.m_on);
		// `JOIN B.Product AS P` reads the reference it walks through, and no expression says so.
		if (NamesReferencePath(join) && join.m_source.m_name.front().IsSameAs(sourceName, false))
			read.m_names.push_back(join.m_source.m_name[1]);
	}
	walk(select.m_where);
	for (const ibQueryAstExprPtr& key : select.m_groupBy) walk(key);
	walk(select.m_having);
	for (const ibQueryOrderItem& item : select.m_orderBy)
		if (ibQueryFindOutput(select, item.m_expr) == nullptr)   // a sort by an output reads what the output does, walked above
			walk(item.m_expr);
	// (INDEX BY names the outputs alone — CheckIndexNamesOutputs — so it reads nothing of a source.)
	// …AND THE TOTALS: a level may group by a field no output shows, a figure may fold one.
	const auto walkLevels = [&](const std::vector<ibQueryTotalDim>& levels) {
		for (const ibQueryTotalDim& level : levels)
			for (const ibQueryTotalField& field : level.m_fields) walk(field.m_expr);
	};
	for (const ibQueryTotalAggregate& figure : select.m_totalsAggregates) walk(figure.m_expr);
	walkLevels(select.m_totalsBy);
	for (const ibQueryTotalSplit& split : select.m_totalsSplits) walkLevels(split.m_levels);
}

void CollectReadNames(const ibQueryAstExprPtr& e, const ibString& sourceName, bool qualifiedOnly,
                      ibQueryReadColumns& read)
{
	if (!e || read.m_all)
		return;
	if (e->m_subquery)
		CollectReadNamesOfSelect(*e->m_subquery, sourceName, /*qualifiedOnly*/ true, read);
	if (e->m_kind == ibQueryAstExprKind::Column && !e->m_path.empty()) {
		const bool qualified = e->m_path.size() > 1 && e->m_path.front().IsSameAs(sourceName, false);
		if (qualified)
			read.m_names.push_back(e->m_path[1]);
		else if (!qualifiedOnly)
			read.m_names.push_back(e->m_path.front());
	}
	const auto walk = [&](const ibQueryAstExprPtr& child) { CollectReadNames(child, sourceName, qualifiedOnly, read); };
	ibQueryForEachOperand(*e, walk);
	if (e->m_over) {   // the frame of a windowed call is no operand of it
		for (const ibQueryAstExprPtr& key : e->m_over->m_partitionBy) walk(key);
		for (const ibQueryOrderItem& item : e->m_over->m_orderBy) walk(item.m_expr);
	}
}

ibQueryReadColumns ReadColumnsOf(const ibQuerySelect* ast, const ibString& sourceName)
{
	ibQueryReadColumns read;
	if (ast == nullptr || ast->m_selectAll)
		return read;   // nobody said, or `SELECT *` — everything is read
	read.m_all = false;
	// (`T.*` is every field of T and none of another's: WithStarsSpelled writes it out by the same name.)
	for (const ibQueryProjection& projection : ast->m_projections)
		if (projection.m_star && (!projection.m_expr || projection.m_expr->m_path.empty()
		                          || projection.m_expr->m_path.front().IsSameAs(sourceName, false))) {
			read.m_all = true;
			return read;
		}
	CollectReadNamesOfSelect(*ast, sourceName, /*qualifiedOnly*/ false, read);
	return read;
}

// ⭐⭐ THE ARGUMENT THAT DECIDES A TABLE'S COLUMNS — a periodicity: with a month there is a period, with a recorder the
// document too, with nothing neither (ibRegisterViewColumnFits).
//
// Given by a parameter it is decided when the query runs, so two questions of it are answered here. DESCRIBED — its
// names checked, its output offered to a report's settings — the query is asked with every column. RUN with a value that
// gives fewer, an output that reads a missing one is empty (WithAbsentColumnsEmpty): the reader of a report picks Month
// or leaves the choice blank, and the report its author wrote with a period and a document answers either way. It was
// described by the parameter's empty value, as the interval read whole, and a report could not take a periodicity from
// its reader at all — "unknown attribute 'Period'" (2026-12-22).
std::vector<ibString> ColumnsGivenBy(const ibQueryableSourceDescriptor& descriptor, size_t at, const ibValue& value)
{
	std::vector<ibValue> args(at + 1);
	args[at] = value;
	std::vector<ibString> names;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : descriptor.GetQueryColumns(args))
		if (column != nullptr)
			names.push_back(column->GetName());
	return names;
}

// What the application declares under a source's name; null for a nested query, a temporary table, a name nothing answers to.
ibQueryableSourceDescriptor* FindDescriptor(const ibQuerySource& source)
{
	if (source.m_subquery || source.m_name.size() < 2)
		return nullptr;
	ibString name = source.m_name[1];
	for (size_t i = 2; i < source.m_name.size(); ++i)
		name << ibT(".") << source.m_name[i];
	ibQueryableFactory* const factory = ibSourceMetaDataScope::GetFactory();
	return factory != nullptr ? factory->FindDescriptor(source.m_name[0], name) : nullptr;
}

// The place of a virtual table's general condition — `Condition`, ibAppendRegisterConditionParameter's word, the one that
// only filters its rows, inside its read. declared.size() where it has none.
size_t FilterSlotOf(const std::vector<ibQuerySourceParameter>& declared)
{
	return static_cast<size_t>(std::find_if(declared.begin(), declared.end(), [](const ibQuerySourceParameter& slot) {
		return slot.m_condition && slot.m_consumedBySource && slot.m_name.IsSameAs(ibT("Condition"), false);
	}) - declared.begin());
}

// A source whose columns a parameter decides: its descriptor and that argument's place; null for any other.
ibQueryableSourceDescriptor* ColumnsByParameter(const ibQuerySource& source, size_t& at)
{
	ibQueryableSourceDescriptor* const descriptor = source.m_args.empty() ? nullptr : FindDescriptor(source);
	if (descriptor == nullptr)
		return nullptr;
	std::vector<ibQuerySourceParameter> declared;
	descriptor->DescribeParameters(declared);
	for (at = 0; at < declared.size() && at < source.m_args.size(); ++at)
		if (!declared[at].m_condition && !declared[at].m_choices.empty() && source.m_args[at] && source.m_args[at]->m_kind == ibQueryAstExprKind::Param)
			return descriptor;
	return nullptr;
}

// ⭐⭐ WHAT AN ARGUMENT WITH A LIST TAKES (Max, 2026-12-22): a word of the list, nothing, or a parameter of its type — a
// periodicity, a fill method. Anything else is refused by name, with what it takes: a misspelt word or a string read as
// "nothing given" answers a different question than the one asked. Answered as the word, the source's own vocabulary.
ibValue ChoiceGiven(const ibQuerySourceParameter& slot, const ibQueryAstExpr& arg, const std::map<ibString, ibValue>& params)
{
	if (arg.m_kind == ibQueryAstExprKind::Column) {
		for (const ibString& word : slot.m_choices)
			if (!arg.m_arg && arg.m_path.size() == 1 && word.IsSameAs(arg.m_path.front(), false))
				return ibValue(word);
		if (arg.m_path.size() == 1 && arg.m_path.front() == g_autoOwnPeriod)
			return ibValue(arg.m_path.front());   // Auto, decided
	}
	else {
		const ibValue given = EvalValue(arg, params);
		if (given.IsEmpty())
			return ibValue();
		if (slot.m_type.ContainType(given.GetClassType()))
			return ibTurnoverWord(given);
	}
	ibString words;
	for (const ibString& word : slot.m_choices)
		words << (words.IsEmpty() ? ibT("") : ibT(", ")) << word;
	ThrowQueryException(arg.m_line, arg.m_col, _("%s does not take %s: it is one of %s, a parameter of the type %s, or left out"),
		slot.m_name, ibRenderQueryExpr(arg), words,
		slot.m_type.GetClsidCount() > 0 ? ibValue::GetNameObjectFromId(slot.m_type.GetByIdx(0)) : ibString());
	return ibValue();
}

// Resolve the FROM / JOIN source namespace.name to a queryable through the source
// factory appData owns (built-in metaobject families + plugin / external sources).
//
// `conditionsOut` collects the CONDITION arguments of a virtual table — the ones this function
// must not evaluate (see below). Null when the caller has nowhere to put them: name checking, for
// instance, only wants to know whether the source resolves at all.
// `readBy` is the select that reads the source, for a table whose rows depend on what is read of it
// (ReadColumnsOf); null reads everything.
//
// ⭐ WHAT COMES BACK IS THE CALLER'S TO HOLD. A virtual table's reading is made from this call and owned by the
// one asking (ibQueryableSourceDescriptor::CreateQueryable); a temporary table, whose registry keeps it, and a
// table as declared, whose descriptor keeps it, come back shared without owning.
std::shared_ptr<const ibBackendQueryable> ResolveSource(const ibQuerySource& src, const std::map<ibString, ibValue>& params,
                                                        std::vector<ibQueryAstExprPtr>* conditionsOut,
                                                        const ibQuerySelect* readBy)
{
	// A TEMP TABLE IS A BARE NAME. `SELECT … INTO Sales` then `FROM Sales` — no <Kind>. prefix,
	// because a temp table has no metaclass to name: it is what the previous statement left.
	// Asked FIRST and asked of the auxiliary registry, so a package reads the way it was written.
	if (src.m_name.size() == 1) {
		// (`&Goods` is never the package's `Goods` — the ampersand names the parameter, below.)
		if (!src.m_parameter)
			if (const std::shared_ptr<const ibBackendQueryable> tmp = ibTempSourceScope::Find(src.m_name[0]))
				return tmp;

		// ⭐ …OR A TABLE HANDED IN AS A PARAMETER. `FROM &Goods` where `Goods` is a bound value table:
		// the table is DECLARED OUTSIDE and passed in, which is the other kind of temp table and the
		// one a caller controls. `SELECT … INTO Sales` makes one; this one arrives already full.
		//
		// Nothing new was needed for it. A runtime table is already a first-class source
		// (ibTempTableQueryable — the same wrap `Data.From(table)` and the LINQ joins use), and the
		// parameters already reach the lowering; what was missing was that resolving a SOURCE never
		// looked at them, so a query could take a table as a VALUE and not as a TABLE.
		//
		// ⚠ ONE SOURCE FOR THE RUN, HELD BY THE RUN: a source resolved once is read many times, and the map is keyed by
		// name so two mentions of the same parameter are ONE source rather than two snapshots of it. The map only KNOWS
		// the wrap; whoever reads it holds it (the door, a result's later reads), and the wrap holds the table. It held
		// both for as long as the thread lived: the last table bound under a name stayed in memory after its query, and
		// a server's worker let its references go at thread exit, after the application was gone, and fell (#882).
		//
		// 🛑 …AND THE WRAP IS OF THIS TABLE, not of this name. Keyed by the name alone, the first table ever bound
		// to `Goods` on a thread answered for `&Goods` for the rest of that thread's life: a later query handed
		// another table read the old one's columns and its ROWS, without a word (2026-09-28 — a bench joining its
		// own `&Goods` was told its `Item` column did not exist, because the table in hand was yesterday's). So the
		// table wrapped is kept beside the wrap and asked each time: another table — or the same one reshaped —
		// makes a new wrap. Within one run the table is the same, so the source the door already holds stays put.
		//
		// ⭐ ONLY WHERE THE AMPERSAND SAYS SO. `&Goods` is the temporary table whose rows come from the parameter;
		// `Goods` is the temporary table of that name — the package's, or the manager's — and a parameter that
		// happens to share the name is not asked (Max, 2026-09-28: the ampersand is where the rows come from).
		const ibValue* const bound = src.m_parameter ? FindParam(params, src.m_name[0]) : nullptr;
		if (bound != nullptr) {
			struct ibBoundTable {
				const ibValueModelStorage*          m_table = nullptr;      // compared only while the wrap, holding it, lives
				unsigned int                        m_columns = 0;
				const ibMetaData*                   m_metaData = nullptr;   // the application its references are read in
				std::weak_ptr<ibTempTableQueryable> m_wrap;
			};
			static thread_local std::map<ibString, ibBoundTable> s_boundTables;
			ibValueModelStorage* table = nullptr;   // a table of values, a tree, a value list — any model whose rows are in memory
			bound->ConvertToValue(table);
			const unsigned int columns = table != nullptr && table->GetColumnCollection() != nullptr
				? table->GetColumnCollection()->GetColumnCount() : 0;
			const ibMetaData* metaData = ibSourceMetaDataScope::Get();
			ibBoundTable& held = s_boundTables[src.m_name[0]];
			std::shared_ptr<ibTempTableQueryable> wrap = held.m_wrap.lock();
			if (wrap == nullptr || held.m_table != table || held.m_columns != columns || held.m_metaData != metaData) {
				wrap = std::make_shared<ibTempTableQueryable>(*bound, metaData);
				held.m_table    = table;
				held.m_columns  = columns;
				held.m_metaData = metaData;
				held.m_wrap     = wrap;
			}
			if (!wrap->GetQueryColumns().empty())
				return wrap;
			s_boundTables.erase(src.m_name[0]);
		}
		// NO TABLE TO READ — none given, or what is given has no columns. Said of the parameter: the verdict on a table of
		// the application below, "a source must be <Kind>.<Name>", sent the author to rewrite a source written right.
		if (src.m_parameter) {
			if (ReadColumnsOf(readBy, ibQuerySourceName(src)).m_all)
				ThrowQueryException(src.m_line, src.m_col, _("no table is given for '&%s' yet, and SELECT * does not say which fields it has: name the ones the query reads"), src.m_name[0]);
			ThrowQueryException(src.m_line, src.m_col, _("'&%s' is read as a table, and there is none in it: nothing was given, or what was given has no columns"), src.m_name[0]);
		}
	}

	if (src.m_name.size() < 2)
		ThrowQueryException(0, 0, _("a source must be <Kind>.<Name>"));

	// ns = the first segment (the metaclass kind — English canonical, as the descriptors
	// register); the rest join into the object name, so a virtual table reads as
	// <Kind>.<Object>.<Table> -> name="Object.Table" (the register's balance / turnover / slice
	// descriptor registers under that composite name).
	const ibString& ns = src.m_name[0];
	ibString name = src.m_name[1];
	for (size_t i = 2; i < src.m_name.size(); ++i)
		name += ibT(".") + src.m_name[i];

	// Resolve through the application the query runs ON BEHALF OF — see ibSourceMetaDataScope::GetFactory for the order.
	ibQueryableFactory* factory = ibSourceMetaDataScope::GetFactory();

	// The AUXILIARY per-query registry: a transient (RAM / temp) source the composer registered under a
	// unique local name (`Temp.t0`). It IS a complete L3 queryable — return it directly, bypassing the
	// metaobject factory (which carries no descriptor for it). (temp-table feature)
	//
	// 🛑 …ASKED ONLY WHERE THE FACTORY HAS NO SUCH OBJECT. The registry is keyed by the object's name alone
	// and holds the package's temporary tables too, so asked first it answered `Catalog.Goods` with the
	// package's own `Goods` temporary table — a join of the two read the temporary table twice and the
	// catalog's `Ref` was "unknown" (2026-09-28, a bench putting `&Goods` INTO `Goods`).
	const bool applicationHasIt = factory != nullptr && factory->HasNamespace(ns)
		&& factory->FindDescriptor(ns, name) != nullptr;
	if (!applicationHasIt)
		if (const std::shared_ptr<const ibBackendQueryable> tmp = ibTempSourceScope::Find(name))
			return tmp;
	if (factory == nullptr) {
		ThrowQueryException(0, 0, _("the query engine is not available (no application data)"));
		return nullptr;
	}
	if (!factory->HasNamespace(ns)) {
		// ⭐ A KIND NOBODY REGISTERED LOOKS EXACTLY LIKE A KIND THAT DOES NOT EXIST. A metatype reaches
		// the factory only if its own KIND registered a source descriptor (each does so in its
		// OnAfterRun — commonObject.cpp), so a missed registration reads to the author as "there is no
		// such thing", with nothing to distinguish the two. The journal says which it was.
		// …and WHICH source was asked for, because the kind alone cannot tell the two cases apart.
		// A kind is registered by its metatype's own OnAfterRun, so a read that happens WHILE the
		// application is still loading finds it missing and the same read succeeds seconds later
		// (measured 2026-08-23: `ChartOfCharacteristicTypes` unregistered at 16:42:25, resolving at
		// 16:42:28 in the same session). Naming the object says whose load order it is.
		ibJournalInfo(ibT("query.road"), ibT("source '%s.%s': kind '%s' is not registered with this application"),
		              ns, name, ns);
		ThrowQueryException(0, 0, ibString::Format(_("unknown metaobject kind '%s'"), ns));
		return nullptr;
	}

	// Source-call args (Balance(&Period, …)) -> the descriptor's CreateQueryable. The reading copies
	// them by value (e.g. ibBalanceQueryable stores m_period), so these locals may die after it is made.
	//
	// ⚠ NOT EVERY ARGUMENT IS A VALUE. A source declares what its arguments MEAN
	// (DescribeParameters), and a CONDITION one is a predicate over the table's own columns —
	// evaluating it here would ask for the value of `Warehouse = &Store` with no row to read it
	// from. So the condition is NOT evaluated. A source that CONSUMES it (every register's virtual
	// table does) is handed it lowered, below, and applies it inside its own read — before the fold.
	// A source that does not gets it back as sugar: qualified with this source's alias and ANDed into
	// the WHERE.
	//
	// Its slot still travels, as an empty value: the descriptor reads its arguments by position,
	// and an empty filter is what "no filter" has always looked like to it.
	std::vector<ibQuerySourceParameter> declared;
	if (ibQueryableSourceDescriptor* descriptor = factory->FindDescriptor(ns, name))
		descriptor->DescribeParameters(declared);

	// 🛑 AN ARGUMENT PAST THE LAST ONE THE SOURCE DECLARED IS REFUSED, NOT DROPPED. A source reads its
	// arguments by position and never looks past the ones it declared, so an extra one simply vanished: the
	// accounting listing asked for `"Period DESC", 10` after it lost its Order and Top came back unordered and
	// uncut, and read as an answer (measured 2026-09-21) - an ignored ORDER BY is the kind of wrong nobody
	// notices. A source that declares nothing is not judged here: it has not said what it takes.
	if (!declared.empty() && src.m_args.size() > declared.size()) {
		ibString names;
		for (const ibQuerySourceParameter& parameter : declared)
			names += (names.IsEmpty() ? ibString() : ibString(ibT(", "))) + parameter.m_name;
		ibBackendQueryNameException::ErrorAt(src.m_line, src.m_col,
			_("'%s' takes %d arguments (%s), and %d were given. How its rows are ordered and how many are taken is said in the query around it: ORDER BY, FIRST."),
			ns + ibT(".") + name, static_cast<int>(declared.size()), names, static_cast<int>(src.m_args.size()));
	}

	// ⚠ A CONDITION SLOT TAKES EITHER SHAPE, and the shape decides the road — not the declaration.
	// `Balance(&P, Warehouse = &W)` is a predicate and becomes a condition; `Balance(&P, &Filter)`
	// hands the source a VALUE (the filter structure it has always understood) and must keep doing
	// so. Sending a bare `&Filter` into the WHERE produced `WHERE &Filter`, which is not a condition
	// at all — the engine said "unsupported WHERE expression" about text nobody wrote that way.
	//
	// ⚠ A BARE FIELD IN A CONDITION SLOT IS A CONDITION TOO — `BalanceAndTurnovers(&From, &To, , ,
	// Account.OffBalance)` asks for the off-balance accounts, exactly as `WHERE T.Account.OffBalance` does
	// (BuildWherePredicate reads it as `= TRUE`). A field is never a value for the source: there is no row to
	// read it from. Taken for one, the slot evaluated it and the report refused with "expected a literal or
	// a parameter as the comparison value" (2026-09-17) — while the name check, which swallows what cannot be
	// evaluated without running, had called the same query sound. So did REFS.
	const auto isPredicate = [](const ibQueryAstExpr& e) {
		switch (e.m_kind) {
		case ibQueryAstExprKind::Compare:
		case ibQueryAstExprKind::Logical:
		case ibQueryAstExprKind::Not:
		case ibQueryAstExprKind::In:
		case ibQueryAstExprKind::Like:
		case ibQueryAstExprKind::Between:
		case ibQueryAstExprKind::IsNull:
		case ibQueryAstExprKind::Refs:
		case ibQueryAstExprKind::Column:
			return true;
		default:
			return false;   // a parameter, a literal, a computation — a VALUE for the source
		}
	};

	// ⭐⭐ A CONDITION THE SOURCE CONSUMES ITSELF NEVER REACHES THE WHERE.
	//
	// The ordinary condition slot is sugar for "AND this into the query around the reading", and that
	// is right while the condition only SELECTS rows. It is wrong when the source has to ACT on it: an
	// accounting register asked for accounts «in hierarchy» reports the subordinates UNDER the account
	// that was named, and a filter applied AROUND the reading cannot fold — it can only remove rows the
	// reading already produced, which for `HIERARCHYONLY` removes exactly the rows the fold made.
	//
	// So a slot declared `m_consumedBySource` is lowered HERE and handed to the source by position.
	// Resolved against the source's CONDITION SCOPE, because the companion this call builds does not
	// exist yet — the scope is its stable side (a register's movements), where those columns live
	// anyway.
	// ⭐⭐ A CONDITION THE SOURCE CONSUMES ITSELF NEVER REACHES THE WHERE.
	//
	// The ordinary condition slot is sugar for "AND this into the query around the reading", which is
	// right while the condition only SELECTS rows. It is wrong when the source has to ACT on it: an
	// accounting register asked for accounts «in hierarchy» reports the subordinates UNDER the account
	// that was named, and a filter applied AROUND the reading cannot fold — it can only remove rows the
	// reading already produced, which under `HIERARCHYONLY` removes exactly the rows the fold made.
	//
	// Resolved against the source's CONDITION SCOPE, because the companion this call builds does not
	// exist yet — the scope is its stable side (a register's movements), where those columns live
	// anyway. And the word travels with it, unexpanded, for the source to fold by (ibHierarchyAnswer::Source).
	ibQueryableSourceDescriptor* descriptor = factory->FindDescriptor(ns, name);
	std::shared_ptr<const ibBackendQueryable> conditionScope = descriptor != nullptr ? descriptor->GetConditionScope() : nullptr;
	std::vector<ibQueryPredicatePtr> consumed(declared.size());

	// What the query reads of the table — its text, and the conditions below that go into the WHERE around it.
	ibQueryReadColumns read = ReadColumnsOf(readBy, ibQuerySourceName(src));

	std::vector<ibValue>  argVals;
	for (size_t i = 0; i < src.m_args.size(); ++i) {
		const bool isCondition = i < declared.size() && declared[i].m_condition
			&& src.m_args[i] && isPredicate(*src.m_args[i]);
		if (isCondition) {
			if (i < declared.size() && declared[i].m_consumedBySource && conditionScope != nullptr) {
				const std::vector<ibSourceBinding> scope{ ibSourceBinding{ ibString(), conditionScope } };
				consumed[i] = BuildSourceCondition(scope, src.m_args[i], params, /*runs*/ conditionsOut != nullptr);
				argVals.push_back(ibValue());
				continue;
			}
			if (conditionsOut != nullptr)
				conditionsOut->push_back(src.m_args[i]);
			CollectReadNames(src.m_args[i], ibQuerySourceName(src), false, read);
			argVals.push_back(ibValue());
			continue;
		}
		if (!src.m_args[i]) {
			argVals.push_back(ibValue());
			continue;
		}

		// ⭐ A CLOSED SET IS NAMED, NOT QUOTED. `Turnovers(, , Hour, )` — the periodicity is a MEMBER
		// of the set the source declared, and a member is written the way every name in this language
		// is written: bare. The parser has no way to know that slot is special, so it reads `Hour` as
		// a one-segment column path; here, where the DECLARATION is at hand, it is read back as the
		// word it is.
		//
		// (It was written quoted for exactly one build. A quoted word is a string, and the query text
		// usually lives inside a script string literal where quotes double — so it reached the module
		// as `""Hour""` and read as a mistake, which it was.)
		if (i < declared.size() && !declared[i].m_condition && !declared[i].m_choices.empty()
		    && (conditionsOut != nullptr || src.m_args[i]->m_kind != ibQueryAstExprKind::Param)) {
			argVals.push_back(ChoiceGiven(declared[i], *src.m_args[i], params));
			continue;
		}

		// ⚠ CHECKING NAMES IS NOT RUNNING. `conditionsOut == nullptr` is the checking path (nobody
		// asked for the conditions because nobody is going to execute them), and there a parameter
		// with no value is NORMAL: the constructor is where a query is WRITTEN, and its parameters
		// are set by the code that later runs it. Raising there painted the verdict line red over a
		// query that is perfectly well-formed — telling the author to fix something that is not
		// theirs to fix here.
		//
		// At execution the same missing value still raises, in EvalValue's own words: that is where
		// it genuinely is a mistake.
		if (conditionsOut == nullptr) {
			try { argVals.push_back(EvalValue(*src.m_args[i], params)); }
			catch (const ibCoreException&) { argVals.push_back(ibValue()); }
		}
		else {
			// ⭐ EMPTY IS NOT GIVEN — a report's reader who leaves the period blank asks for all of it. A blank date is a date
			// all the same, the first there is, and as the end of an interval it left no rows at all (2026-12-22).
			const ibValue given = EvalValue(*src.m_args[i], params);
			argVals.push_back(given.IsEmpty() ? ibValue() : given);
		}
	}
	// ⭐ …AND THE READER'S OWN WHERE, WHERE IT ONLY SELECTS THE TABLE'S ROWS (docs/private/query-builder.md § 4.2). A
	// term of it over fields the general condition admits (GetConditionColumns — a balance's dimensions, never a
	// resource it folds) says inside the reading what it says around it, and inside it is read BEFORE the fold:
	// `WHERE B.Warehouse <> …` over a balance stood after its GROUP BY, every warehouse folded and then one kept, while
	// the same words in the table's own argument went into its read of the totals (measured 12-22). A report's filter
	// passed down into its author's query (rule 2b, queryRewrite) arrives here as such a term.
	//
	// Only into the general slot — `Condition`, ibAppendRegisterConditionParameter's word — which filters, the hierarchy
	// word included; an account condition FOLDS by that word, which a WHERE does not. The term stays in the WHERE as
	// well, so what goes inside is a COPY, and a copy may go wherever it removes only rows the WHERE would remove anyway:
	//   * a term over this table, which no join pads — the FROM, or an inner join;
	//   * a term over this table where its join pads it (a LEFT join brings it) — only one no empty row passes:
	//     `=`, `IN (…)`, `IN HIERARCHY`, with no empty value. A padded row is empty there, and a test it fails drops it
	//     over the join whether the table was narrowed or not; `<>`, NOT, IS NULL let it through, and narrowed, the
	//     table would pad rows it did not before;
	//   * a term over ANOTHER table's field that an ON equates with a field of this one (`ON S.Item = G.Ref`, a term over
	//     `G.Ref`; ibQueryEquatedFields) — said in this table's words. A row of it the test fails meets only rows of the
	//     other the same test fails, which the WHERE drops; a field born of the join reaches the table it came from.
	// A RIGHT or FULL join pads what came before it, and takes none of this.
	if (conditionsOut != nullptr && conditionScope != nullptr && readBy != nullptr && readBy->m_where) {
		const ibString alias = ibQuerySourceName(src);
		const ibQueryAstJoin* bringing = nullptr;
		bool padsAll = false;
		for (const ibQueryAstJoin& join : readBy->m_joins) {
			if (&join.m_source == &src)
				bringing = &join;
			const ibQueryJoinKind kind = MapJoinKind(join.m_kind);
			padsAll = padsAll || kind == ibQueryJoinKind::Right || kind == ibQueryJoinKind::Full;
		}
		const bool reached = !padsAll && (bringing != nullptr || &src == &readBy->m_from);
		const bool padded  = bringing != nullptr && MapJoinKind(bringing->m_kind) == ibQueryJoinKind::Left;

		const auto equal = ibQueryEquatedFields(*readBy, src);
		const ibQueryRewrite::ibAsks asks = RewriteAsks(params);
		const auto equalTo = [&equal](const std::vector<ibString>& path) -> const ibString* {
			for (const auto& [other, mine] : equal)
				if (path.size() >= 2 && path[0].IsSameAs(other[0], false) && path[1].IsSameAs(other[1], false))
					return &mine;
			return nullptr;
		};
		// The term said over this table: its own fields as they are, an equated field in this table's words.
		const std::function<ibQueryAstExprPtr(const ibQueryAstExprPtr&)> restated = [&](const ibQueryAstExprPtr& e) -> ibQueryAstExprPtr {
			if (!e)
				return nullptr;
			ibQueryAstExprPtr copy = std::make_shared<ibQueryAstExpr>(*e);
			ibQueryForEachChild(*copy, [&](ibQueryAstExprPtr& child) { child = restated(child); });
			if (copy->m_kind == ibQueryAstExprKind::Column && !copy->m_arg)
				if (const ibString* mine = equalTo(copy->m_path)) {
					copy->m_path[0] = alias;
					copy->m_path[1] = *mine;
				}
			return copy;
		};
		const std::function<bool(const ibQueryAstExprPtr&)> nests = [&nests](const ibQueryAstExprPtr& e) {
			if (!e)
				return false;
			if (e->m_subquery)
				return true;
			bool found = false;
			ibQueryForEachChild(*e, [&](const ibQueryAstExprPtr& child) { found = found || nests(child); });
			return found;
		};
		if (const size_t i = FilterSlotOf(declared); reached && i < declared.size()) {
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> admitted = descriptor->GetConditionColumns(declared[i].m_name);
			const auto admits = [&admitted](const ibString& field) {
				return std::any_of(admitted.begin(), admitted.end(), [&field](const std::shared_ptr<const ibBackendQueryColumn>& c) {
					return c != nullptr && c->GetName().IsSameAs(field, false);
				});
			};
			const std::vector<ibSourceBinding> scope{ ibSourceBinding{ alias, conditionScope } };
			std::vector<ibQueryAstExprPtr> terms;
			ibQueryFlattenAnd(readBy->m_where, terms);
			for (const ibQueryAstExprPtr& term : terms) {
				if (!term || ibQueryMentionsAggregate(term) || nests(term))
					continue;
				std::vector<ibQueryAstExprPtr> columns;
				CollectColumns(term, columns);
				const auto all = [&columns](const auto& test) {
					return !columns.empty() && std::all_of(columns.begin(), columns.end(), test);
				};
				const bool own = all([&](const ibQueryAstExprPtr& c) {
					return !c->m_arg && c->m_path.size() >= 2 && c->m_path[0].IsSameAs(alias, false) && admits(c->m_path[1]);
				});
				const bool throughOn = !own && all([&](const ibQueryAstExprPtr& c) {
					const ibString* mine = c->m_arg ? nullptr : equalTo(c->m_path);
					return mine != nullptr && admits(*mine);
				});
				if (!(own && (!padded || ibQueryRejectsEmpty(term, asks))) && !throughOn)
					continue;
				try {
					const ibQueryAstExprPtr said = own ? term : restated(term);
					const ibQueryPredicatePtr inside = BuildSourceCondition(scope, said, params, /*runs*/ true);
					consumed[i] = consumed[i] ? ibQueryPredicate::Compose(ibQueryPredicateKind::And, consumed[i], inside) : inside;
					ibJournalInfo(ibT("query.road"), ibT("a WHERE term over '%s' is read inside '%s', by its condition%s"),
						columns.front()->m_path[0], alias, own ? ibT("") : ibT(" (through its ON)"));
					ibQueryProfiler::AddPlanStep(ibString::Format(own ? _("The filter by %s goes into %s") : _("The filter by %s goes, through the ON, into %s"),
						ibQueryFieldsOf({ term }, *readBy), PlanNameOf(src)));
				}
				catch (const ibCoreException& err) {   // the WHERE keeps it, and says in its own words what it cannot
					ibJournalInfo(ibT("query.road"), ibT("a WHERE term over '%s' stays the WHERE's: %s"), alias, err.GetErrorDescription());
				}
			}
		}
	}

	std::vector<ibValue*> argPtrs;
	for (ibValue& v : argVals)
		argPtrs.push_back(&v);

	const auto readingOf = [&](const ibQueryReadColumns& columns) {
		return descriptor != nullptr
			? descriptor->CreateQueryable(argPtrs.empty() ? nullptr : argPtrs.data(),
			                              static_cast<long>(argPtrs.size()), consumed, columns)
			: nullptr;
	};

	// ⭐⭐ THE WHERE A TABLE IS READ UNDER GOES WHERE THE AUTHOR'S CONDITION GOES — inside it, before the fold.
	//
	// A folded table is kept apart by what the query reads of it, and its reader's rights may name what the query does
	// not: laid over the finished rows, `Warehouse <> "bar"` finds no Warehouse there — the figures of the forbidden
	// one already stand in the sum. The builder says that WHERE (BuildReadPredicate), over the reading with EVERY
	// column, and it rides with the call. Not one source's condition, or refused — everything counts as read, and the
	// read itself is restricted or refused as over any table: describing a query, which comes this way too, reads no row.
	//
	// ⚠ ONLY WHERE THE CONDITION SLOT IS (a scope to select by), AND ONLY TO READ: a check of names asks nothing.
	if (conditionsOut != nullptr && conditionScope != nullptr && !read.m_all) {
		bool said = false;
		try {
			ibDataQueryBuilder scope;
			scope.From(readingOf(ibQueryReadColumns()));
			said = scope.BuildReadPredicate(read.m_restriction);
		}
		catch (const ibBackendAccessException&) {}   // the read says it, with its own words
		if (!said)
			read = ibQueryReadColumns();
	}

	read.m_allowed = readBy != nullptr && readBy->m_allowed;

	// The consumed conditions ride WITH the call, by slot, and so do the columns the query reads of the
	// table — the reading made from them is this query's.
	std::shared_ptr<const ibBackendQueryable> q = readingOf(read);
	if (q == nullptr) {
		ThrowQueryException(src.m_line, src.m_col,
			ibString::Format(_("metaobject '%s.%s' not found or cannot be queried"), ns, name));
		return nullptr;
	}
	return q;
}

// One resolved source in a query: its alias + queryable. A single-source query is a list of one
// (alias may be empty); a JOIN adds one binding per joined source. Column resolution picks the
// source by alias prefix (`b.Field`), else searches all sources (the primary, sources[0], first).
// (ibSourceBinding itself is defined near the top of this file — the source resolver needs it, and a
//  resolver that runs BEFORE the sources are bound is exactly what a consumed condition is lowered
//  in.)

// ⭐⭐ IS THIS A SOURCE THIS RESOLVER CANNOT SEE INTO? A nested select, a temp table made by a
// statement outside this check — the query READS it, its columns are simply not knowable here.
//
// It has to be asked apart from "is there a source called that", because a binding with no queryable
// answers null to both and the two mean opposite things: one is a table that is GONE (say so, loudly)
// and the other is a table that is THERE (say nothing). Conflating them is how a perfectly good field
// of a nested query got reported as left over from a table the query does not read.
bool SourceIsOpaque(const std::vector<ibSourceBinding>& sources, const ibString& name)
{
	if (name.IsEmpty())
		return false;
	for (const ibSourceBinding& binding : sources)
		if (binding.m_q == nullptr && !binding.m_alias.IsEmpty() && binding.m_alias.IsSameAs(name, false))
			return true;
	return false;
}

// Find the source an alias names, or null if the first path segment is not a known alias.
std::shared_ptr<const ibBackendQueryable> SourceForAlias(const std::vector<ibSourceBinding>& sources, const ibString& alias)
{
	if (!alias.empty())
		for (const ibSourceBinding& s : sources)
			if (!s.m_alias.empty() && s.m_alias.CmpNoCase(alias) == 0) return s.m_q;
	return nullptr;
}

// ⭐ IS THIS TABLE ALREADY IN THE FROM? — asked of the ORIGIN on both sides, so a third reading of
// one table sees the first two as the same table and not as two different sources. What comes back
// is the signal to give the new reading columns of its own (ibAliasQueryable).
//
// ⭐⭐ AND IT ANSWERS WITH THE LATEST READING, NOT WITH "YES". A twin's column ids are its origin's
// ids with the Alias kind stamped on, so a third reading built from the SAME origin would be given
// the SAME ids as the second — two sources indistinguishable again, which is the very thing the twin
// exists to prevent. Built from the second, it stamps the kind onto an already-stamped value and
// lands somewhere new (queryColumn.h, SyntheticId). Hence "the last one", not "any one".
const ibSourceBinding* LatestReadingOf(const std::vector<ibSourceBinding>& sources,
                                       const std::shared_ptr<const ibBackendQueryable>& q)
{
	const std::shared_ptr<const ibBackendQueryable> origin = ibOriginQueryable(q);
	if (origin == nullptr)
		return nullptr;
	const ibSourceBinding* latest = nullptr;
	for (const ibSourceBinding& s : sources)
		if (s.m_q != nullptr && ibOriginQueryable(s.m_q) == origin)
			latest = &s;
	return latest;
}

// ⭐⭐ …AND A DIFFERENT SOURCE CARRYING THE SAME COLUMN NUMBERS IS A SECOND READING TOO, as far as a
// composed row can tell — a row is keyed by column id, and it cannot know two objects stand behind one
// number.
//
// Two shapes hand the same numbers to two different sources, and both answer plausibly: two nested
// queries side by side each number what they mint from their own zero (ibSubqueryQueryable), and two
// calls of one virtual table (`Stock.Balance(&A) AS X JOIN Stock.Balance(&B) AS Y`) are two objects
// publishing one register's ids. Measured 2026-09-17: `(SELECT Item, SUM(Quantity) AS M …) AS D JOIN
// (SELECT Item, MAX(Quantity) AS N …) AS C` gave D.M the maximum on every row, and the right side of a
// balance joined to the same balance at another date came back empty while it read one row alone.
//
// The origin test above cannot see either — the origins differ — so this one asks the question the
// row asks: is any number already taken.
bool SharesColumnNumbers(const std::vector<ibSourceBinding>& sources, const ibBackendQueryable& q)
{
	std::set<ibQueryId> taken;
	for (const ibSourceBinding& s : sources)
		if (s.m_q != nullptr)
			for (const std::shared_ptr<const ibBackendQueryColumn>& c : s.m_q->GetQueryColumns())
				if (c != nullptr) taken.insert(c->GetColumnId());
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : q.GetQueryColumns())
		if (c != nullptr && taken.contains(c->GetColumnId()))
			return true;
	return false;
}

// 🛑⭐⭐ TWO SURFACES OF ONE REGISTER SHARE THEIR COLUMN NUMBERS — A REAL DEFECT (history; both halves
// below are now answered: the surfaces stamp their figures with ids of their own, and two CALLS of one
// surface are wrapped by SharesColumnNumbers above. Measured 2026-09-17: `Stock.Balance(&A) AS X RIGHT
// JOIN Stock.Balance(&B, …) AS Y` answers Y's row with X empty — the wrap kept the surface's parameters,
// because a twin is read through its origin (MaterialiseLeafToRam), and the origin IS the surface.)
//
// A register has several derived surfaces — Balance, Turnovers, the totals bundle — and each
// republishes the register's own attributes AS THEMSELVES: same name, same storage field, same
// METAID (registerQueryLowering.h does this deliberately, so a surface stays interchangeable with
// the register as a source). Two of them in one query are two DIFFERENT objects with two different
// origins, so LatestReadingOf above cannot see them, and both publish `Goods` as 1067. A row is a
// `std::map<ibQueryId, ibValue>` (queryRamTable.h), so they are one cell.
//
// MEASURED 2026-09-09 on a live base, and it answers plausibly rather than failing — the worst kind:
//
//     SELECT B.Goods, B.QuantityBalance, T.Goods, T.QuantityTurnover
//     FROM …GoodsInWarehouses.Balance(, ) AS B
//     LEFT JOIN …GoodsInWarehouses.Turnovers(&P1, &P2, , ) AS T ON T.Goods = B.Goods
//
// over a period with NO movements (the same Turnovers read ALONE returns 0 rows). `T.QuantityTurnover`
// correctly reads 0 — it has an id of its own — while `T.Goods`, sharing 1067, shows the LEFT side's
// item. An outer join's unmatched side reporting the matched side's value, silently.
//
// ⚠ WHAT WAS TRIED AND FAILED: wrapping the colliding source in ibAliasQueryable, the cure for "one
// table read twice". Both variants — wrapping the prior reading, and wrapping this source — turned 8
// rows into 521 and answered a movement-free period with movement figures: the wrapper republishes
// columns off the ORIGIN, and a derived surface's origin is the unfiltered temp table, so the
// surface's own parameters are lost. The wrapper fixes NUMBERING; the thing that needs fixing here
// is numbering AND the surface stays the surface.
//
// WHERE THE CURE PROBABLY IS, for whoever takes this next: either a surface stamps the attributes it
// republishes with an id of its own (SyntheticKind::Derived over the attribute's metaId, which keeps
// the name and the type and changes only the number), or a row stops being keyed by column id alone.
// The first is local to registerQueryLowering.h and does not touch the join at all.

// The single source that OWNS a bare (unqualified) column. Fails on AMBIGUITY — a bare column that
// exists in more than one joined source must be qualified with an alias (SQL "ambiguous column"). Returns
// null only when no source owns it (the caller reports "unknown attribute") or sources is empty.
std::shared_ptr<const ibBackendQueryable> OwnerOfBareColumn(const std::vector<ibSourceBinding>& sources, const ibString& name,
                                            int line, int col)
{
	std::shared_ptr<const ibBackendQueryable> owner;
	for (const ibSourceBinding& s : sources)
		// A binding with no queryable behind it is skipped, not dereferenced — same reason as the
		// guard in ResolvePath: this runs over queries that are still being written.
		if (s.m_q != nullptr && s.m_q->ResolveColumnByName(name) != nullptr) {
			if (owner != nullptr)
				ThrowQueryException(line, col, ibString::Format(
					_("ambiguous attribute '%s': it is in more than one source: qualify it with an alias (e.g. a.%s)"),
					name, name));
			owner = s.m_q;
		}
	return owner;
}

// Reject a DUPLICATE source alias — the same alias on two FROM/JOIN sources makes every `alias.col`
// reference ambiguous (SQL "table name specified more than once"). Synthetic dot-walk / ref-join aliases
// are unique by construction, so only user-written aliases can collide here.
void RequireAliasFree(const std::vector<ibSourceBinding>& sources, const ibString& alias, int line, int col)
{
	if (!alias.empty() && SourceForAlias(sources, alias) != nullptr)
		ThrowQueryException(line, col, ibString::Format(
			_("duplicate source alias '%s': each FROM / JOIN source needs a distinct alias"), alias));
}

// ⚠ TWO COLUMNS OF ONE SOURCE ON ONE NUMBER — refused, because nothing below can tell them apart: a row is
// keyed by column id, and a further reading (SharesColumnNumbers) stamps both alike. A minted id is exact
// while it fits and a hash past it (queryColumn.h, SyntheticId), so two can meet only by chance — and then
// the query is refused, rather than one column's value read out of the other's cell. One column published
// twice is one column.
void RequireDistinctColumnNumbers(const ibBackendQueryable& source, const ibString& alias, int line, int col)
{
	std::map<ibQueryId, const ibBackendQueryColumn*> seen;
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : source.GetQueryColumns()) {
		if (c == nullptr)
			continue;
		const auto [it, added] = seen.emplace(c->GetColumnId(), c.get());
		if (!added && it->second != c.get())
			ThrowQueryException(line, col, ibString::Format(
				_("two columns of source '%s' share one id: '%s' and '%s'"), alias, it->second->GetName(), c->GetName()));
	}
}

// ⭐⭐ THE NAME THE AUTHOR CALLS IT BY — for a refusal, which is read by whoever wrote the query and
// nobody else. `GetQueryName()` answers with the name the SCHEMA gave it: a register's balance
// surface says `AccumulationRegister1041_Balance`, a string that appears nowhere in the query and
// that the reader has no way to connect to what they typed ("what is 1041?"). The binding already
// holds the spoken name — the alias when one was written, the last segment of the path otherwise
// (ibQuerySourceName) — so the refusal points at the FROM the reader can see (2026-09-02).
//
// The storage name is not lost: it is what the SQL and the journal carry, where it belongs.
ibString SpokenSourceName(const std::vector<ibSourceBinding>& sources, const std::shared_ptr<const ibBackendQueryable>& q)
{
	for (const ibSourceBinding& s : sources)
		if (s.m_q == q && !s.m_alias.empty())
			return s.m_alias;
	return q != nullptr ? q->GetQueryName() : ibString();
}

// A SINGLE column (for WHERE / ORDER / aggregate arg / GROUP BY): `alias.col` -> the aliased
// source's column; bare `col` -> the one source that owns it (ambiguous across sources -> error). Dot-walk
// paths are rejected here (only the projection resolves them, via ResolvePath).
std::shared_ptr<const ibBackendQueryColumn> ResolveColumnSingle(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e)
{
	const std::vector<ibString>& path = e.m_path;

	if (path.size() == 2) {
		std::shared_ptr<const ibBackendQueryable> q = SourceForAlias(sources, path[0]);
		if (q != nullptr) {
			std::shared_ptr<const ibBackendQueryColumn> col = q->ResolveColumnByName(path[1]);
			// ⭐ AND THE SOURCE IS NAMED. "unknown attribute 'PointInTime'" is true and unactionable:
			// the author knows what they wrote, and what they need is WHICH table was asked — a
			// document has a moment, a register or a wrapped subquery does not, and the answer to
			// that decides whether the field or the table is the thing to change (2026-08-23).
			if (col == nullptr)
				ThrowQueryException(e.m_line, e.m_col, ibString::Format(
					_("unknown attribute '%s' on source '%s'"), path[1], SpokenSourceName(sources, q)));
			return col;
		}
		// path[0] is not an alias -> a dot-walk (Producer.Name), not allowed in this clause yet.
	}
	else if (path.size() == 1) {
		std::shared_ptr<const ibBackendQueryable> q = OwnerOfBareColumn(sources, path[0], e.m_line, e.m_col);   // ambiguous -> Fail
		if (q == nullptr) {
			// A BARE name belongs to NO source here, so the thing to say is which ones were asked —
			// the reader can then see whether the table they meant is even in the query.
			ibString asked;
			for (const ibSourceBinding& s : sources)
				if (s.m_q != nullptr)
					asked += (asked.IsEmpty() ? ibT("") : ibT(", ")) + SpokenSourceName(sources, s.m_q);
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(
				_("unknown attribute '%s': no source of this query has it (asked: %s)"), path[0], asked));
		}
		return q->ResolveColumnByName(path[0]);
	}

	// ⭐ AND THE REFUSAL SAYS WHICH OF THE TWO THIS IS. Reaching here means the path is neither
	// `<source>.<field>` nor a bare field — and that happens for two different reasons a reader has
	// to tell apart: a walk of three or more segments (`Producer.Region.Name`, genuinely not carried
	// in this clause), or a two-segment path whose FIRST word names no source of this query at all —
	// a misspelled alias, or one that was never written. The old text announced a dot-walk for both,
	// so an author whose alias was simply wrong went looking for a missing feature (2026-09-04).
	ibString written;
	for (const ibString& segment : path)
		written += (written.IsEmpty() ? ibString() : ibString(ibT("."))) + segment;

	if (path.size() == 2) {
		ibString asked;
		for (const ibSourceBinding& s : sources)
			if (s.m_q != nullptr)
				asked += (asked.IsEmpty() ? ibString() : ibString(ibT(", "))) + SpokenSourceName(sources, s.m_q);
		ThrowQueryException(e.m_line, e.m_col, ibString::Format(
			_("'%s': this query has no source called '%s' (it reads: %s). If '%s' is a field to walk "
			  "THROUGH, this clause does not carry a walk yet."),
			written, path[0], asked, path[0]));
	}

	ThrowQueryException(e.m_line, e.m_col, ibString::Format(
		_("'%s' walks through a reference, which this clause does not carry yet: name the field on a "
		  "source of the query, or join the table it walks to"), written));
	return nullptr;
}

// (A TABLE ONE WALK REACHES A SECOND WAY needed a twin of its own while the walks of a source read in memory were
//  joined over rows keyed by column id — `T.Account.Code, T.CorrAccount.Code` both landed in one cell (2026-09-16).
//  Every walk is the statement's now, on a base in memory too, and SQL qualifies each join by its own alias.)

// Whether the rest of a walk, `path` from its segment `k`, goes through on this table: the field is there, and one of the
// tables it refers to carries what follows. A table once asked of a segment is not asked again (`refused`): a reference to
// any document of forty has forty tables behind every hop.
static bool WalkGoesThrough(const std::shared_ptr<const ibBackendQueryable>& table, const std::vector<ibString>& path, size_t k,
	std::set<std::pair<size_t, const ibBackendQueryable*>>& refused)
{
	if (table == nullptr || refused.count({ k, table.get() }) > 0)
		return false;
	if (const std::shared_ptr<const ibBackendQueryColumn> col = table->ResolveColumnByName(path[k])) {
		if (k + 1 == path.size())
			return true;
		if (const std::shared_ptr<const ibBackendQueryable> single = table->GetProvider().ResolveReferenceTarget(table, col)) {
			if (WalkGoesThrough(single, path, k + 1, refused))
				return true;
		}
		else
			for (const std::shared_ptr<const ibBackendQueryable>& target : table->GetProvider().ResolveReferenceTargets(table, col))
				if (WalkGoesThrough(target, path, k + 1, refused))
					return true;
	}
	refused.insert({ k, table.get() });
	return false;
}

// …and every field the walk ends on, one of each table it reaches: the kinds need not hold the same types in it.
static void WalkEnds(const std::shared_ptr<const ibBackendQueryable>& table, const std::vector<ibString>& path, size_t k,
	std::set<std::pair<size_t, const ibBackendQueryable*>>& walked, std::vector<std::shared_ptr<const ibBackendQueryColumn>>& ends)
{
	if (table == nullptr || !walked.insert({ k, table.get() }).second)
		return;
	const std::shared_ptr<const ibBackendQueryColumn> col = table->ResolveColumnByName(path[k]);
	if (col == nullptr)
		return;
	if (k + 1 == path.size())
		ends.push_back(col);
	else if (const std::shared_ptr<const ibBackendQueryable> single = table->GetProvider().ResolveReferenceTarget(table, col))
		WalkEnds(single, path, k + 1, walked, ends);
	else
		for (const std::shared_ptr<const ibBackendQueryable>& target : table->GetProvider().ResolveReferenceTargets(table, col))
			WalkEnds(target, path, k + 1, walked, ends);
}

// A reference dot-walk path (Producer.Name | b.Producer.Name) -> the chain of columns SelectPath
// wants. An alias prefix selects the starting source; otherwise the walk starts on the source that
// owns the first segment (primary first).
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ResolvePath(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e)
{
	// ⚠ A PATH IS A NAME, AND SOME EXPRESSIONS HAVE NONE. A call, a literal, an arithmetic node carry
	// an EMPTY path, and every line below indexes into it — which is a debug break in a std::vector,
	// not a refusal (Max, 2026-09-05: "vector subscript out of range", with the whole lowering on the
	// stack). Whoever asked for a path out of something that is not a name asked the wrong question;
	// this says so in the query's own words instead of dying.
	if (e.m_path.empty() && e.m_kind != ibQueryAstExprKind::Column)
		ThrowQueryException(e.m_line, e.m_col, _("expected a field here, not a computed expression"));

	const std::vector<ibString>& path = e.m_path;
	size_t i = 0;
	std::shared_ptr<const ibBackendQueryable> cur = sources.empty() ? nullptr : sources[0].m_q;

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;

	// ⭐ A WALK ROOTED ON A CAST. `CAST(Recorder AS Document.Order).Number` — the cast names WHICH of
	// a composite reference's types is meant, and the walk continues into that one.
	//
	// This is the whole of what CAST is for. A composite reference has no single set of fields behind
	// it, so the hop below refuses it ("not a single-target reference") — correctly, because there is
	// no one answer. Saying which type is meant supplies the answer, and from that point on this is
	// an ORDINARY dot-walk: the chain it builds is [the reference column, …, the leaf], exactly the
	// shape SelectPath and ExpandDotWalkJoins already consume. Nothing downstream learns a new trick.
	if (e.m_arg && e.m_arg->m_kind == ibQueryAstExprKind::Cast) {
		const ibQueryAstExpr& cast = *e.m_arg;
		if (!cast.m_arg || cast.m_arg->m_kind != ibQueryAstExprKind::Column)
			ThrowQueryException(cast.m_line, cast.m_col, _("CAST expects a field to narrow"));

		// The reference column being narrowed — resolved the ordinary way, so `p.Recorder` works.
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> root = ResolvePath(sources, *cast.m_arg);
		if (root.empty())
			return cols;
		cols = root;

		// ⚠ A WALK NEEDS A TABLE, and a one-word target is not one. `CAST(Code AS Number)` CONVERTS — a value
		// answered over the row (CastTargetType, the AsType question) — and a number has no fields to walk into.
		if (cast.m_path.size() == 1) {
			ThrowQueryException(cast.m_line, cast.m_col, ibString::Format(
				_("a walk after CAST continues into a table a reference points at (%s); '%s' has no fields"),
				ibT("Catalog.Products"), cast.m_path[0]));
			return cols;
		}

		// …AND THE TABLE IT IS NARROWED TO: the one a reference of the named type points at, found as a reference
		// finds its table (ReferenceTargetsOf) — the table as declared, which outlives every column walked on it.
		// The type is the one a CAST standing as a value is brought to (CastTargetType, resolved as a FROM resolves
		// the name), so a cast cannot name something the language could not have named after FROM, and anything
		// that is not a table a reference points at is refused there, in its own words.
		const std::vector<std::shared_ptr<const ibBackendQueryable>> tables =
			ReferenceTargetsOf(ibSourceMetaDataScope::Get(), CastTargetType(cast));
		if (tables.empty())
			return cols;
		cur = tables.front();
		i = 0;   // the whole trailing path is walked on the target
		for (size_t k = 0; k < path.size(); ++k) {
			std::shared_ptr<const ibBackendQueryColumn> col = cur->ResolveColumnByName(path[k]);
			if (col == nullptr) {
				ThrowQueryException(e.m_line, e.m_col, ibString::Format(
					_("unknown attribute '%s' on source '%s'"), path[k], SpokenSourceName(sources, cur)));
				return cols;
			}
			// ⭐⭐ THE FIRST FIELD ON THE NAMED TYPE CARRIES THE NARROWING. A walk through a reference with
			// several types takes every type that has the field, by name — which is what `Recorder.Number`
			// means, and exactly not what the cast says: `CAST(Analytics AS Catalog.Goods).Description` read
			// a counterparty's description too, the cast deciding nothing (measured 2026-09-17). The field
			// stands in the path as a column that knows the type (CastLeaf), and every
			// road forks on it (WalkEnters).
			cols.push_back(k == 0 ? CastLeaf(cur, col) : col);
			if (k + 1 < path.size()) {
				std::shared_ptr<const ibBackendQueryable> next = cur->GetProvider().ResolveReferenceTarget(cur, col);
				if (next == nullptr) {
					ThrowQueryException(e.m_line, e.m_col, ibString::Format(
						_("'%s' is not a single-target reference (cannot walk)"), path[k]));
					return cols;
				}
				cur = next;
			}
		}
		return cols;
	}

	if (path.size() >= 2) {
		std::shared_ptr<const ibBackendQueryable> aliased = SourceForAlias(sources, path[0]);
		if (aliased != nullptr) { cur = aliased; i = 1; }
		else if (SourceIsOpaque(sources, path[0]))
			return cols;   // a field of the table this resolver cannot see into — see the silence below
	}
	if (i == 0) {   // unqualified — start on the source that owns the first segment
		if (const std::shared_ptr<const ibBackendQueryable> q = OwnerOfBareColumn(sources, path[0], e.m_line, e.m_col)) {
			cur = q;   // ambiguous -> Fail, inside
		}
		else {
			// ⭐⭐ A NAME NO VISIBLE SOURCE PLACES, IN A QUERY WITH A SOURCE THIS RESOLVER CANNOT SEE INTO
			// (a nested select a check holds opaque): it may perfectly well be that table's — `SDFGH.Dimension1`
			// over a nested query named SDFGH, a bare field of it, a walk from one — and silence is the only
			// honest answer. Said HERE, once, for every question a check asks: walking on from the first
			// source instead accused THAT table of the name (2026-10-22: "unknown attribute 'NestedQuery1'
			// on source 'Catalog1'", from the rule that a folded column is no group key, which resolves
			// every projection and was not among the callers that knew to skip it).
			for (const ibSourceBinding& binding : sources)
				if (binding.m_q == nullptr)
					return cols;
			if (path.size() >= 2) {
				// ⭐ A QUALIFIED NAME WHOSE QUALIFIER IS NOTHING — `SliceLast.Dimension2` in a query that
				// no longer reads SliceLast. The first segment is neither a source alias nor a column of
				// any source, so this is not a dot-walk that went wrong somewhere in the middle: it is a
				// FIELD LEFT OVER from a table that is gone.
				//
				// Said as itself, and with what to do about it. "unknown attribute 'SliceLast'" named the
				// segment the resolver happened to stop on and left the reader to work out that the thing
				// to delete is the whole field — which is the one thing the message could have said.
				ibString field;
				for (size_t k = 0; k < path.size(); ++k)
					field += (k > 0 ? ibT(".") : ibT("")) + path[k];
				ThrowQueryException(e.m_line, e.m_col, ibString::Format(
					_("'%s' is left over from a table this query does not read: remove the field, or add "
					  "'%s' back to the tables"), field, path[0]));
			}
		}
	}

	// ⚠ THERE MAY BE NO SOURCE TO WALK FROM, and that is a QUERY the author is in the middle of
	// writing — not a state this function may assume away. `cur` starts as the first source, and a
	// select with none (or one whose source did not resolve) leaves it null; the loop below then
	// dereferenced it and the process went down. It is exactly the everyday path: the constructor
	// re-asks the engine after EVERY edit, so adding a table or a link to a query that is not yet
	// whole ran straight through here.
	//
	// An error is the honest answer and the window already knows how to show one — the verdict line
	// under the tabs, in the engine's own words.
	if (cur == nullptr) {
		ThrowQueryException(e.m_line, e.m_col, ibString::Format(_("'%s' belongs to no table of this query"),
			path.empty() ? ibString() : path[0]));
		return {};
	}

	// The segment just walked through, when it held SEVERAL types — see the absent leaf below.
	ibString composite;
	const std::shared_ptr<const ibBackendQueryable> start = cur;
	const size_t first = i;
	bool forked = false;

	for (size_t k = i; k < path.size(); ++k) {
		std::shared_ptr<const ibBackendQueryColumn> col = cur->ResolveColumnByName(path[k]);
		if (col == nullptr) {
			// ⭐⭐ AND THE LINE IS DRAWN BETWEEN A ROW AND A NAME. A composite's types are not
			// obliged to agree: where the row's own type does not carry the field, the path does not
			// reach and the value is NULL — that is a legitimate shape and it is answered by the
			// provider, which joins only the types that HAVE the name. But a name NO type carries is
			// not a row's silence, it is a mistake in the query, and it is refused.
			//
			// Refused NAMING THE FIELD, not a table: one of the types was picked to stand for the
			// walk, so the old message pointed at a table the query never mentioned and read as
			// though that one table were at fault.
			if (!composite.IsEmpty()) {
				ThrowQueryException(e.m_line, e.m_col, ibString::Format(
					_("unknown attribute '%s' - none of the types '%s' may hold has it"),
					path[k], composite));
				return {};
			}

			// The source is named for the same reason as above — and here it is the one that matters
			// most, because a WALK moves from table to table: the name that failed may belong to the
			// third hop, and without saying where it was asked the message points at the query rather
			// than at the step.
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(
				_("unknown attribute '%s' on source '%s'"), path[k], SpokenSourceName(sources, cur)));
			return {};
		}
		composite.clear();
		cols.push_back(col);
		if (k + 1 < path.size()) {
			std::shared_ptr<const ibBackendQueryable> next = cur->GetProvider().ResolveReferenceTarget(cur, col);
			if (next == nullptr) {
				// A COMPOSITE (multi-type) reference at ANY segment: resolve the REPRESENTATIVE chain through
				// the FIRST target (attribute names are the same across types); the provider (BuildPageIR)
				// re-resolves + BRANCHES per type — one JOIN sub-tree per target, COALESCE the leaf. A
				// composite mid-segment forks the path; the provider's recursive walk handles the tree.
				const std::vector<std::shared_ptr<const ibBackendQueryable>> targets = cur->GetProvider().ResolveReferenceTargets(cur, col);
				if (targets.empty()) {
					ThrowQueryException(e.m_line, e.m_col,
						ibString::Format(_("'%s' is not a single-target reference (cannot walk)"), path[k]));
					return {};
				}

				// ⭐⭐ THE REPRESENTATIVE IS ONE THAT CARRIES THE NEXT NAME — not simply the first
				// alternative. A walk through a composite matches BY NAME: `Recorder.Organisation`
				// asks every document type that has an `Organisation`, and the ones that do not
				// answer NULL. That is already what the provider builds (dbTableProvider joins only
				// the targets carrying the next segment and COALESCEs an empty in), so taking the
				// first alternative here was this layer disagreeing with the one below it: the walk
				// was refused, naming a source the query never mentioned ("unknown attribute
				// 'Organisation' on source 'GoodsReceipt'"), for a field the register's other
				// recorders have.
				//
				// A name NO alternative carries still falls through to the ordinary refusal on the
				// next turn of the loop, which is the honest answer — nothing to walk into.
				//
				// And of those, one the WHOLE walk goes through on: in `Batch.Basis.Opened` the first document that
				// has a Basis may allow only kinds with no Opened there, and another allows one that has it.
				next = targets.front();
				bool carries = false;
				std::set<std::pair<size_t, const ibBackendQueryable*>> refused;
				for (const std::shared_ptr<const ibBackendQueryable>& target : targets) {
					if (target == nullptr || target->ResolveColumnByName(path[k + 1]) == nullptr)
						continue;
					const bool whole = WalkGoesThrough(target, path, k + 1, refused);
					if (whole || !carries)
						next = target;
					carries = true;
					if (whole)
						break;
				}

				composite = path[k];   // so a refusal one segment on names the FIELD, not a stand-in
				forked = true;
			}
			cur = next;
		}
	}
	if (forked) {
		std::set<std::pair<size_t, const ibBackendQueryable*>> walked;
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> ends;
		WalkEnds(start, path, first, walked, ends);
		cols.back() = WalkLeaf(cols.back(), ends);
	}
	return cols;
}

// ⭐ THE REFERENCE TYPE OF A TABLE NAMED IN THE TEXT — `x REFS Catalog.Goods`, `CAST(x AS Catalog.Goods)`: resolved
// as a FROM resolves it, and typed by what its provider says a reference to it is (its own empty reference, a word
// this file never says). 0 = no reference points at that table; the caller says so in its own words.
ibClassId ReferenceTypeOfTable(const std::vector<ibString>& path)
{
	ibQuerySource target;
	target.m_name = path;
	const std::shared_ptr<const ibBackendQueryable> q = ResolveSource(target, std::map<ibString, ibValue>());
	return q != nullptr ? q->GetProvider().ResolveReferenceType(q) : 0;
}

// ⭐ WHAT A CAST BRINGS ITS VALUE TO, standing as a value rather than rooting a walk: a primitive with its
// qualifiers (ibQueryCastType — the reading the parser checked), or the reference type of the table it names.
ibTypeDescription CastTargetType(const ibQueryAstExpr& cast)
{
	ibTypeDescription type;
	if (ibQueryCastType(cast, type))
		return type;
	ibString named;
	for (const ibString& segment : cast.m_path)
		named += (named.IsEmpty() ? ibString() : ibString(ibT("."))) + segment;
	if (cast.m_path.size() < 2)
		ThrowQueryException(cast.m_line, cast.m_col, ibString::Format(
			_("CAST takes a primitive type (Number(15, 2), String(50), Date, Boolean) or a table a reference points at (%s); '%s' is neither"),
			ibT("Catalog.Products"), named));
	const ibClassId reference = ReferenceTypeOfTable(cast.m_path);
	if (reference == 0)
		ThrowQueryException(cast.m_line, cast.m_col, ibString::Format(
			_("CAST takes a table a reference can point at; '%s' is not one"), named));
	return ibTypeDescription(reference);
}

// The queryable that owns the FIRST segment of a path — the dot-walk root. Mirrors ResolvePath's
// start: a qualified `alias.col…` starts on the aliased source, an unqualified one on the source
// that owns the first segment. (Used to expand a dot-walk over a multi-source builder.)
std::shared_ptr<const ibBackendQueryable> RootForPath(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e)
{
	// A walk rooted on a CAST starts where the field it narrows does: its own path is the target type's, and asked of
	// the sources it was "ambiguous" whenever a joined one had a field of that name (#734).
	if (e.m_arg && e.m_arg->m_kind == ibQueryAstExprKind::Cast && e.m_arg->m_arg)
		return RootForPath(sources, *e.m_arg->m_arg);
	const std::vector<ibString>& path = e.m_path;
	if (path.size() >= 2) {
		std::shared_ptr<const ibBackendQueryable> aliased = SourceForAlias(sources, path[0]);
		if (aliased != nullptr) return aliased;
	}
	if (const std::shared_ptr<const ibBackendQueryable> q = OwnerOfBareColumn(sources, path[0], e.m_line, e.m_col)) return q;   // ambiguous -> Fail
	return sources.empty() ? nullptr : sources[0].m_q;
}

// The queryable that owns the LAST segment of a path — the dot-walk LEAF's own source. RootForPath
// answers where the walk STARTS; each non-leaf segment is then ONE PROVIDER HOP, the same hop
// ExpandDotWalkJoins makes to build the join, so there is no second way of walking a path here.
// Null when a segment is not a single-target reference — the honest answer, because then there is no
// one table the leaf lives in.
std::shared_ptr<const ibBackendQueryable> OwnerOfPathLeaf(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e,
                                          const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols)
{
	std::shared_ptr<const ibBackendQueryable> cur = RootForPath(sources, e);
	for (size_t i = 0; cur != nullptr && i + 1 < cols.size(); ++i) {
		const std::shared_ptr<const ibBackendQueryable> next = cur->GetProvider().ResolveReferenceTarget(cur, cols[i]);
		cur = next != nullptr ? next : CastTarget(cols[i + 1]);   // …or the type a CAST named
	}
	return cur;
}

// Expand a reference dot-walk path (size > 1) over a MULTI-SOURCE builder. `ibRefJoinChain` builds
// SQL joins for the single-source door; a JOIN has none, so here each NON-leaf segment's
// reference target becomes an explicit LEFT-join leaf, keyed EXACTLY on (segment ref column, target
// self-reference = GetPrimaryKeyColumns().front()) — no `ReferenceColumnTo` ambiguity when a leaf has
// two references to the same target. Joins are deduped by path prefix (`joined`: prefix-key -> target),
// so `c.Owner.Region` and `c.Owner.Code` share ONE Owner join. Returns the leaf column (pathCols.back(),
// owned by the final target) to group / project by — a plain qualified column in the composed snapshot.
std::shared_ptr<const ibBackendQueryColumn> ExpandDotWalkJoins(
	ibDataQueryBuilder& b, const std::vector<ibSourceBinding>& sources, const std::shared_ptr<const ibBackendQueryable>& rootQ,
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& pathCols,
	std::map<ibString, std::shared_ptr<const ibBackendQueryable>>& joined, int& aliasSeq, const ibQueryAstExpr& e)
{
	// A join routes a column to the table that OWNS it. The path was resolved on the tables themselves, and a
	// hop may be read through a twin (below) or stand as the field a CAST reached (CastLeaf) —
	// so each column is taken as the reading's own field of that name. The narrowing has done its work by then: it
	// chose the one table joined.
	auto owned = [](const std::shared_ptr<const ibBackendQueryable>& table, const std::shared_ptr<const ibBackendQueryColumn>& col) {
		if (table == nullptr || col == nullptr || table->ContainColumn(col))
			return col;
		const std::shared_ptr<const ibBackendQueryColumn> own = table->ResolveColumnByName(col->GetName());
		return own != nullptr ? own : col;
	};
	// ⭐⭐ A TABLE THE QUERY ALREADY READS, REACHED AGAIN BY A WALK, IS A SECOND READING OF IT. `Displacing AS L JOIN
	// Accruals AS T` with `L.CalculationType.Description` walks into Accruals — the table T reads — and the walk's
	// `Description` is T's column, one id: the stitch filed both under it, and every row showed the owner's own name
	// as the type it is displaced by (measured 2026-09-17). The same cure as a table joined to itself: the walk joins
	// a twin, and whatever its numbers still meet — a source, an earlier walk's table — it is wrapped again.
	auto taken = [&sources, &joined](const std::shared_ptr<const ibBackendQueryable>& reading) {
		if (SharesColumnNumbers(sources, *reading))
			return true;
		std::vector<ibSourceBinding> walked;
		for (const auto& j : joined)
			walked.push_back({ ibString(), j.second });
		return SharesColumnNumbers(walked, *reading);
	};
	std::shared_ptr<const ibBackendQueryable> curQ = rootQ;
	ibString prefixKey;
	for (size_t i = 0; i + 1 < pathCols.size(); ++i) {
		std::shared_ptr<const ibBackendQueryColumn> refCol = owned(curQ, pathCols[i]);
		std::shared_ptr<const ibBackendQueryable> tgtQ = (curQ != nullptr) ? curQ->GetProvider().ResolveReferenceTarget(curQ, refCol) : nullptr;
		if (tgtQ == nullptr)
			tgtQ = CastTarget(pathCols[i + 1]);   // several types, narrowed to one by a CAST
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> tgtKeys = (tgtQ != nullptr) ? tgtQ->GetPrimaryKeyColumns()
		                                                                           : std::vector<std::shared_ptr<const ibBackendQueryColumn>>{};
		if (tgtQ == nullptr || tgtKeys.empty())
			ThrowQueryException(e.m_line, e.m_col,
				_("a dot-walk segment over a JOIN/UNION must be a single-target catalog/document reference"));
		prefixKey += ibString::Format(ibT("%p|"), (const void*)refCol.get());
		const auto known = joined.find(prefixKey);
		if (known == joined.end()) {
			// A word an engine takes as an identifier: a joined twin qualifies its columns by it in the statement.
			const ibString alias = ibString::Format(ibT("wj%d"), aliasSeq++);
			std::shared_ptr<const ibBackendQueryable> reading = tgtQ;
			while (taken(reading)) {
				reading = std::make_shared<ibAliasQueryable>(reading, alias);
			}
			RequireDistinctColumnNumbers(*reading, alias, e.m_line, e.m_col);
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = reading->GetPrimaryKeyColumns();
			b.Join(reading, refCol, keys.empty() ? tgtKeys.front() : keys.front(), ibQueryJoinKind::Left, alias);   // explicit keys — no ambiguity
			joined[prefixKey] = reading;
			curQ = reading;
		}
		else
			curQ = known->second;
	}
	return owned(curQ, pathCols.back());   // owned by the final target — a plain qualified column in the snapshot
}

// ⭐⭐ THE SAME EXPANSION, REACHABLE FROM WHERE AND ORDER BY.
//
// A dot-walk over several sources is turned into a column by joining the reference chain and taking
// its leaf (ExpandDotWalkJoins, above) — and the SELECT list has always done exactly that. WHERE and
// ORDER BY could not: they resolve a target through ResolveWhereTarget, which is handed a BOOL saying
// whether a dot-walk is realizable and, for a join, told no. So `SELECT Rate.Currency.Description …
// JOIN …` answered, and `ORDER BY Rate.Currency.Description` on the very same query was refused
// (measured 2026-09-06) — one query, two verdicts about one path.
//
// The thing they lacked was not permission but the BUILDER: the expansion adds joins, and a resolver
// that takes only (sources, expression) has nothing to add them to. So it is threaded the way this
// file already threads the other two facts a lowering needs everywhere — a thread-local set for the
// duration, restored on the way out. The joins it adds share the projection's own dedup map, so a
// prefix already walked for the SELECT is not walked again for the sort.
//
// Absent (the default) = no expansion available, and the refusal stands — which is right for every
// road that has no builder in hand (name checking, a nested lowering that only resolves).
struct ibDotWalkExpansion {
	ibDataQueryBuilder*                                            m_builder = nullptr;
	std::map<ibString, std::shared_ptr<const ibBackendQueryable>>* m_joined  = nullptr;
	int*                                                           m_seq     = nullptr;
};
static thread_local const ibDotWalkExpansion* t_dotWalkExpansion = nullptr;

struct ibDotWalkExpansionScope {
	explicit ibDotWalkExpansionScope(const ibDotWalkExpansion* now)
		: m_prev(t_dotWalkExpansion) { t_dotWalkExpansion = now; }
	~ibDotWalkExpansionScope() { t_dotWalkExpansion = m_prev; }
	const ibDotWalkExpansion* m_prev;
};

// ⭐⭐ WHERE AN AGGREGATE INSIDE AN EXPRESSION IS REGISTERED — so `ISNULL(MIN(x), &Till)` is one
// expression and not a shape the builder needs a second grammar for.
//
// The fold itself is declared exactly as it would be standing alone (`b.Aggregate(...)`), under a
// name of its own; what replaces it in the tree is a reference to that name (OutputRef), read after
// the fold has run. So NOTHING about aggregation changes — not the item, not the slot, not either
// road's way of publishing the figure — and the expression around it is evaluated over the group row.
//
// Armed around ONE call to the expression builder, so a nested lowering cannot inherit it and file
// its aggregates against somebody else's query. Null everywhere else, which is what keeps the
// ordinary refusal ("an expression over an aggregate's result") standing where there is nothing to
// register against.
// ⭐ …OR WHERE IT ALREADY WAS. A TOTALS figure made of figures (`SUM(Accrued) - SUM(Deducted) AS ToPay`) declares
// each call itself, on the road a single figure takes — names, areas, a second fold over one column — and hands
// the calls over here with the names they were declared under; the expression then only reads them.
struct ibAggregateSink {
	ibDataQueryBuilder*                               m_builder  = nullptr;
	int*                                              m_seq      = nullptr;
	const std::map<const ibQueryAstExpr*, ibString>* m_declared = nullptr;
};
static thread_local const ibAggregateSink* t_aggregateSink = nullptr;

struct ibAggregateSinkScope {
	explicit ibAggregateSinkScope(const ibAggregateSink* now)
		: m_prev(t_aggregateSink) { t_aggregateSink = now; }
	~ibAggregateSinkScope() { t_aggregateSink = m_prev; }
	const ibAggregateSink* m_prev;
};

// ⭐ A WALK HANDED TO A QUESTION PUT TO THE VALUE — `PRESENTATION(Ref.Counterparty)`, `VALUETYPE(Recorder.Base)`.
// An expression takes plain columns, and a walk is not one: it has to be JOINED and read back under a name. But
// these questions are answered over the finished row, so their input only has to arrive in it — the way any walk
// in the selection arrives. The builder of the question records the walk here and leaves the LEAF in the tree;
// the projection brings the walk into the row as the selection would (PopulateBuilder), and the question reads it
// there. Armed around that one build, like the aggregate sink above.
struct ibValueAskWalk {
	std::shared_ptr<const ibBackendQueryColumn>              m_leaf;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;
	const ibQueryAstExpr*                                    m_written = nullptr;   // the walk as written — where it starts
};
static thread_local std::vector<ibValueAskWalk>* t_valueAskWalks = nullptr;

struct ibValueAskWalksScope {
	explicit ibValueAskWalksScope(std::vector<ibValueAskWalk>* now)
		: m_prev(t_valueAskWalks) { t_valueAskWalks = now; }
	~ibValueAskWalksScope() { t_valueAskWalks = m_prev; }
	std::vector<ibValueAskWalk>* m_prev;
};

// ⭐⭐ THE ONE DOOR TO THE EXPANSION — for the SELECT list as much as for WHERE and ORDER BY.
//
// The projection used to call ExpandDotWalkJoins itself while the other clauses reached it sideways,
// through the scope above. One mechanism with two ways in is a mechanism that will be taught twice:
// the day the expansion learns something (a hierarchy hop, a cast in the middle of a path), whoever
// teaches it will find one caller and miss the other. So every clause asks HERE, and the scope stops
// being a second route — it becomes how this door gets hold of the builder.
//
// Null when there is nothing to expand with, which the caller reads as "refuse" in its own words.
std::shared_ptr<const ibBackendQueryColumn> ExpandDotWalkHere(const std::vector<ibSourceBinding>& sources,
                                              const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols,
                                              const ibQueryAstExpr& e)
{
	const ibDotWalkExpansion* const x = t_dotWalkExpansion;
	if (x == nullptr || x->m_builder == nullptr || x->m_joined == nullptr || x->m_seq == nullptr)
		return nullptr;
	return ExpandDotWalkJoins(*x->m_builder, sources, RootForPath(sources, e), cols, *x->m_joined, *x->m_seq, e);
}

// Map the L4 AST join kind to the L3 join kind.
ibQueryJoinKind MapJoinKind(ibQueryJoinKindAst k)
{
	switch (k) {
		case ibQueryJoinKindAst::Left:  return ibQueryJoinKind::Left;
		case ibQueryJoinKindAst::Right: return ibQueryJoinKind::Right;
		case ibQueryJoinKindAst::Full:  return ibQueryJoinKind::Full;
		default:                        return ibQueryJoinKind::Inner;
	}
}

// Declare a NAMED ref-join: `JOIN root.refA[.refB…] AS alias` auto-joins the reference chain off `root` and
// binds the FINAL target to `alias` in `sources`, so a later `alias.field` resolves as a clean qualified
// column. Every segment is a single-target reference; intermediate targets get synthetic aliases, the last
// gets the user's alias. Reuses ExpandDotWalkJoins' key derivation (segment ref col, target self-reference).
void ExpandRefJoinAlias(ibDataQueryBuilder& b, std::vector<ibSourceBinding>& sources,
	const std::shared_ptr<const ibBackendQueryable>& rootQ, const std::vector<ibString>& segs,
	const ibString& finalAlias, ibQueryJoinKind kind, int& aliasSeq)
{
	std::shared_ptr<const ibBackendQueryable> curQ = rootQ;
	for (size_t i = 0; i < segs.size(); ++i) {
		std::shared_ptr<const ibBackendQueryColumn> refCol = (curQ != nullptr) ? curQ->ResolveColumnByName(segs[i]) : nullptr;
		std::shared_ptr<const ibBackendQueryable>   tgtQ   = (curQ != nullptr && refCol != nullptr) ? curQ->GetProvider().ResolveReferenceTarget(curQ, refCol) : nullptr;
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> tgtKeys = (tgtQ != nullptr) ? tgtQ->GetPrimaryKeyColumns()
		                                                                           : std::vector<std::shared_ptr<const ibBackendQueryColumn>>{};
		if (refCol == nullptr || tgtQ == nullptr || tgtKeys.empty())
			ThrowQueryException(0, 0, ibString::Format(_("'%s' is not a single-target reference for a named ref-join (AS)"), segs[i]));
		const bool last = (i + 1 == segs.size());
		const ibString alias = last ? finalAlias : ibString::Format(ibT("_rj%d"), aliasSeq++);
		RequireDistinctColumnNumbers(*tgtQ, alias, 0, 0);
		b.Join(tgtQ, refCol, tgtKeys.front(), last ? kind : ibQueryJoinKind::Left, alias);
		sources.push_back({ alias, tgtQ });
		curQ = tgtQ;
	}
}

// Map the L4 AST comparison op to the L3 join op (the join node carries the L3 enum so L3 stays L4-agnostic).
ibJoinCompareOp MapJoinOp(ibQueryCompareOp op)
{
	switch (op) {
		case ibQueryCompareOp::Ne: return ibJoinCompareOp::Ne;
		case ibQueryCompareOp::Lt: return ibJoinCompareOp::Lt;
		case ibQueryCompareOp::Le: return ibJoinCompareOp::Le;
		case ibQueryCompareOp::Gt: return ibJoinCompareOp::Gt;
		case ibQueryCompareOp::Ge: return ibJoinCompareOp::Ge;
		default:                   return ibJoinCompareOp::Eq;
	}
}

const ibValue* FindParam(const std::map<ibString, ibValue>& params, const ibString& name)
{
	for (const auto& kv : params)
		if (kv.first.CmpNoCase(name) == 0) return &kv.second;
	return nullptr;
}

// ⭐ DESCRIBING IS NOT RUNNING. A parameter has no value until the code that runs the query sets one,
// and the doors that only DESCRIBE a query — do its names resolve (CheckNames), what does it return
// (DescribeOutput), which projections are left free (UngroupedProjections) — are asked while it is
// still being WRITTEN. So every parameter the text names and the caller did not set is answered EMPTY:
// the answer the report's own describing door already gives (ibValueDataComposition::ParameterValues)
// — empty is an answer, and the shape of the result never depends on it.
//
// 🛑 It was left to each caller, and each forgot in its own way: the query constructor and the dynamic
// list passed no values at all. A virtual table whose source consumes its own condition
// (`Stock.Balance(&At, Warehouse = &Warehouse)`) evaluated `&Warehouse` while being described, and the
// constructor would not open such a query — "parameter '&Warehouse' is not set" (2026-09-28). The value
// slots had been excused where they are read; the consumed condition, one branch over, had not.
//
// The names are the lexer's (ParamNames), the one reading of which words are parameters; the text is
// the renderer's, the one walk that reaches every part of a query.
std::map<ibString, ibValue> WithEveryParameter(const ibString& text, const std::map<ibString, ibValue>& params)
{
	std::map<ibString, ibValue> every = params;
	for (const ibString& name : ibQueryLexer::ParamNames(text))
		if (FindParam(every, name) == nullptr)
			every.emplace(name, ibValue());
	return every;
}

// ⭐ …AND ONE THAT STANDS AS A CONDITION BY ITSELF — `&Any OR Warehouse = &Warehouse` — is a switch, and while nobody has set it the
// other side is the whole condition: False beside an OR, True beside an AND or alone. Empty, it was refused as "not set" in a
// text that is only being written (module_write, the constructor), where nobody could have set it (2026-12-31).
void SetSwitches(const ibQuerySelect& select, const std::map<ibString, ibValue>& given, std::map<ibString, ibValue>& every)
{
	const std::function<void(const ibQueryAstExprPtr&, bool)> look = [&](const ibQueryAstExprPtr& e, bool neutral) {
		if (!e)
			return;
		if (e->m_kind == ibQueryAstExprKind::Logical) {
			look(e->m_lhs, !e->m_isOr);
			look(e->m_rhs, !e->m_isOr);
		}
		else if (e->m_kind == ibQueryAstExprKind::Not)
			look(e->m_lhs, !neutral);
		else if (e->m_kind == ibQueryAstExprKind::Param && FindParam(given, e->m_paramName) == nullptr)
			for (auto& [name, value] : every)
				if (name.IsSameAs(e->m_paramName, false))
					value = ibValue(neutral);
	};
	ibQueryForEachSelect(select, [&look](const ibQuerySelect& s) {
		look(s.m_where, true);
		look(s.m_having, true);
		const auto ofTable = [&look](const ibQuerySource& source) {
			for (const ibQueryAstExprPtr& arg : source.m_args)
				if (arg && arg->m_kind != ibQueryAstExprKind::Param)   // a parameter alone in a table's brackets is its moment, its period
					look(arg, true);
		};
		ofTable(s.m_from);
		for (const ibQueryAstJoin& join : s.m_joins) {
			look(join.m_on, true);
			ofTable(join.m_source);
		}
	});
}

// ⭐ …AND A PARAMETER THE SELECT READS AS A TABLE — `FROM &Goods` — IS ANSWERED BY AN EMPTY TABLE OF THE FIELDS READ OF IT.
// Which columns the table has is known when it is handed in; which of them the query reads, its text says already, and that
// is all there is to describe. A field may hold anything until the query says what: `CAST(T.Quantity AS Number(15, 2))`.
// A table handed in answers for itself. Without this a report over a table its parameter's function makes was refused
// before the function was ever called (Max, 2026-12-29).
//
// In a join a bare name is the table's where no source beside it has such a field — OwnerOfBareColumn's rule, read the
// other way round: the table is the one source here that cannot be asked.
std::map<ibString, ibValue> WithEveryParameter(const ibQuerySelect& select, const std::map<ibString, ibValue>& params)
{
	std::map<ibString, ibValue> every = WithEveryParameter(ibRenderQuery(select), params);
	SetSwitches(select, params, every);
	std::map<ibString, std::vector<ibString>, ibNoCaseLess> tables;   // by the parameter, every reading of it together

	ibQueryForEachSelect(select, [&every, &tables](const ibQuerySelect& reader) {
		const auto read = [&](const ibQuerySource& source) {
			const ibValue* const given = source.m_parameter ? FindParam(every, source.m_name.front()) : nullptr;
			if (given == nullptr || !ibTempTableQueryable(*given).GetQueryColumns().empty())
				return;
			const ibString alias = ibQuerySourceName(source);
			const ibQueryReadColumns named = ReadColumnsOf(&reader, alias);
			if (named.m_all)
				return;   // `SELECT *` names no field: refused where the source is resolved
			ibQueryReadColumns qualified;
			qualified.m_all = false;
			CollectReadNamesOfSelect(reader, alias, /*qualifiedOnly*/ true, qualified);
			const auto sourceAt = [&reader](size_t at) -> const ibQuerySource& { return at == 0 ? reader.m_from : reader.m_joins[at - 1].m_source; };
			std::vector<ibSourceBinding> beside;
			if (!reader.m_joins.empty())
				BuildCheckSources(reader, every, beside, /*reportMissing*/ false, /*tolerateOpaque*/ true);
			std::vector<std::vector<ibQueryOutputColumn>> nested(beside.size());   // what a nested query gives, by its place
			for (size_t at = 0; at < beside.size(); ++at)
				if (sourceAt(at).m_subquery) {
					try { ibQueryLowering::DescribeOutput(*sourceAt(at).m_subquery, every, nested[at]); }
					catch (const ibCoreException&) { nested[at].clear(); }   // unsound: refused where it is read, on its own terms
				}

			std::vector<ibString>& fields = tables[source.m_name.front()];
			const auto has = [](const std::vector<ibString>& names, const ibString& name) {
				return std::any_of(names.begin(), names.end(), [&name](const ibString& other) { return other.IsSameAs(name, false); });
			};
			// …a nested query has the outputs it is described by, a table its columns, and the other's own name is no field.
			const auto hasField = [&beside, &nested](size_t at, const ibString& name) {
				return beside[at].m_alias.IsSameAs(name, false)
					|| std::any_of(nested[at].begin(), nested[at].end(),
						[&name](const ibQueryOutputColumn& output) { return output.m_name.IsSameAs(name, false); })
					|| (beside[at].m_q != nullptr && beside[at].m_q->ResolveColumnByName(name) != nullptr);
			};
			for (const ibString& name : named.m_names) {
				bool another = false;
				for (size_t at = 0; at < beside.size() && !another && !has(qualified.m_names, name); ++at)
					another = hasField(at, name);
				if (!another && !has(fields, name))
					fields.push_back(name);
			}
		};
		read(reader.m_from);
		for (const ibQueryAstJoin& join : reader.m_joins)
			read(join.m_source);
	});

	for (auto& [name, value] : every) {
		const auto fields = tables.find(name);
		if (fields == tables.end())
			continue;
		ibQueryRamTable table;
		for (const ibString& field : fields->second)
			table.AddColumn(static_cast<ibQueryId>(table.Columns().size() + 1), field, ibTypeDescription());
		value = std::move(table).ToValueTable();
	}
	return every;
}

bool IsConstantSide(const ibQueryAstExpr& e);   // defined below
ibQueryColumnExprPtr BuildScalarCallFromAst(const std::vector<ibSourceBinding>& sources,
                                            const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params);   // defined below

ibValue EvalValue(const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	RefuseIfQueryStackLow(e.m_line, e.m_col);
	if (e.m_kind == ibQueryAstExprKind::Literal) return ibValue(e.m_literal);
	if (e.m_kind == ibQueryAstExprKind::Param) {
		const ibValue* v = FindParam(params, e.m_paramName);
		if (v == nullptr) {
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(_("parameter '&%s' is not set"), e.m_paramName));
			return ibValue();
		}
		return *v;
	}
	// ⭐ `-1` IS A LITERAL spelled as arithmetic: the parser writes a leading minus as `0 - x` (ParsePrimary), so
	// `WHERE Quantity > -1` reached here as arithmetic and was refused as "expected a literal or a parameter"
	// (2026-12-04, the query engine checked live). Arithmetic over constants is a constant, settled here with the
	// others: numbers by their arithmetic, `+` of two strings by concatenation, as the computed road reads them
	// (BuildColumnExprFromAst). A side still empty is a parameter nobody set while the query is only described
	// (WithEveryParameter), and empty is the answer then too.
	//
	// ⚠ EMPTY BY ITS KIND, not by IsEmpty, which a zero also answers: `0 - 1` was "a side still empty", and
	// `Quantity > -1` passed no row (2026-12-04, live).
	if (e.m_kind == ibQueryAstExprKind::Arith && e.m_lhs && e.m_rhs) {
		const ibValue lhs = EvalValue(*e.m_lhs, params);
		const ibValue rhs = EvalValue(*e.m_rhs, params);
		if (lhs.GetType() == ibValueTypes::TYPE_EMPTY || rhs.GetType() == ibValueTypes::TYPE_EMPTY)
			return ibValue();
		if (e.m_arith == ibQueryArithOp::Add
		    && lhs.GetType() == ibValueTypes::TYPE_STRING && rhs.GetType() == ibValueTypes::TYPE_STRING)
			return ibValue(lhs.GetString() + rhs.GetString());
		if (lhs.GetType() != ibValueTypes::TYPE_NUMBER || rhs.GetType() != ibValueTypes::TYPE_NUMBER)
			ThrowQueryException(e.m_line, e.m_col, _("arithmetic over constants takes numbers, or two strings to join with '+'"));
		const ibNumber a = lhs.GetNumber(), b = rhs.GetNumber();
		if ((e.m_arith == ibQueryArithOp::Div || e.m_arith == ibQueryArithOp::Mod) && b.IsZero())
			ThrowQueryException(e.m_line, e.m_col, _("division by zero"));
		switch (e.m_arith) {
		case ibQueryArithOp::Add: return ibValue(a + b);
		case ibQueryArithOp::Sub: return ibValue(a - b);
		case ibQueryArithOp::Mul: return ibValue(a * b);
		case ibQueryArithOp::Div: return ibValue(a / b);
		case ibQueryArithOp::Mod: return ibValue(a % b);
		}
	}
	// ⭐ `DATETIME(2026, 1, 1)` IS A LITERAL that happens to be spelled as a call — every argument is a
	// constant by construction, so it is settled here with the other constants rather than travelling
	// as an expression the server would rebuild per row. Reached by a comparison value, a virtual
	// table's argument and a projected constant alike, because all three ask this one function.
	if (e.m_kind == ibQueryAstExprKind::ScalarCall && e.m_scalar == ibQueryScalarFn::DateTime) {
		int parts[6] = { 0, 1, 1, 0, 0, 0 };
		for (size_t i = 0; i < e.m_args.size() && i < 6; ++i) {
			const ibValue v = e.m_args[i] ? EvalValue(*e.m_args[i], params) : ibValue();
			parts[i] = static_cast<int>(v.GetNumber().ToInt());
		}
		return DateTimeOfParts(parts, e);
	}
	// ⭐⭐ `TYPE(Number)` IS A CONSTANT TOO — a TYPE is an ordinary value here (ibValueType, registered
	// as `Type`), so the word denotes one exactly as `DATETIME(…)` denotes a date, and it is settled
	// with the other constants rather than being a shape only the type test knows about.
	//
	// This is what makes the two spellings one: a script may hand a type in through a parameter, and a
	// query may write it out — both arrive here as a value carrying a clsid, and whoever compares them
	// asks that value, not the syntax it came from. A REFERENCE type keeps its own road (the metaobject
	// is resolved by name, so `TYPE(Catalog.Goods)` is folded into REFS before reaching this function);
	// what lands here is a type NAMED IN ONE WORD — a primitive.
	if (e.m_kind == ibQueryAstExprKind::ScalarCall && e.m_scalar == ibQueryScalarFn::Type) {
		ibString named;
		if (!e.m_args.empty() && e.m_args.front()->m_kind == ibQueryAstExprKind::Column)
			for (const ibString& segment : e.m_args.front()->m_path)
				named += (named.IsEmpty() ? ibString() : ibString(ibT("."))) + segment;
		if (named.IsEmpty())
			ThrowQueryException(e.m_line, e.m_col, _("TYPE takes a type name"));
		// Made through the door in typeDescription.h — this tier names no runtime value class.
		const ibValue type = ibTypeValueByName(named);
		if (type.IsEmpty())
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(_("TYPE: '%s' is not a type"), named));
		return type;
	}
	// ⭐ A CALL OVER CONSTANTS IS A CONSTANT — `DATEADD(&ReportDate, Month, -3)`, `BEGINOFPERIOD(&At, Month)`, `YEAR(&At)`: the
	// comparison value a report sets its ages by (stock that came in three to six months before the report date) is
	// known before a row is read. It was refused as "expected a literal or a parameter as the comparison value" (#964).
	// Built as a call over fields is and worked out by the evaluator the rows in memory are computed with, so the two
	// cannot come to differ. An operand still empty is a parameter nobody set while the query is only described, and
	// empty is the answer then too.
	if (e.m_kind == ibQueryAstExprKind::ScalarCall && IsConstantSide(e)) {
		const ibQueryColumnExprPtr call = BuildScalarCallFromAst({}, e, params);   // its words checked, whatever is set
		bool described = false;
		ibQueryForEachOperand(e, [&](const ibQueryAstExprPtr& operand) {
			described = described || (operand != nullptr && EvalValue(*operand, params).GetType() == ibValueTypes::TYPE_EMPTY);
		});
		return described ? ibValue() : EvalOverNoRow(call);
	}
	if (e.m_kind == ibQueryAstExprKind::Value) {
		// value(<Kind>.<Name>.<Member>) — a literal reference constant. Resolve the metaobject through the SAME
		// factory a FROM source uses, then read the member's value straight off the queryable's metaobject (Max:
		// "you just get the runtime value off the queryable by name"). The metaobject try-resolves (bool + out); the
		// engine raises the exception HERE so it carries the query source span (Max).
		// ⭐ TWO SEGMENTS NAME A MEMBER OF A SYSTEM ENUMERATION — `VALUE(AccumulationRecordType.Receipt)`,
		// the way a script writes `AccumulationRecordType.Receipt`: the enumeration is made by its type
		// name and asked for the member by name, so a query and a module read the same value. It was
		// refused as "needs <Kind>.<Name>.<Member>", and a balance could not be taken from a register's
		// movements, whose sign is their record type (a receivables report, 2026-09-11).
		if (e.m_path.size() == 2) {
			// 🛑 "WAS IT MADE" IS ASKED OF THE CALL, NOT OF THE VALUE. An enumeration made by its type name
			// holds no member yet — and an enumeration with no member answers IsEmpty() true, which is its
			// honest reading of itself. Asked "is it empty?" to mean "did the name resolve?", every system
			// enumeration read as unknown and `VALUE(AccumulationRecordType.Receipt)` was refused for both
			// of its members (measured 2026-09-15: the object came back, type VALUE, IsEmpty 1).
			ibValue enumeration;
			bool made = false;
			try { enumeration = ibValue::CreateObject(e.m_path[0]); made = true; }
			catch (...) { enumeration = ibValue(); }
			const long member = made ? enumeration.FindProp(e.m_path[1]) : ibNOT_FOUND;
			ibValue out;
			if (member == ibNOT_FOUND || !enumeration.GetPropVal(member, out))
				ThrowQueryException(e.m_line, e.m_col, ibString::Format(
					_("value(%s.%s): '%s' is not a member of a system enumeration '%s'"),
					e.m_path[0], e.m_path[1], e.m_path[1], e.m_path[0]));
			return out;
		}
		if (e.m_path.size() < 3)
			ThrowQueryException(e.m_line, e.m_col, _("value(...) needs <Kind>.<Name>.<Member>, or <Enumeration>.<Member> for a system one"));
		const ibString& ns     = e.m_path.front();
		const ibString& member = e.m_path.back();
		ibString name = e.m_path[1];
		for (size_t i = 2; i + 1 < e.m_path.size(); ++i) name += ibT(".") + e.m_path[i];

		ibQueryableFactory* factory = ibSourceMetaDataScope::GetFactory();
		if (factory == nullptr)
			ThrowQueryException(e.m_line, e.m_col, _("the query engine is not available (no application data)"));
		ibQueryableSourceDescriptor* const descriptor = factory->FindDescriptor(ns, name);
		const std::shared_ptr<const ibBackendQueryable> q = descriptor != nullptr ? descriptor->CreateQueryable(nullptr, 0) : nullptr;
		if (q == nullptr)
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(_("value(): metaobject '%s.%s' not found"), ns, name));
		ibValue out;
		if (!q->GetProvider().ResolveQueryConstant(q, member, out))
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(_("value(): '%s.%s' has no '%s' (an empty reference or a predefined item)"), ns, name, member));
		return out;
	}
	ThrowQueryException(e.m_line, e.m_col, _("expected a literal or a parameter as the comparison value"));
	return ibValue();
}

std::vector<ibValue> EvalHierarchyValues(const std::vector<ibQueryAstExprPtr>& operands, const std::map<ibString, ibValue>& params)
{
	std::vector<ibValue> named;
	for (const ibQueryAstExprPtr& operand : operands) {
		const std::vector<ibValue> values = ibQueryHierarchyNamedValues(EvalValue(*operand, params));
		named.insert(named.end(), values.begin(), values.end());
	}
	return named;
}

// The language's word -> the tier's concept. Twin of AggFn, with the three ranking calls the folds
// do not have; the SQL spelling of either is the provider's business.
ibQueryWindowFn WindowFnOf(ibQueryKeyword kw)
{
	switch (kw) {
	case ibQueryKeyword::Sum:       return ibQueryWindowFn::Sum;
	case ibQueryKeyword::Count:     return ibQueryWindowFn::Count;
	case ibQueryKeyword::Min:       return ibQueryWindowFn::Min;
	case ibQueryKeyword::Max:       return ibQueryWindowFn::Max;
	case ibQueryKeyword::Avg:       return ibQueryWindowFn::Avg;
	case ibQueryKeyword::RecordAutoNumber: return ibQueryWindowFn::RowNumber;
	case ibQueryKeyword::Rank:      return ibQueryWindowFn::Rank;
	default:                        return ibQueryWindowFn::Count;
	}
}

ibAggregateFn AggFn(ibQueryKeyword kw)
{
	switch (kw) {
	case ibQueryKeyword::Sum:   return ibAggregateFn::Sum;
	case ibQueryKeyword::Count: return ibAggregateFn::Count;
	case ibQueryKeyword::Min:   return ibAggregateFn::Min;
	case ibQueryKeyword::Max:   return ibAggregateFn::Max;
	case ibQueryKeyword::Avg:   return ibAggregateFn::Avg;
	default:                    return ibAggregateFn::Count;
	}
}

// Forward decls used by IN (subquery): build a sub-SELECT into a queryable.
//
// ⭐ SHARED, NOT UNIQUE. A wrapper owns the columns it publishes, and the things that read those
// columns — the builder, the result it stamps, the output schema — outlive this list. So ownership
// is SHARED from the start: `owner` keeps the run's wrappers together while the lowering runs, each
// consumer takes a share of the ones it names, and a wrapper dies when the last of them lets go.
// The sources built FOR one execution — a nested subquery wrapper, a named query declared as a CTE.
// Held as the BASE type: the run keeps them alive by holding the source, not by knowing which class it
// is; the columns they mint are held by whoever names them.
using ibSubqueryOwner = std::vector<std::shared_ptr<const ibBackendQueryable>>;
// ⭐ WHO READS THE WRAPPED SELECT, and so whether it may be handed an output it did not write. A source read BY NAME —
// `FROM (SELECT …) AS s`, a named result — takes the outputs it names and lets the rest go along: the seniors of a
// moment a select left out go with it there (WithBalanceFieldsCarried). A reader BY PLACE — a UNION's branch, `IN
// (SELECT …)` — counts every output and lines them up: one it did not write moved the columns after it, and a union of
// two turnovers by recorder answered Null in every resource of its second branch, or was refused as one more column
// than the first (#871).
enum class ibSubqueryReader { ByName, ByPlace };
std::shared_ptr<ibSubqueryQueryable> WrapSelectAsQueryable(const ibQuerySelect& sel,
                                                const std::map<ibString, ibValue>& params, ibSubqueryOwner& owner,
                                                ibSubqueryReader reader);

// --- WHERE-leaf condition builders. `path` (size > 1) = a reference dot-walk; the provider joins it
// and qualifies the LEAF (== path.back()) by the join alias. A plain column passes path = {col}. ------
ibQueryCondition CondEq(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, const ibValue& v, bool notEqual = false)
{
	ibQueryCondition c;
	c.m_col   = path.back();
	c.m_value = v;
	c.m_op    = notEqual ? ibQueryFilterOp::NotEqual : ibQueryFilterOp::Equal;
	if (path.size() > 1) c.m_path = path;
	return c;
}
ibQueryCondition CondOp(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, ibQueryFilterOp op, const ibValue& v)
{
	ibQueryCondition c;
	c.m_col = path.back(); c.m_value = v; c.m_op = op;
	if (path.size() > 1) c.m_path = path;
	return c;
}

// 🛑 THE OR OF AN IN'S BRANCHES, FOLDED AS A BALANCED TREE, NOT AS A CHAIN. `acc = Or(acc, eq)` builds a tree as DEEP
// as the list is long, and everything downstream walks a predicate recursively — the lowering, the renderer, the RAM
// evaluator, the destructor. A list of some 155 references ran a checked build out of stack: `WHERE Ref IN (&Items)`
// with an array of 300 took the client down with 0xc0000005 and no dump (measured 2026-09-19, reproducible on an
// empty catalog). Halving keeps the depth at log2(N), so a list of a thousand is ten levels. OR is associative: the
// rows selected are the same. Null for no branch at all.
ibQueryPredicatePtr BalancedOr(std::vector<ibQueryPredicatePtr> level)
{
	while (level.size() > 1) {
		std::vector<ibQueryPredicatePtr> next;
		next.reserve((level.size() + 1) / 2);
		for (size_t i = 0; i < level.size(); i += 2)
			next.push_back(i + 1 < level.size()
				? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, level[i], level[i + 1])
				: level[i]);
		level.swap(next);
	}
	return level.empty() ? nullptr : level.front();
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ResolveWhereTarget(const std::vector<ibSourceBinding>& sources,
                                                            const ibQueryAstExpr& e, bool allowDotWalk);   // defined below
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ResolveFieldOperand(const std::vector<ibSourceBinding>& sources,
                                                             const ibQueryAstExpr& e, bool allowDotWalk);  // defined below

ibQueryColumnExprPtr BuildColumnExprFromAst(const std::vector<ibSourceBinding>& sources,
                                            const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params);   // defined below
ibQueryColumnExprPtr BuildWindowExprFromAst(const std::vector<ibSourceBinding>& sources,
                                            const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params);   // defined below
static ibTypeDescription TypeOfExpr(const std::vector<ibSourceBinding>& sources,
                                    const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params);   // defined below

// Is this AST expression a COMPUTED WHERE / aggregate-input lhs (arithmetic or CASE)?
// A CONDITION — what a WHERE is made of. Standing where a VALUE is asked for (`Qty > 100 AS Big`, a CASE
// branch, one side of `(x REFS T) = TRUE`), it answers with a Boolean per row, and BuildColumnExprFromAst
// makes it a value the engines can compute.
bool IsConditionAst(const ibQueryAstExpr& e)
{
	switch (e.m_kind) {
	case ibQueryAstExprKind::Compare:
	case ibQueryAstExprKind::Logical:
	case ibQueryAstExprKind::Not:
	case ibQueryAstExprKind::Like:
	case ibQueryAstExprKind::In:
	case ibQueryAstExprKind::Between:
	case ibQueryAstExprKind::IsNull:
	case ibQueryAstExprKind::Refs:
		return true;
	default:
		return false;
	}
}

bool IsComputedExprAst(const ibQueryAstExpr& e)
{
	// A SCALAR CALL COUNTS — `YEAR(Date)`, `DATEDIFF(a, b, Day)`, `SUBSTRING(s, 1, 3)` are computed
	// per row exactly as arithmetic and CASE are, so every place that asks "is this computed" (a
	// WHERE lhs, an aggregate's input, a sort key) gets the same answer about all three.
	//
	// ⭐ …AND SO DOES A CONDITION ASKED FOR ITS VALUE. The language reads `SELECT Qty > 100 AS Big`,
	// `THEN (Qty > 100)` and `WHERE (x REFS T) = TRUE`, and every one of them was refused at the run —
	// "unsupported projection expression", "unsupported expression in a computed column", "expected a
	// column" — three places each missing the same answer (2026-09-28). Given here, it is given to all.
	// A CAST STANDING AS A VALUE is one too — `CAST(Qty AS Number(15, 2))`; one rooting a walk is a Column.
	return e.m_kind == ibQueryAstExprKind::Arith || e.m_kind == ibQueryAstExprKind::Case
	    || e.m_kind == ibQueryAstExprKind::ScalarCall || e.m_kind == ibQueryAstExprKind::Cast || IsConditionAst(e);
}

// Gate for a computed (arithmetic / CASE) condition lhs / aggregate input / sort: the statement lowers it — the
// base's, or that of a base in memory a COMPUTED source (register slice / subquery) is copied into (SELECT / WHERE /
// SUM alike). Over a JOIN it is not computed here at all: the statement reads its rows one level
// down and computes it over them, one source (queryRewrite.cpp, rule 3). What still arrives is a statement that
// rule leaves as written — `SELECT *`.
void GateComputedExpr(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e)
{
	if (sources.size() > 1)
		ThrowQueryException(e.m_line, e.m_col, _("an arithmetic / CASE expression over a JOIN is computed over the rows "
		                                         "the join makes, and SELECT * keeps them where they are: name the fields"));
}

// Does this side of a comparison read a field of the row — anywhere inside it, not only as itself?
bool NamesAField(const ibQueryAstExpr& e)
{
	RefuseIfQueryStackLow(e.m_line, e.m_col);
	if (e.m_kind == ibQueryAstExprKind::Column)
		return true;
	bool found = false;
	ibQueryForEachOperand(e, [&found](const ibQueryAstExprPtr& child) {
		if (!found && child && NamesAField(*child)) found = true;
	});
	return found;
}

// ⭐⭐ AN ORDERED COMPARISON IS MADE IN THE ORDER A SORT BY ITS FIELD TAKES. Compared by the key alone, a table walked by portions —
// `SELECT FIRST 100 … WHERE Ref > &Last ORDER BY Ref` — passed over most of its rows with nothing said: 35 sales of 202, 8
// items of 21 (2026-12-31). Where the order lies the field's provider says; what it holds of the value given, the order's own
// column (AdjustValue). A value that has no place in it — an empty reference, an object that is gone — is compared as it is.
void CompareAsSorted(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& field, bool allowDotWalk,
	std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols, ibValue& value)
{
	if (field.m_path.empty())
		return;   // no field of a source
	const std::shared_ptr<const ibBackendQueryable> owner = cols.empty() ? nullptr : OwnerOfPathLeaf(sources, field, cols);
	if (owner == nullptr)
		return;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> order = owner->GetProvider().ResolveReferenceOrderPath(owner, cols.back());
	if (order.empty() || (order.size() > 1 && !allowDotWalk))
		return;
	const ibValue placed = owner->GetProvider().ResolveReferenceSortColumn(owner, cols.back())->AdjustValue(value);
	if (placed.GetClassType() == value.GetClassType())
		return;
	value = placed;
	cols.pop_back();
	cols.insert(cols.end(), order.begin(), order.end());
}

// ⭐ A COMPARISON OVER COMPUTED SIDES — built here once for both WHERE roads, the flat AND list and
// the predicate tree. The left side is an expression when it computes (`Qty * Price > 100`), and BOTH
// sides are when the right one reads a field: `WHERE ActionPeriod < RegistrationPeriod` compares two
// values of one row, as ordinary a sentence as a comparison gets. Both roads took COLUMN <op> VALUE,
// so it was refused with "expected a literal or a parameter as the comparison value" (the payroll
// demo, 2026-09-10: counting the corrections — the movements whose month is earlier than the month
// they were registered in).
bool ComparesComputed(const ibQueryAstExpr& e)
{
	return IsComputedExprAst(*e.m_lhs) || NamesAField(*e.m_rhs);
}

// ⭐ A CONDITION THAT READS NO FIELD IS DECIDED HERE, ONCE. `&Employee = VALUE(Catalog.Employees.EmptyRef)`
// compares two things known before a single row is read, and that is how a report makes a parameter
// optional: `WHERE (&Employee = VALUE(Catalog.Employees.EmptyRef) OR A.Employee = &Employee)` — nobody
// chosen means everybody. Both WHERE roads took the left side for a column and refused it ("expected a
// column here"), although the parameter verb's own description offers this very form for switching a
// branch off (the payroll demo, 2026-09-10: an employee's calculations would not form until one was
// picked). Answered for a comparison whose sides are constants, for a Boolean constant standing alone, and
// for AND / OR / NOT over such; anything reading a field is left to the roads below.
bool IsConstantSide(const ibQueryAstExpr& e)
{
	// A call over constants, a word it takes left out (`Month`, a type's name).
	if (e.m_kind == ibQueryAstExprKind::ScalarCall) {
		bool constant = true;
		ibQueryForEachOperand(e, [&constant](const ibQueryAstExprPtr& operand) {
			constant = constant && (operand == nullptr || IsConstantSide(*operand));
		});
		return constant;
	}
	return e.m_kind == ibQueryAstExprKind::Literal || e.m_kind == ibQueryAstExprKind::Param
	    || e.m_kind == ibQueryAstExprKind::Value
	    // …and arithmetic over them, which EvalValue folds (`-1` is `0 - 1`)
	    || (e.m_kind == ibQueryAstExprKind::Arith && e.m_lhs && e.m_rhs
	        && IsConstantSide(*e.m_lhs) && IsConstantSide(*e.m_rhs));
}

std::optional<bool> KnownBeforeRows(const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	RefuseIfQueryStackLow(e.m_line, e.m_col);
	switch (e.m_kind) {
	case ibQueryAstExprKind::Compare: {
		if (!e.m_lhs || !e.m_rhs || !IsConstantSide(*e.m_lhs) || !IsConstantSide(*e.m_rhs))
			return std::nullopt;
		const ibValue lhs = EvalValue(*e.m_lhs, params);
		const ibValue rhs = EvalValue(*e.m_rhs, params);
		switch (e.m_cmp) {
		case ibQueryCompareOp::Eq: return  lhs.CompareValueEQ(rhs);
		case ibQueryCompareOp::Ne: return !lhs.CompareValueEQ(rhs);
		case ibQueryCompareOp::Lt: return lhs.CompareValueLS(rhs) < 0;
		case ibQueryCompareOp::Le: return lhs.CompareValueLE(rhs);
		case ibQueryCompareOp::Gt: return lhs.CompareValueGT(rhs) > 0;
		case ibQueryCompareOp::Ge: return lhs.CompareValueGE(rhs);
		}
		return std::nullopt;
	}
	case ibQueryAstExprKind::Logical: {
		const std::optional<bool> l = e.m_lhs ? KnownBeforeRows(*e.m_lhs, params) : std::nullopt;
		const std::optional<bool> r = e.m_rhs ? KnownBeforeRows(*e.m_rhs, params) : std::nullopt;
		const bool absorbing = e.m_isOr;   // TRUE decides an OR, FALSE decides an AND
		if ((l && *l == absorbing) || (r && *r == absorbing))
			return absorbing;
		if (l && r)
			return !absorbing;
		return std::nullopt;
	}
	case ibQueryAstExprKind::Not: {
		const std::optional<bool> inner = e.m_lhs ? KnownBeforeRows(*e.m_lhs, params) : std::nullopt;
		return inner ? std::optional<bool>(!*inner) : std::nullopt;
	}
	// ⭐ A BOOLEAN STANDING ALONE IS ITS OWN CONDITION — `WHERE &UseFilter OR T.A = &A`, `WHERE TRUE`: a branch
	// switched on and off by a parameter, without spelling `= TRUE` (#691). Anything else standing alone is
	// not a condition, and is refused below with its own text.
	case ibQueryAstExprKind::Literal:
	case ibQueryAstExprKind::Param: {
		const ibValue value = EvalValue(e, params);
		return value.GetType() == ibValueTypes::TYPE_BOOLEAN ? std::optional<bool>(value.GetBoolean()) : std::nullopt;
	}
	default:
		return std::nullopt;
	}
}

// The two answers as conditions every road already evaluates — a constant compared with a constant
// (`1 = 1`, `1 = 0`), through the computed comparison both SQL and RAM know.
ibQueryCondition ConditionThatIs(bool truth)
{
	ibQueryCondition c;
	c.m_expr  = ibQueryColumnExpr::Const(ibValue(ibNumber(1)));
	c.m_value = ibValue(ibNumber(truth ? 1 : 0));
	return c;
}

ibQueryCondition ComputedComparison(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e,
                                    const std::map<ibString, ibValue>& params)
{
	// ⭐ A COMPARISON OVER FOLDS IS NOT COMPUTED OVER A JOIN'S ROWS. It compares what the groups publish (OutputRef), and
	// a join that folds is read as one composite source (queryComposer OverComposite) — so `JOIN … HAVING SUM(B.Qty) >
	// 100`, which held a fold of a field long before a HAVING became a tree, keeps being answered. Over rows, the gate
	// stands: such a comparison is read one level down (queryRewrite), and what reaches here is `SELECT *`.
	const bool overFolds = t_aggregateSink != nullptr
		&& (ibQueryMentionsAggregate(e.m_lhs) || ibQueryMentionsAggregate(e.m_rhs));
	if (!overFolds)
		GateComputedExpr(sources, *e.m_lhs);
	ibQueryCondition c;
	c.m_expr = BuildColumnExprFromAst(sources, *e.m_lhs, params);
	// A fold on the right is an expression too, though it names no field: `SUM(Qty) > COUNT(*) * 2` (#873).
	if (NamesAField(*e.m_rhs) || (overFolds && ibQueryMentionsAggregate(e.m_rhs)))
		c.m_valueExpr = BuildColumnExprFromAst(sources, *e.m_rhs, params);
	else
		c.m_value = EvalValue(*e.m_rhs, params);
	switch (e.m_cmp) {
	case ibQueryCompareOp::Eq:                                       break;   // m_op defaults to Equal
	case ibQueryCompareOp::Ne: c.m_op = ibQueryFilterOp::NotEqual;     break;
	case ibQueryCompareOp::Lt: c.m_op = ibQueryFilterOp::Less;         break;
	case ibQueryCompareOp::Le: c.m_op = ibQueryFilterOp::LessEqual;    break;
	case ibQueryCompareOp::Gt: c.m_op = ibQueryFilterOp::Greater;      break;
	case ibQueryCompareOp::Ge: c.m_op = ibQueryFilterOp::GreaterEqual; break;
	}
	return c;
}

// ⭐⭐ `x [NOT] IN (SELECT k FROM T WHERE …)` SAID TO THE SERVER AS THE SEMI-JOIN IT MEANS.
//
// The set used to be read here: the inner select run on its own, every value it returned brought over and sent
// back as a parameter each. A payroll's «employees not yet paid» stopped at Firebird's 32 767 parameters at some
// thirty-one thousand employees (perf night, PR #219), and below that every value made the round trip twice. The
// server can answer the question itself — `EXISTS (SELECT * FROM T WHERE … AND T.k = x)`, the correlated filter
// the access policy already renders (ibSemiJoinExists) — and NOT IN is the NOT of it, an anti-join.
//
// Said only where the leaf is certain to reach SQL: a WHERE handed to the door (not a CASE's WHEN, not a reading's
// own condition) over ONE plain table, and an inner select over one plain table with one column and nothing that
// changes which rows it has (no join, fold, TOP, union, totals). Null otherwise, and the set is read as before; rows
// in memory test membership, with no parameters to run out of.
//
// ⚠ BOTH SIDES ARE ONE FIELD OF ONE KIND — identities (a row's own key, a reference by its id), or values of one
// primitive kind (a code, a name, a number, a date, a flag: the type tag and one value field). An identity
// against a value, or a code against a number, goes on reading the set. The correlation compares that field, and
// an EMPTY value meets an empty one there as on the set road: an empty value of these kinds is written as one value
// — the zero key, the type's own empty value (DecomposeEquality) — so the plain equality says it, `Doc.Item IN
// (SELECT Item …)` as much as «employees not in …», the case that ran out of parameters. (Until 2026-11-18 a pair
// that could be empty on both sides was told so, and matched an empty one spelled another way too.)
//
// ⚠ THE INNER READ IS GUARDED as the read it replaces was. The session's policy folds its restriction into the
// inner's own WHERE (CheckSelect, as Execute does) — an EXISTS over the bare table would see the rows the user may
// not, and the outer rows would tell which. A refusal, a restriction through a join, a semi-join of the policy's own
// go back to the rows road, which says or applies them in its own words.
//
// ⭐ `cols` ARE THE FIELDS COMPARED, one column each, paired with the select's fields in their order: one for
// `x IN (SELECT k …)`, a row's for `(a, b) IN (SELECT x, y …)` (2026-11-14). Every pair obeys the rule above; the
// first is the correlation's own, the rest ride as m_alsoKeys.
static ibQueryPredicatePtr InSubqueryAsSemiJoin(const std::vector<ibSourceBinding>& sources,
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols, const ibQuerySelect& sel,
	const std::map<ibString, ibValue>& params, bool negated)
{
	// A plain table OF THIS BASE: the semi-join is written into this base's statement, so a source another provider
	// reads (computed in RAM, or a base on another connection) has no place in it.
	auto plainTable = [](const std::shared_ptr<const ibBackendQueryable>& q) {
		return q != nullptr && q->GetProvider().CanJoinOn(nullptr /* the base's statement */)
			&& q->GetSourceRelation(ibString()) == nullptr && !q->GetQueryTableName().IsEmpty();
	};
	// WHAT THE CORRELATION COMPARES, as a kind: an identity (ReferenceId, whatever the key's own layout), or the
	// value role of a primitive — the same shape DecomposeIn reads as "one kind of value". Raw = neither.
	auto comparedKind = [](const std::shared_ptr<const ibBackendQueryColumn>& c, const std::shared_ptr<const ibBackendQueryColumn>& rowKey) {
		if (c == nullptr)
			return ibColumnRole::Raw;
		if (c == rowKey)
			return ibColumnRole::ReferenceId;
		const std::vector<ibColumnSlot> slots = ColumnValueSlots(*c);
		if (slots.size() == 1 && slots.front().m_role == ibColumnRole::ReferenceId)
			return ibColumnRole::ReferenceId;
		const std::vector<ibColumnSlot> layout = DescribeColumnLayout(*c);
		if (layout.size() == 2 && layout[0].m_role == ibColumnRole::Discriminator
		    && (layout[1].m_role == ibColumnRole::String || layout[1].m_role == ibColumnRole::Number
		        || layout[1].m_role == ibColumnRole::Date || layout[1].m_role == ibColumnRole::Boolean))
			return layout[1].m_role;
		return ibColumnRole::Raw;
	};

	if (sources.size() != 1 || !plainTable(sources.front().m_q) || cols.empty())
		return nullptr;
	const std::shared_ptr<const ibBackendQueryColumn> outerRowKey = RowKeyColumn(sources.front().m_q);
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : cols)
		if (comparedKind(col, outerRowKey) == ibColumnRole::Raw)
			return nullptr;
	if (sel.m_selectAll || sel.m_projections.size() != cols.size() || !sel.m_joins.empty() || !sel.m_groupBy.empty()
	    || sel.m_having || sel.m_top > 0 || sel.m_hasTotals || !sel.m_unions.empty() || !sel.m_intoTemp.IsEmpty()
	    || sel.m_from.m_subquery || !sel.m_from.m_args.empty()
	    || std::any_of(sel.m_projections.begin(), sel.m_projections.end(),
	           [](const auto& projection) { return ibQueryMentionsAggregate(projection.m_expr); }))
		return nullptr;

	try {
		std::vector<ibQueryAstExprPtr> own;
		const std::shared_ptr<const ibBackendQueryable> reading = ResolveSource(sel.m_from, params, &own, &sel);
		// A plain table only — never a virtual table's reading — so the semi-join may name it bare: its descriptor keeps it.
		const std::shared_ptr<const ibBackendQueryable> inner = reading;
		if (!plainTable(inner) || !own.empty())
			return nullptr;
		const std::vector<ibSourceBinding> innerSources{ { ibQuerySourceName(sel.m_from), inner } };
		const std::shared_ptr<const ibBackendQueryColumn> innerRowKey = RowKeyColumn(inner);
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys;   // the select's field paired with each of `cols`, in order
		for (size_t i = 0; i < cols.size(); ++i) {
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key =
				ResolveFieldOperand(innerSources, *sel.m_projections[i].m_expr, /*allowDotWalk*/ false);
			if (key.size() != 1 || comparedKind(key.front(), innerRowKey) != comparedKind(cols[i], outerRowKey))
				return nullptr;   // nothing one field can compare, or two kinds — the set road says what that means
			keys.push_back(key.front());
		}

		ibDataQueryBuilder scope;   // the session's connection and policy, as the inner read would have had
		scope.From(inner).Allowed(sel.m_allowed);
		if (sel.m_where)
			scope.Where(BuildWherePredicate(innerSources, *sel.m_where, params, /*allowDotWalk*/ true));
		// …read under its reader's rights: refused — the set road says so (the catch below); read AS ALLOWED — the EXISTS
		// of no row; a role's filter that joined a source of its own — no semi-join.
		ibQueryPredicatePtr where;
		if (!scope.BuildReadPredicate(where))
			return nullptr;

		ibSemiJoinExists semi;
		semi.m_inner    = inner;
		semi.m_outerKey = cols.front();
		semi.m_innerKey = keys.front();
		semi.m_where    = where;
		semi.m_negated  = negated;   // NOT IN is said by the leaf: the provider picks the anti-join's form for its server
		for (size_t i = 1; i < cols.size(); ++i)
			semi.m_alsoKeys.push_back({ cols[i], keys[i] });

		ibQueryCondition exists;
		exists.m_semiJoin = std::make_shared<ibSemiJoinExists>(semi);
		return ibQueryPredicate::Leaf(exists);
	}
	catch (const ibCoreException&) {
		return nullptr;   // the rows road resolves the same select and says what is wrong with it
	}
}

// Build the full boolean WHERE as an L3 predicate TREE (ibQueryPredicate). The door lowers it to
// the L2 IR (OR/NOT/IS NULL all expressible there). IN expands to Or(Eq …), BETWEEN to And(>=, <=),
// NOT IN / NOT BETWEEN / NOT LIKE wrap the positive form in Not — so the tree needs no dedicated node.
// Compare / LIKE / BETWEEN leaves carry a reference dot-walk PATH (the leaf condition's m_path) when
// allowDotWalk; the provider joins it (single-source non-aggregate read). IN / IS NULL stay plain-column
// (no path leaf on those nodes yet). Used for single-source queries + JOIN booleans (read over the composite).
ibQueryPredicatePtr BuildWherePredicate(const std::vector<ibSourceBinding>& sources,
                                        const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params,
                                        bool allowDotWalk, ibHierarchyAnswer answer)
{
	RefuseIfQueryStackLow(e.m_line, e.m_col);
	// A condition known before any row is read is one of the two answers (KnownBeforeRows).
	if (const std::optional<bool> known = KnownBeforeRows(e, params))
		return ibQueryPredicate::Leaf(ConditionThatIs(*known));

	// ⭐ A FOLD STANDING WHERE A FIELD IS READ — `SUM(x) BETWEEN …`, `IN (…)`, `LIKE …` in a HAVING — is the figure the
	// groups publish (OutputRef), compared as a computed side is (ComputedComparison). Built ONCE however many values it
	// is compared with: each build declares a fold of its own.
	// ⭐ …AND SO IS A VALUE COMPUTED WHERE IT STANDS: `CASE WHEN SUBSTRING(Code, 1, 2) IN ("92", "95") THEN …`. The comparison
	// and IS NULL (#1007) took it, and IN, LIKE and BETWEEN beside them refused it as "not a field". (In a WHERE the rewrite
	// has read it one level down before it gets here.) A constant is one that reads no row: `&Text LIKE "%x%"`.
	const auto figureOf = [&]() -> ibQueryColumnExprPtr {
		const bool folds = t_aggregateSink != nullptr && ibQueryMentionsAggregate(e.m_lhs);
		const bool constant = IsConstantSide(*e.m_lhs);
		if (!folds && !constant && !IsComputedExprAst(*e.m_lhs))
			return nullptr;
		if (!folds && !constant)
			GateComputedExpr(sources, *e.m_lhs);
		return BuildColumnExprFromAst(sources, *e.m_lhs, params);
	};
	const auto figureLeaf = [](const ibQueryColumnExprPtr& figure, ibQueryFilterOp op, const ibValue& value) {
		ibQueryCondition c;
		c.m_expr  = figure;
		c.m_op    = op;
		c.m_value = value;
		return ibQueryPredicate::Leaf(c);
	};

	switch (e.m_kind) {
	case ibQueryAstExprKind::Logical:
		// A side known before the rows, when the whole is not, is the one that changes nothing — TRUE
		// in an AND, FALSE in an OR — so the other side is the whole condition.
		//
		// ⚠ AND THE UNFOLD WORD GOES DOWN WITH THEM. A source that consumes its condition folds by the
		// word wherever it stands — `Account IN HIERARCHY (&A) AND NOT Account.OffBalance` names the
		// account to fold under inside an AND — and a child built without it arrives expanded, so the
		// source filters by twenty accounts and folds under none.
		if (e.m_lhs && KnownBeforeRows(*e.m_lhs, params))
			return BuildWherePredicate(sources, *e.m_rhs, params, allowDotWalk, answer);
		if (e.m_rhs && KnownBeforeRows(*e.m_rhs, params))
			return BuildWherePredicate(sources, *e.m_lhs, params, allowDotWalk, answer);
		return ibQueryPredicate::Compose(
			e.m_isOr ? ibQueryPredicateKind::Or : ibQueryPredicateKind::And,
			BuildWherePredicate(sources, *e.m_lhs, params, allowDotWalk, answer),
			BuildWherePredicate(sources, *e.m_rhs, params, allowDotWalk, answer));

	case ibQueryAstExprKind::Not:
		return ibQueryPredicate::Not(BuildWherePredicate(sources, *e.m_lhs, params, allowDotWalk, answer));

	case ibQueryAstExprKind::Compare: {
		// ⭐ `VALUETYPE(x) = TYPE(Catalog.Counterparties)` IS `x REFS Catalog.Counterparties`, and it
		// is folded into that here rather than given a machinery of its own. Two spellings of one
		// question — a person writes whichever their trade taught them — and one thing underneath, so
		// there is one place where the answer can be right or wrong.
		//
		// `<>` folds to the negated form for the same reason. Any OTHER shape (a type compared with a
		// number, VALUETYPE against VALUETYPE) is left to fall through and be refused by the ordinary
		// path, which knows how to say what it could not read.
		// ⭐⭐ THE OTHER SIDE IS WHATEVER *DENOTES A TYPE* — not necessarily the word `TYPE`.
		//
		// A type is a VALUE in this system (ibValueType, registered as `Type`), so a script can put one
		// in a parameter and a query can compare against it: `VALUETYPE(Src.Source) = &Kind`. Read as
		// "the other side must be a TYPE(...) call", that sentence was refused — and the mechanism it
		// needed was already standing: the parameter arrives evaluated, and the type it denotes is the
		// clsid it carries. (Max, 2026-09-06.)
		//
		// ⚠ AND A TYPE IS NOT ONLY A REFERENCE. `VALUETYPE(x) = TYPE(Number)` asks a composite attribute
		// whether it is holding a number today — an everyday question, and the same question, so it takes
		// the same road. It is NOT folded into REFS: REFS resolves a METAOBJECT and answers about
		// `_RTRef`, while a primitive is answered by the stored `_TYPE` tag. The predicate carries the
		// clsid; the renderer asks IsReference to know which field says so.
		if (e.m_lhs && e.m_rhs && (e.m_cmp == ibQueryCompareOp::Eq || e.m_cmp == ibQueryCompareOp::Ne)) {
			auto isValueTypeCall = [](const ibQueryAstExpr& a) {
				return a.m_kind == ibQueryAstExprKind::ScalarCall && a.m_scalar == ibQueryScalarFn::ValueType;
			};
			const ibQueryAstExpr* valueSide = nullptr;
			const ibQueryAstExpr* typeSide  = nullptr;
			for (int pass = 0; pass < 2; ++pass) {
				const ibQueryAstExpr& a = pass == 0 ? *e.m_lhs : *e.m_rhs;
				const ibQueryAstExpr& b = pass == 0 ? *e.m_rhs : *e.m_lhs;
				if (isValueTypeCall(a) && !isValueTypeCall(b)) { valueSide = &a; typeSide = &b; break; }
			}
			if (valueSide != nullptr && typeSide != nullptr) {
				if (valueSide->m_args.empty())
					ThrowQueryException(e.m_line, e.m_col, _("VALUETYPE takes the value whose type is asked"));
				const bool negated = (e.m_cmp == ibQueryCompareOp::Ne);

				// SPELLED AS A NAME — `TYPE(<Kind>.<Name>)`. Written as the REFS it means and lowered by
				// the one case that knows how, so the two spellings cannot drift apart.
				if (typeSide->m_kind == ibQueryAstExprKind::ScalarCall && typeSide->m_scalar == ibQueryScalarFn::Type
				    && !typeSide->m_args.empty()
				    && typeSide->m_args.front()->m_kind == ibQueryAstExprKind::Column
				    && typeSide->m_args.front()->m_path.size() >= 2) {
					ibQueryAstExpr refs;
					refs.m_kind    = ibQueryAstExprKind::Refs;
					refs.m_lhs     = valueSide->m_args.front();
					refs.m_path    = typeSide->m_args.front()->m_path;
					refs.m_negated = negated;
					refs.m_line    = e.m_line;
					refs.m_col     = e.m_col;
					return BuildWherePredicate(sources, refs, params, allowDotWalk);
				}

				// …OR CARRIED AS A VALUE — a &parameter, a value(...) constant, `TYPE(Number)`. The type
				// it denotes is read off it and the predicate is built directly: there is no metaobject
				// PATH to write a REFS with, and inventing one would be a second answer to "which type".
				ibClassId target = 0;
				if (!ibTypeValueClsid(EvalValue(*typeSide, params), target))   // the door — see queryLowering.h
					ThrowQueryException(typeSide->m_line, typeSide->m_col,
						_("the other side of VALUETYPE has to BE a type: TYPE(<Kind>.<Name>), or a parameter holding one"));

				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols =
					ResolveWhereTarget(sources, *valueSide->m_args.front(), allowDotWalk);
				return ibQueryPredicate::RefType(cols.back(), target, negated, cols);
			}
		}

		// COMPUTED lhs — `Qty * Price > value`, a CASE — or a field on the right: the leaf carries the
		// lowered expression(s) (ComputedComparison). Gated single-source DB.
		// ⭐ …OR A FOLD on either side where a sink is armed: `CASE WHEN SUM(Rows) = 0 THEN 0 ELSE … END` in a figure
		// compares what the fold publishes, read by its name, as IS NULL below reads one — and was taken for a column
		// (#736: "expected a column", so a ratio could not guard its zero denominator).
		if (ComparesComputed(e)
		    || (t_aggregateSink != nullptr && (ibQueryMentionsAggregate(e.m_lhs) || ibQueryMentionsAggregate(e.m_rhs))))
			return ibQueryPredicate::Leaf(ComputedComparison(sources, e, params));
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveWhereTarget(sources, *e.m_lhs, allowDotWalk);
		ibValue val = EvalValue(*e.m_rhs, params);
		if (e.m_cmp != ibQueryCompareOp::Eq && e.m_cmp != ibQueryCompareOp::Ne)
			CompareAsSorted(sources, *e.m_lhs, allowDotWalk, cols, val);
		switch (e.m_cmp) {
		case ibQueryCompareOp::Eq: return ibQueryPredicate::Leaf(CondEq(cols, val));
		case ibQueryCompareOp::Ne: return ibQueryPredicate::Leaf(CondEq(cols, val, /*notEqual*/true));
		case ibQueryCompareOp::Lt: return ibQueryPredicate::Leaf(CondOp(cols, ibQueryFilterOp::Less,         val));
		case ibQueryCompareOp::Le: return ibQueryPredicate::Leaf(CondOp(cols, ibQueryFilterOp::LessEqual,    val));
		case ibQueryCompareOp::Gt: return ibQueryPredicate::Leaf(CondOp(cols, ibQueryFilterOp::Greater,      val));
		case ibQueryCompareOp::Ge: return ibQueryPredicate::Leaf(CondOp(cols, ibQueryFilterOp::GreaterEqual, val));
		}
		return nullptr;
	}

	case ibQueryAstExprKind::Like: {
		ibQueryPredicatePtr like;
		if (const ibQueryColumnExprPtr figure = figureOf())
			like = figureLeaf(figure, ibQueryFilterOp::Like, EvalValue(*e.m_rhs, params));
		else
			like = ibQueryPredicate::Leaf(CondOp(ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk), ibQueryFilterOp::Like,
				EvalValue(*e.m_rhs, params)));
		return e.m_negated ? ibQueryPredicate::Not(like) : like;
	}

	case ibQueryAstExprKind::Between: {
		ibQueryPredicatePtr lo, hi;
		if (const ibQueryColumnExprPtr figure = figureOf()) {
			lo = figureLeaf(figure, ibQueryFilterOp::GreaterEqual, EvalValue(*e.m_low,  params));
			hi = figureLeaf(figure, ibQueryFilterOp::LessEqual,    EvalValue(*e.m_high, params));
		}
		else {
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk);
			const auto end = [&](ibQueryFilterOp op, ibValue value) {
				std::vector<std::shared_ptr<const ibBackendQueryColumn>> compared = cols;
				CompareAsSorted(sources, *e.m_lhs, allowDotWalk, compared, value);
				return ibQueryPredicate::Leaf(CondOp(compared, op, value));
			};
			lo = end(ibQueryFilterOp::GreaterEqual, EvalValue(*e.m_low,  params));
			hi = end(ibQueryFilterOp::LessEqual,    EvalValue(*e.m_high, params));
		}
		ibQueryPredicatePtr between = ibQueryPredicate::Compose(ibQueryPredicateKind::And, lo, hi);
		return e.m_negated ? ibQueryPredicate::Not(between) : between;
	}

	case ibQueryAstExprKind::In: {
		// ⭐ A ROW BEFORE IN — `(a, b) IN (SELECT x, y …)`: each field compared with the select's field at its place,
		// all pairs at once (2026-11-14). Said to the server as one EXISTS, or refused: a set of pairs has no list of
		// values to be read into, which is what every other road below holds. (The parser admits a row only here.)
		if (e.m_lhs->m_kind == ibQueryAstExprKind::Row) {
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> fields;
			for (const ibQueryAstExprPtr& element : e.m_lhs->m_args) {
				// One field of the source: an expression has no column to compare, a walk has a chain of them.
				const bool named = element->m_kind == ibQueryAstExprKind::Column;
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> field = named ? ResolvePath(sources, *element) : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();
				if (named && field.empty())
					ThrowQueryException(element->m_line, element->m_col, _("could not resolve the column"));
				if (field.size() != 1)
					ThrowQueryException(element->m_line, element->m_col, _("each element of a row (a, b) is one field of the source - not an expression, not a walk through a reference"));
				fields.push_back(field.front());
			}
			if (answer == ibHierarchyAnswer::Door && e.m_subquery)
				if (ibQueryPredicatePtr semi = InSubqueryAsSemiJoin(sources, fields, *e.m_subquery, params, e.m_negated))
					return semi;
			if (!e.m_subquery)
				ThrowQueryException(e.m_line, e.m_col, _("a row (a, b) goes before IN (SELECT ...) only - a list of values has no pairs"));

			// ⭐ …AND WHERE THE SERVER CANNOT BE ASKED — a temporary table, a nested select that joins or groups, a
			// condition handed to a register's virtual table — the select is read HERE, as `x IN (SELECT k …)` is below,
			// and every row of it is one branch: each field equal to the select's field at its place (#692). It was
			// refused, so a balance could not be narrowed to the pairs a document holds.
			ibSubqueryOwner localOwner;   // the inner queryable lives only for this reading
			const std::shared_ptr<ibSubqueryQueryable> subq = WrapSelectAsQueryable(*e.m_subquery, params, localOwner, ibSubqueryReader::ByPlace);
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> outCols = subq->GetQueryColumns();
			if (outCols.size() != fields.size())
				ThrowQueryException(e.m_line, e.m_col, _("(a, b) IN (SELECT ...) needs a select with as many fields as the row: %d, not %d"),
					static_cast<int>(fields.size()), static_cast<int>(outCols.size()));
			ibDataQueryBuilder sq;
			sq.From(subq);
			ibDataQueryResult r = sq.Execute(ibReadPageRequest{});   // read by its columns: a reference whole (see below)
			std::vector<ibQueryPredicatePtr> rows;
			while (r.Next()) {
				ibQueryPredicatePtr row;
				for (size_t i = 0; i < fields.size(); ++i) {
					const ibQueryPredicatePtr pair = ibQueryPredicate::Leaf(CondEq({ fields[i] }, r.GetValue(outCols[i])));
					row = row ? ibQueryPredicate::Compose(ibQueryPredicateKind::And, row, pair) : pair;
				}
				rows.push_back(row);
			}
			ibQueryPredicatePtr any = BalancedOr(std::move(rows));
			if (!any)   // no row — matches nothing, said as the empty IN below says it
				any = ibQueryPredicate::Compose(ibQueryPredicateKind::And,
				                                ibQueryPredicate::Null(fields.front(), /*negated*/false),
				                                ibQueryPredicate::Null(fields.front(), /*negated*/true));
			return e.m_negated ? ibQueryPredicate::Not(any) : any;
		}

		// col IN (a, b, …)  ->  Or(col=a, col=b, …); NOT IN -> Not of that. Empty list = a vacuous
		// FALSE (Or of nothing); the door tree treats a null child as no-constraint, so guard it.
		// The leaf may be a reference dot-walk (every Eq shares the path -> one join, prefix deduped).
		// …or a FIGURE (figureOf above): it has no columns, and the values are compared with it.
		const ibQueryColumnExprPtr figure = figureOf();
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = figure != nullptr
			? std::vector<std::shared_ptr<const ibBackendQueryColumn>>{} : ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk);

		// Collect the IN values: either the literal list, or — for IN (subquery) — the (uncorrelated)
		// inner SELECT's single output column, materialised eagerly into a value list.
		std::vector<ibValue> values;
		if (e.m_unfold != ibQueryDimUnfold::Elements) {
			if (figure != nullptr)
				ThrowQueryException(e.m_line, e.m_col, _("IN HIERARCHY needs a field whose own source is known - a reference column of a source this query reads"));
			// ⭐⭐ THE WORD LEAVES AS WHOEVER ANSWERS IT NEEDS IT (ibHierarchyAnswer).
			const std::vector<ibValue> named = EvalHierarchyValues(e.m_list, params);

			// ⚠ THE SUBTREE IS READ THROUGH THE COLUMN, so the column's own source has to be known —
			// and being unable to name it is an ERROR, not a quieter filter. Degrading to «in» here
			// would answer a question nobody asked with a number that looks entirely right: the same
			// rows, minus every subordinate. (A FLAT source is a different case and stays silent: the
			// target is known, it simply records no parent, and «in hierarchy» over a flat list IS
			// the list.) A source that folds by the word finds its own.
			std::shared_ptr<const ibBackendQueryable> owner = answer == ibHierarchyAnswer::Source ? nullptr
				: OwnerOfPathLeaf(sources, *e.m_lhs, cols);
			if (answer != ibHierarchyAnswer::Source && owner == nullptr)
				ThrowQueryException(e.m_line, e.m_col, _("IN HIERARCHY needs a field whose own source is known - a reference column of a source this query reads"));

			// ⭐⭐ HANDED ON, THE WORD SURVIVES INSTEAD OF BEING RESOLVED. A SOURCE folds by it — the subordinates
			// report UNDER the account that was named — and a fold cannot be reconstructed from twenty expanded
			// values, because nothing in them says which one they roll into. The DOOR hands it to the side that
			// filters the rows: the server walks the subtree (at the end of a reference walk too — the reading's
			// join chain hands the leaf over on the table it reached), rows in memory get it read where they are
			// filtered. Resolved here on every road, the target table was read WHOLE on every run and the subtree
			// sent back as one parameter per value.
			if (answer != ibHierarchyAnswer::Here) {
				ibQueryCondition asNamed;
				asNamed.m_col    = cols.back();
				asNamed.m_path   = cols.size() > 1 ? cols : std::vector<std::shared_ptr<const ibBackendQueryColumn>>{};
				asNamed.m_op     = ibQueryFilterOp::In;
				asNamed.m_unfold = e.m_unfold;
				asNamed.m_values = named;
				ibQueryPredicatePtr leaf = ibQueryPredicate::Leaf(asNamed);
				return e.m_negated ? ibQueryPredicate::Not(leaf) : leaf;
			}
			values = ibQueryHierarchyScope(owner, cols.back(), named, e.m_unfold).Accepted();
		}
		else if (e.m_subquery) {
			// Said to the server where it can be (InSubqueryAsSemiJoin) — then the set is never read here.
			// (One FIELD — a walked path is several columns, and the semi-join would read them as a row.)
			if (answer == ibHierarchyAnswer::Door && cols.size() == 1)
				if (ibQueryPredicatePtr semi = InSubqueryAsSemiJoin(sources, cols, *e.m_subquery, params, e.m_negated))
					return semi;
			ibSubqueryOwner localOwner;   // the inner queryable lives only for this materialisation
			const std::shared_ptr<ibSubqueryQueryable> subq = WrapSelectAsQueryable(*e.m_subquery, params, localOwner, ibSubqueryReader::ByPlace);
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> outCols = subq->GetQueryColumns();
			if (outCols.size() != 1 || outCols.front() == nullptr)
				ThrowQueryException(e.m_line, e.m_col, _("IN (subquery) must SELECT exactly one column"));
			ibDataQueryBuilder sq;
			sq.From(subq);   // owning — the values are drained below, but the builder holds it regardless

			// 🛑⭐⭐ READ THE COLUMN, NOT AN ALIAS — and this is the same trap the projection above
			// carries a note about, sprung a second time in a quieter place.
			//
			// Only a RAW column is one projected field a NAME can fetch. A reference is a SPREAD of
			// physical fields (`_TYPE`, `_RTRef`, `_RRRef`), which the provider projects under its
			// own names — so `Select(col, "v")` + `GetColumn("v")` found nothing and handed back the
			// type's DEFAULT: an EMPTY reference, once per row. The IN set then held N empty refs,
			// every comparison failed, and the query came back with NO ROWS AND NO COMPLAINT.
			//
			// ⚠ That silence is the whole cost of it: `WHERE G.Ref IN (SELECT M.Goods FROM …)` — a
			// plain "the items something moved" — answered EMPTY on data that plainly matched, and a
			// report built on it looks finished (measured 2026-09-03: the subquery alone returned its
			// row, the same subquery inside IN returned none).
			//
			// A single source needs no select-list at all — the door's own contract says consumers
			// loop attributes via GetValue, which recovers the attribute behind the column and
			// materialises a whole reference. Scalars come back through the same call.
			ibDataQueryResult r = sq.Execute(ibReadPageRequest{});
			while (r.Next())
				values.push_back(r.GetValue(outCols.front()));
		}
		else {
			// Each list item contributes its value; a COLLECTION item — `col IN arrayVar` with a
			// captured array / value table / computed set — its elements, so a runtime array works as an IN set.
			for (const ibQueryAstExprPtr& item : e.m_list)
				for (const ibValue& value : ibQueryInValues(EvalValue(*item, params)))
					values.push_back(value);
		}

		// The figure equal to one of the values — the empty set matches nothing, as below.
		if (figure != nullptr) {
			std::vector<ibQueryPredicatePtr> any;
			any.reserve(values.size());
			for (const ibValue& v : values)
				any.push_back(figureLeaf(figure, ibQueryFilterOp::Equal, v));
			ibQueryPredicatePtr acc = BalancedOr(std::move(any));
			if (!acc)
				acc = ibQueryPredicate::Leaf(ConditionThatIs(false));
			return e.m_negated ? ibQueryPredicate::Not(acc) : acc;
		}

		// 🛑 FOLDED AS A BALANCED TREE, NOT AS A CHAIN (BalancedOr).
		// ⭐ A PLAIN LIST OVER ONE COLUMN TRAVELS AS ONE SET-VALUED LEAF — the `In` the door already has
		// (WhereIn, the semi-join reduction), which both providers render: the database as the engine's
		// own IN wherever the values allow it (DecomposeIn), RAM as membership. A hundred references
		// spelled as a hundred `(tag = ? AND table = ? AND id = ?)` branches were weighed one branch at a
		// time against every row (measured 2026-09-19: a balance of 100 items 0.4 s, of all 500 — 0.1 s).
		// ⚠ Only where nothing else rides on the leaf: no walk through a reference, at least two values,
		// none of them NULL (`IN (…, NULL)` is the classic trap, and m_values must never carry one).
		if (cols.size() == 1 && values.size() > 1
		    && std::none_of(values.begin(), values.end(), [](const ibValue& v) { return v.IsNull(); })) {
			ibQueryCondition set;
			set.m_col    = cols.back();
			set.m_op     = ibQueryFilterOp::In;
			set.m_values = values;
			ibQueryPredicatePtr leaf = ibQueryPredicate::Leaf(set);
			return e.m_negated ? ibQueryPredicate::Not(leaf) : leaf;
		}

		std::vector<ibQueryPredicatePtr> level;
		level.reserve(values.size());
		for (const ibValue& v : values)
			level.push_back(ibQueryPredicate::Leaf(CondEq(cols, v)));
		ibQueryPredicatePtr acc = BalancedOr(std::move(level));
		if (!acc) {
			// Empty IN ( ) — matches NOTHING. Encode as a contradiction (col IS NULL AND col IS NOT NULL);
			// NOT IN of an empty set then matches everything (the outer Not below).
			acc = ibQueryPredicate::Compose(ibQueryPredicateKind::And,
			                                ibQueryPredicate::Null(cols.back(), /*negated*/false, cols),
			                                ibQueryPredicate::Null(cols.back(), /*negated*/true,  cols));
		}
		return e.m_negated ? ibQueryPredicate::Not(acc) : acc;
	}

	case ibQueryAstExprKind::IsNull: {
		// ⭐ WHAT IS ASKED ABOUT MAY BE A FOLD, not a column. `ISNULL(MIN(x), y)` unfolds to a CASE
		// whose WHEN is `MIN(x) IS NULL`, and a fold has no column to point at — it is read back by the
		// name it was registered under. Only where a sink is armed, which is exactly the projection
		// that will attach the finished expression to the result.
		// ⭐ …OR A VALUE COMPUTED WHERE IT STANDS: `ISNULL(ISNULL(a, b), c)` asks the inner one. Refused as "not a field",
		// it was refused in a selection too, in a query that names its fields (#1007).
		if (e.m_lhs && (IsComputedExprAst(*e.m_lhs) || IsConstantSide(*e.m_lhs)
		    || (t_aggregateSink != nullptr && ibQueryMentionsAggregate(e.m_lhs))))
			return ibQueryPredicate::NullExpr(BuildColumnExprFromAst(sources, *e.m_lhs, params), e.m_negated);
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk);
		return ibQueryPredicate::Null(cols.back(), e.m_negated, cols);   // m_negated = IS NOT NULL; path = dot-walk
	}

	// ⭐ `<expr> [NOT] REFS <Kind>.<Name>` — WHICH OF ITS TYPES IS IN THIS ROW.
	//
	// The type travels as the CLSID a reference to that table carries, and it is obtained the way
	// everything else obtains a reference constant here: by asking the metaobject for its EMPTY
	// reference (`ResolveQueryConstant`) and reading the class off it. One door for "a reference to
	// this table", so `value(Catalog.Goods.EmptyRef)` and `REFS Catalog.Goods` cannot come to
	// disagree about what that type is.
	case ibQueryAstExprKind::Refs: {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk);

		// ⭐ A FAMILY NAMES NO TABLE — `x REFS CatalogRef`, `x REFS AnyRef` — and is the type test as it stands:
		// its id, which the provider writes as the range of the ids it admits (TypeTagTest), on the server. Made
		// through the door `TYPE(CatalogRef)` is made through (ibTypeValueByName), so the two spellings are one.
		if (e.m_path.size() == 1) {
			ibClassId family = 0;
			if (ibTypeValueClsid(ibTypeValueByName(e.m_path.front()), family) && IsReference(family) && clsid_is_any(family))
				return ibQueryPredicate::RefType(cols.back(), family, e.m_negated, cols);
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(
				_("REFS takes a type: <Kind>.<Name>, or a family of them (CatalogRef, AnyRef); '%s' is neither"), e.m_path.front()));
		}

		const ibClassId reference = ReferenceTypeOfTable(e.m_path);
		if (reference == 0) {
			ibString named;
			for (const ibString& segment : e.m_path)
				named += (named.IsEmpty() ? ibString() : ibString(ibT("."))) + segment;
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(
				_("REFS takes a table a reference can point at, or a family of them (CatalogRef, AnyRef); '%s' is neither"), named));
		}

		return ibQueryPredicate::RefType(cols.back(), reference, e.m_negated, cols);
	}

	case ibQueryAstExprKind::Column: {
		// A BARE column / dot-walk used as a predicate is a TRUTHY test on a Boolean column:
		// `WHERE Field.Seller`  ==  `WHERE Field.Seller = TRUE`. (`= TRUE` lowers as a plain Compare above.)
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveWhereTarget(sources, e, allowDotWalk);
		return ibQueryPredicate::Leaf(CondEq(cols, ibValue(true)));
	}

	// ⭐ A PARAMETER STANDING ALONE IS A CONDITION WHILE IT HOLDS A BOOLEAN — KnownBeforeRows answered it then. One that
	// reaches here holds nothing or something else, and is refused for what it holds: "unsupported WHERE expression:
	// &Flag" sent the author to their text, while the cause was a value nobody gave (#735).
	case ibQueryAstExprKind::Param: {
		const ibValue* value = FindParam(params, e.m_paramName);
		if (value == nullptr || value->IsEmpty())
			ThrowQueryException(e.m_line, e.m_col, ibString::Format(
				_("parameter '&%s' stands as a condition and is not set: give it True or False"), e.m_paramName));
		ThrowQueryException(e.m_line, e.m_col, ibString::Format(
			_("parameter '&%s' stands as a condition and holds %s: give it True or False"), e.m_paramName, value->GetClassName()));
		return nullptr;
	}

	default:
		// ⭐ IT SAYS WHICH ONE. A refusal that names only its own category leaves the author to find
		// the offending fragment by bisecting their own WHERE — and the position alone is not enough
		// when the condition spans lines. The engine can already write an expression back out
		// (ibRenderQueryExpr), so the refusal quotes the author's own text.
		ThrowQueryException(e.m_line, e.m_col,
			ibString::Format(_("unsupported WHERE expression: %s"), ibRenderQueryExpr(e)));
		return nullptr;
	}
}

// Resolve a WHERE / ORDER target to a column PATH: size 1 = a plain column, >1 = a reference dot-walk
// (Producer.Region). Dot-walk is realizable in a single-source read — a page (BuildPageIR) or, for a
// filter, a grouped one (BuildAggregateQuery), both joining it through ibRefJoinChain; reject it
// elsewhere rather than let a road silently drop the filter. The caller says which it is building
// (allowDotWalk for the ORDER, allowWhereDotWalk for the WHERE).
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ResolveWhereTarget(const std::vector<ibSourceBinding>& sources,
                                                            const ibQueryAstExpr& e, bool allowDotWalk)
{
	if (e.m_kind != ibQueryAstExprKind::Column || e.m_path.empty())
		ThrowQueryException(e.m_line, e.m_col, _("expected a column (or a reference dot-walk path) here"));
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, e);
	if (cols.empty())
		ThrowQueryException(e.m_line, e.m_col, _("could not resolve the column"));
	if (cols.size() > 1 && !allowDotWalk) {
		// ⭐ …OR THE READ CAN JOIN IT — which, over several sources, is what the SELECT list already
		// does with the same path. The expansion adds the reference chain as LEFT joins and hands back
		// the leaf as an ORDINARY column, so everything after this line goes on reading a plain column
		// and no clause needs a dot-walk case of its own. (See ibDotWalkExpansion.)
		// …AND A WALK THROUGH A REFERENCE OF SEVERAL KINDS, which has no one table to join, stays the walk it is where a
		// builder reads the join: the join is read as the composite it is, one source whose statement walks every kind
		// (OverComposite), as a projection of it is (#733). Expanded, it was refused (#366).
		if (t_dotWalkExpansion != nullptr && OwnerOfPathLeaf(sources, e, cols) == nullptr)
			return cols;
		if (std::shared_ptr<const ibBackendQueryColumn> leaf = ExpandDotWalkHere(sources, cols, e))
			return { leaf };
		ThrowQueryException(e.m_line, e.m_col, _("a reference dot-walk here needs a single, non-aggregate source"));
	}
	return cols;
}

// THE FIELD A FIELD OPERATOR READS — IN, IN HIERARCHY, LIKE, BETWEEN, IS NULL, REFS, on both WHERE roads. A computed
// value there is read one level down by the rewrite before it gets here (queryRewrite.cpp, ReadRowsOneLevelDown);
// what still arrives was kept where it was written, and is told so in words the author can act on rather than
// "expected a column".
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ResolveFieldOperand(const std::vector<ibSourceBinding>& sources,
                                                             const ibQueryAstExpr& e, bool allowDotWalk)
{
	if (e.m_kind != ibQueryAstExprKind::Column)
		ThrowQueryException(e.m_line, e.m_col, ibString::Format(
			_("'%s' is not a field, and this condition reads one. In a WHERE the engine reads such a value one level "
			  "down itself when the query names its fields (not SELECT *, not inside a table's own parameters)"),
			ibRenderQueryExpr(e)));
	return ResolveWhereTarget(sources, e, allowDotWalk);
}

// ⭐⭐ A FILTER THROUGH A REFERENCE IS ASKED OF THE TABLES IT POINTS INTO FIRST. `Recorder.Warehouse = &W AND
// Recorder.Counterparty = &C` names the DOCUMENTS a row must have been written by. Said as a walk, every row of the
// register is joined to its document and asked — and an engine that reads the register in its list order (Firebird
// down `_PIX`) reads all of it to find the few rows of one group: 5.8 s for 4 rows of 900 000 (2026-10-05). Asked of
// the documents, it is a set of their references, and the register is read by the index on its recorder: 52 ms, the
// same rows. Every equality through one reference is a question about one object, so they are asked TOGETHER, of each
// table the reference may point into that has all their fields — a kind without one holds nothing equal to a value.
// The set is read the way an `IN (SELECT …)` is read (BuildWherePredicate) and handed on as the reference's own IN.
//
// ⭐ …AND IS NULL IS ASKED THE OTHER WAY ROUND. It holds for a row whose reference points at a kind with no such field, or
// at nothing — the join's NULL. That is everything EXCEPT the rows whose referenced row has the field: `NOT IN` the
// references of those, which is exact, and is how the group of rows no warehouse is known for — nearly the whole
// register — stops being a join of every row (6.5 s, 2026-10-05). An empty value is a value like any other: it is what
// the referenced row holds, and a row that reached none has no value to compare (2026-12-31).
//
// ⭐ OVER A JOIN THE SAME, of whichever source the walk starts on: the catalog it leads to was joined LAST, and every table
// before it was read whole to be filtered by it — four registers joined for a department said by its code took 8.6 s, by
// the reference 0.6 (2026-12-23). Not IS NULL there: a row an outer join left without its table has no reference
// at all, and NOT IN says nothing of it — that one stays the walk.
//
// One hop deep, an equality or IS NULL.
struct ibReferenceTest {
	std::shared_ptr<const ibBackendQueryable>   m_owner;   // the source the walk starts on
	std::shared_ptr<const ibBackendQueryColumn> m_hop;     // its reference
	std::shared_ptr<const ibBackendQueryColumn> m_field;   // the field of the referenced row
	ibValue                                     m_value;
	bool                                        m_isNull;  // IS NULL is asked, not a value — NOT IN the rows that have the field
};

static void Conjuncts(const ibQueryAstExprPtr& e, std::vector<ibQueryAstExprPtr>& out)
{
	if (e->m_kind == ibQueryAstExprKind::Logical && !e->m_isOr && e->m_lhs && e->m_rhs) {
		Conjuncts(e->m_lhs, out);
		Conjuncts(e->m_rhs, out);
		return;
	}
	out.push_back(e);
}

static std::optional<ibReferenceTest> TestThroughReference(const std::vector<ibSourceBinding>& sources,
                                                           const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	const bool isNull = e.m_kind == ibQueryAstExprKind::IsNull && !e.m_negated;
	if (!isNull && (e.m_kind != ibQueryAstExprKind::Compare || e.m_cmp != ibQueryCompareOp::Eq || !e.m_rhs))
		return std::nullopt;
	if (!e.m_lhs || e.m_lhs->m_kind != ibQueryAstExprKind::Column
	    || (!isNull && (ComparesComputed(e) || KnownBeforeRows(e, params).has_value())))
		return std::nullopt;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, *e.m_lhs);
	if (cols.size() != 2 || cols[0] == nullptr || cols[1] == nullptr)
		return std::nullopt;
	std::shared_ptr<const ibBackendQueryable> owner = RootForPath(sources, *e.m_lhs);
	if (owner == nullptr || owner->GetProvider().IsComputedInRam())
		return std::nullopt;
	if (isNull)
		return ibReferenceTest{ owner, cols[0], cols[1], ibValue(), true };
	ibValue value = EvalValue(*e.m_rhs, params);
	// A NULL handed in as the value compares as a stored column compares it: as the field's empty value.
	if (value.IsNull())
		value = ibValueTypeDescription::AdjustValue(cols[1]->GetTypeDesc(), owner->GetMetaData());
	if (value.IsNull())
		return std::nullopt;
	return ibReferenceTest{ owner, cols[0], cols[1], value, false };
}

// The references of the rows that pass every test, in every table the reference points into — for an IS NULL, of the rows
// that have the field. A kind without one of the fields holds nothing equal to a value, and has no field either. False when a table is not one the server can read for them — and then the walk stays as written.
// `most` (0 = all): read no further than one past it, which is all the caller needs to know that it is too many.
static bool ReferencesPassing(const std::vector<ibReferenceTest>& tests, std::vector<ibValue>& out, size_t most = 0)
{
	std::shared_ptr<const ibBackendQueryable>   owner = tests.front().m_owner;
	std::shared_ptr<const ibBackendQueryColumn> hop   = tests.front().m_hop;
	std::vector<std::shared_ptr<const ibBackendQueryable>> targets;
	if (const std::shared_ptr<const ibBackendQueryable> one = owner->GetProvider().ResolveReferenceTarget(owner, hop))
		targets.push_back(one);
	else
		targets = owner->GetProvider().ResolveReferenceTargets(owner, hop);
	if (targets.empty())
		return false;
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryable>, std::vector<std::shared_ptr<const ibBackendQueryColumn>>>> reads;
	for (const std::shared_ptr<const ibBackendQueryable>& target : targets) {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> fields;
		for (const ibReferenceTest& t : tests) {
			std::shared_ptr<const ibBackendQueryColumn> field = WalkEnters(target, t.m_field)   // a CAST names its one type
				? target->ResolveColumnByName(t.m_field->GetName()) : nullptr;
			if (field == nullptr)
				break;
			fields.push_back(field);
		}
		if (fields.size() != tests.size())
			continue;   // a kind without one of the fields holds nothing equal to a value
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = target->GetPrimaryKeyColumns();
		if (target->GetProvider().IsComputedInRam() || key.size() != 1 || key.front() == nullptr)
			return false;
		reads.emplace_back(target, std::move(fields));
	}
	for (const auto& read : reads) {
		if (most != 0 && out.size() > most)
			break;
		// …the reference and nothing else. An ordinary read takes the whole row (it may have readers past its select
		// list); DISTINCT over the reference projects that and no more, and a reference is distinct already. A
		// document's row is wide — read whole, every page of a list re-asked thousands of documents for one column
		// (2026-10-05).
		std::shared_ptr<const ibBackendQueryColumn> key = read.first->GetPrimaryKeyColumns().front();
		ibDataQueryBuilder q;
		q.From(read.first).Select(key, ibEmptyString).Distinct({ key });
		for (size_t i = 0; i < tests.size(); ++i)
			tests[i].m_isNull ? q.Where(ibQueryPredicate::Null(read.second[i], /*negated*/ true))
			                  : q.Where(CondEq({ read.second[i] }, tests[i].m_value));
		ibReadPageRequest page;   // the whole set — or one past `most`
		if (most != 0)
			page.m_count = static_cast<int>(most + 1 - out.size());
		ibDataQueryResult r = q.Execute(page);
		while (r.Next())
			out.push_back(r.GetValue(key));
	}
	return true;
}

// A set of references as the condition on the reference column itself: one value its equality, several the plain list
// over one column (see the IN branch of BuildWherePredicate), none — nothing is in it.
static ibQueryPredicatePtr ReferenceIn(const std::shared_ptr<const ibBackendQueryColumn>& hop, std::vector<ibValue> refs)
{
	if (refs.empty())
		return ibQueryPredicate::Leaf(ConditionThatIs(false));
	if (refs.size() == 1)
		return ibQueryPredicate::Leaf(CondEq({ hop }, refs.front()));
	ibQueryCondition set;
	set.m_col    = hop;
	set.m_op     = ibQueryFilterOp::In;
	set.m_values = std::move(refs);
	return ibQueryPredicate::Leaf(set);
}

// The top-level conjuncts of a WHERE, with the equalities through one reference asked as conditions on the reference
// itself (appended to `asked`): the values TOGETHER as one IN, each IS NULL as NOT IN those that have it. The rest go to
// `rest`, to be lowered as before. False — nothing was asked, and the WHERE is lowered whole. `spelled` — how many times
// the statement writes the condition, each time binding its values anew.
static bool AskThroughReferences(const std::vector<ibSourceBinding>& sources, const ibQueryAstExprPtr& where,
	const std::map<ibString, ibValue>& params, std::vector<ibQueryPredicatePtr>& asked,
	std::vector<ibQueryAstExprPtr>& rest, size_t spelled = 1)
{
	std::vector<ibQueryAstExprPtr> parts;
	Conjuncts(where, parts);
	struct Group { std::vector<ibReferenceTest> m_tests; std::vector<size_t> m_parts; };
	std::vector<Group> groups;
	for (size_t i = 0; i < parts.size(); ++i) {
		std::optional<ibReferenceTest> test = TestThroughReference(sources, *parts[i], params);
		if (!test || (test->m_isNull && sources.size() > 1))
			continue;
		auto group = std::find_if(groups.begin(), groups.end(), [&test](const Group& g) {
			return g.m_tests.front().m_owner == test->m_owner && g.m_tests.front().m_hop == test->m_hop; });
		if (group == groups.end())
			group = groups.insert(groups.end(), Group());
		group->m_tests.push_back(*test);
		group->m_parts.push_back(i);
	}
	// ⭐ A SET IS ASKED WHILE IT IS A SMALL PART OF ONE STATEMENT. Its references are bound a value each, and the engine
	// binds so many and no more (ParametersOneStatementTakes — asked of the provider that writes the statement, the
	// one the reference is read from): half of that for the sets, the rest
	// for the statement's own values. Past it the walk stays the join — slower, and still an answer. Nothing is lost
	// that way: a set that large is a DENSE group, which the join finds at once; the set is what a RARE group needs,
	// and a rare group's set is small (Max, 2026-10-05: "if it does not fit, the query is not optimal, and it runs").
	const size_t takes = groups.empty() ? 0
		: groups.front().m_tests.front().m_owner->GetProvider().ParametersOneStatementTakes() / 2 / spelled;
	size_t bound = 0;
	const auto room = [&]() -> size_t {   // how far a read need go (ReferencesPassing's `most`); 0 = all
		return takes == 0 ? 0 : std::max<size_t>(takes - bound, 1);
	};
	const auto fits = [&](const std::shared_ptr<const ibBackendQueryColumn>& hop, size_t refs) {
		if (takes == 0 || bound + refs <= takes) {
			bound += refs;
			return true;
		}
		ibJournalInfo(ibT("query.road"), ibT("SERVER: more references through '%s' than one statement binds - the walk stays a join"),
			hop->GetName());
		ibQueryProfiler::AddPlanStep(ibString::Format(_("The filter through %s stays a join: more references pass it than one statement takes"),
			hop->GetName()));
		return false;
	};
	std::vector<bool> taken(parts.size(), false);
	for (const Group& g : groups) {
		std::shared_ptr<const ibBackendQueryColumn> hop = g.m_tests.front().m_hop;
		std::vector<ibReferenceTest> values;
		std::vector<size_t>          valueParts;
		for (size_t k = 0; k < g.m_tests.size(); ++k) {
			if (!g.m_tests[k].m_isNull) {
				values.push_back(g.m_tests[k]);
				valueParts.push_back(g.m_parts[k]);
				continue;
			}
			std::vector<ibValue> having;
			if (!ReferencesPassing({ g.m_tests[k] }, having, room()) || !fits(hop, having.size()))
				continue;
			ibJournalInfo(ibT("query.road"), ibT("SERVER: '%s.%s' IS NULL - asked as NOT IN the %u reference(s) that have it"),
				hop->GetName(), g.m_tests[k].m_field->GetName(), static_cast<unsigned>(having.size()));
			ibQueryProfiler::AddPlanStep(ibString::Format(_("The filter by %s: the references that pass it are found first, and the rows are read by them"),
				hop->GetName() + ibT(".") + g.m_tests[k].m_field->GetName()));
			if (!having.empty())   // nowhere — NULL everywhere, and the condition asks nothing
				asked.push_back(ibQueryPredicate::Not(ReferenceIn(hop, std::move(having))));
			taken[g.m_parts[k]] = true;
		}
		std::vector<ibValue> refs;
		if (values.empty() || !ReferencesPassing(values, refs, room()) || !fits(hop, refs.size()))
			continue;
		ibJournalInfo(ibT("query.road"), ibT("SERVER: %u condition(s) through '%s' asked of the tables it points into - %u reference(s)"),
			static_cast<unsigned>(values.size()), hop->GetName(), static_cast<unsigned>(refs.size()));
		ibString fields;
		for (const ibReferenceTest& test : values)
			fields << (fields.IsEmpty() ? ibT("") : ibT(", ")) << hop->GetName() << ibT(".") << test.m_field->GetName();
		ibQueryProfiler::AddPlanStep(ibString::Format(_("The filter by %s: the references that pass it are found first, and the rows are read by them"), fields));
		asked.push_back(ReferenceIn(hop, std::move(refs)));
		for (const size_t i : valueParts)
			taken[i] = true;
	}
	for (size_t i = 0; i < parts.size(); ++i)
		if (!taken[i])
			rest.push_back(parts[i]);
	return rest.size() != parts.size();
}

// ⭐ A CONDITION A SOURCE TAKES INTO ITS OWN READING — its equalities through a reference asked of the tables it points into
// first, as a WHERE's are. Left a walk, each is an EXISTS beside every row of the totals: `Balance(, Employee.Department =
// &D)` read all of them, 6.5 s for the 800 people of a department where the same words in a WHERE took 0.6 (measured
// 2026-12-23). `runs` — false where the names alone are checked: nothing is read then.
static ibQueryPredicatePtr BuildSourceCondition(const std::vector<ibSourceBinding>& scope, const ibQueryAstExprPtr& condition,
	const std::map<ibString, ibValue>& params, bool runs)
{
	// A reading may write its condition for each side of an account and for each of its opening, turnover and closing.
	constexpr size_t kSpelled = 6;
	std::vector<ibQueryPredicatePtr> asked;
	std::vector<ibQueryAstExprPtr>   rest;
	if (!runs || !AskThroughReferences(scope, condition, params, asked, rest, kSpelled))
		return BuildWherePredicate(scope, *condition, params, /*allowDotWalk*/ true, ibHierarchyAnswer::Source);
	ibQueryPredicatePtr all;
	const auto also = [&all](const ibQueryPredicatePtr& term) {
		all = all ? ibQueryPredicate::Compose(ibQueryPredicateKind::And, all, term) : term;
	};
	for (const ibQueryPredicatePtr& term : asked)
		also(term);
	for (const ibQueryAstExprPtr& term : rest)
		also(BuildWherePredicate(scope, *term, params, /*allowDotWalk*/ true, ibHierarchyAnswer::Source));
	return all;
}

// Flat AND-tree WHERE -> the door's verb conditions. Plain columns AND reference dot-walks (the leaf
// of a path, joined by the provider). Used for a flat single-source WHERE (dot-walk allowed) and a
// flat JOIN WHERE (dot-walk rejected — the composer has no per-leaf dot-walk join yet). OR / NOT / IN
// / IS NULL never reach here (IsFlatAndWhere routes them to the predicate tree).
void LowerFlatWhere(ibDataQueryBuilder& b, const std::vector<ibSourceBinding>& sources,
                    const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params, bool allowDotWalk)
{
	switch (e.m_kind) {
	case ibQueryAstExprKind::Logical:
		if (e.m_isOr)
			ThrowQueryException(e.m_line, e.m_col, _("OR in this WHERE is not lowered to flat conditions"));
		LowerFlatWhere(b, sources, *e.m_lhs, params, allowDotWalk);
		LowerFlatWhere(b, sources, *e.m_rhs, params, allowDotWalk);
		return;

	case ibQueryAstExprKind::Compare: {
		// Known before any row is read (KnownBeforeRows): TRUE asks nothing of the rows, FALSE keeps none.
		if (const std::optional<bool> known = KnownBeforeRows(e, params)) {
			if (!*known)
				b.Where(ConditionThatIs(false));
			return;
		}
		// COMPUTED lhs, or a field on the right — the same condition the predicate tree builds
		// (ComputedComparison), handed to the door whole (single DB source; gated).
		if (ComparesComputed(e)) {
			b.Where(ComputedComparison(sources, e, params));
			return;
		}
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveWhereTarget(sources, *e.m_lhs, allowDotWalk);
		ibValue val = EvalValue(*e.m_rhs, params);
		if (e.m_cmp != ibQueryCompareOp::Eq && e.m_cmp != ibQueryCompareOp::Ne)
			CompareAsSorted(sources, *e.m_lhs, allowDotWalk, cols, val);
		const bool walk = cols.size() > 1;
		switch (e.m_cmp) {
		case ibQueryCompareOp::Eq: walk ? b.Where(cols, ibQueryFilterOp::Equal,    val)
		                                : b.Where(cols[0], ibQueryFilterOp::Equal,    val); break;
		case ibQueryCompareOp::Ne: walk ? b.Where(cols, ibQueryFilterOp::NotEqual, val)
		                                : b.Where(cols[0], ibQueryFilterOp::NotEqual, val); break;
		case ibQueryCompareOp::Lt: walk ? b.WhereCompare(cols, ibQueryFilterOp::Less,         val) : b.WhereCompare(cols[0], ibQueryFilterOp::Less,         val); break;
		case ibQueryCompareOp::Le: walk ? b.WhereCompare(cols, ibQueryFilterOp::LessEqual,    val) : b.WhereCompare(cols[0], ibQueryFilterOp::LessEqual,    val); break;
		case ibQueryCompareOp::Gt: walk ? b.WhereCompare(cols, ibQueryFilterOp::Greater,      val) : b.WhereCompare(cols[0], ibQueryFilterOp::Greater,      val); break;
		case ibQueryCompareOp::Ge: walk ? b.WhereCompare(cols, ibQueryFilterOp::GreaterEqual, val) : b.WhereCompare(cols[0], ibQueryFilterOp::GreaterEqual, val); break;
		}
		return;
	}

	case ibQueryAstExprKind::Like: {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk);
		const ibValue val = EvalValue(*e.m_rhs, params);
		if (cols.size() > 1) b.WhereCompare(cols, ibQueryFilterOp::Like, val);
		else                 b.WhereLike(cols[0], val);
		return;
	}

	case ibQueryAstExprKind::Between: {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveFieldOperand(sources, *e.m_lhs, allowDotWalk);
		const auto end = [&](ibQueryFilterOp op, ibValue value) {
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> compared = cols;
			CompareAsSorted(sources, *e.m_lhs, allowDotWalk, compared, value);
			if (compared.size() > 1) b.WhereCompare(compared, op, value);
			else                     b.WhereCompare(compared[0], op, value);
		};
		end(ibQueryFilterOp::GreaterEqual, EvalValue(*e.m_low,  params));
		end(ibQueryFilterOp::LessEqual,    EvalValue(*e.m_high, params));
		return;
	}

	default:
		ThrowQueryException(e.m_line, e.m_col, _("this WHERE expression is not a flat condition"));
		return;
	}
}

// A WHERE is "flat" if it is a pure AND-tree of simple comparisons / LIKE / BETWEEN — no OR / NOT /
// IN / IS NULL. A flat JOIN WHERE rides the door's per-leaf verb conditions; a boolean one goes through
// the predicate tree, lowered over the composite the join is read as (per-leaf qualified) — in the base's
// statement or in a base in memory's alike.
bool IsFlatAndWhere(const ibQueryAstExpr& e)
{
	switch (e.m_kind) {
	case ibQueryAstExprKind::Logical: return !e.m_isOr && IsFlatAndWhere(*e.m_lhs) && IsFlatAndWhere(*e.m_rhs);
	// ⚠ A COMPARISON IS FLAT ONLY IF IT IS ONE. `VALUETYPE(x) = TYPE(Catalog.Goods)` wears the shape of
	// a comparison and is a TYPE TEST — the predicate road folds it into the REFS it means, and the flat
	// road has no idea it exists. Sent down the flat road it lost the fold and was refused for the
	// reason the flat road understood: "expected a column here", pointing at TYPE.
	//
	// One question, asked where the road forks: anything the predicate road knows how to fold belongs to
	// the predicate road. (Adding the fold to the flat road too would be the second spelling this whole
	// arc exists to avoid.)
	case ibQueryAstExprKind::Compare: {
		// ⭐⭐ ASKED ABOUT *VALUETYPE*, AND ABOUT NOTHING ELSE. What makes this comparison a type test is
		// the call on ONE side; what stands on the other is the predicate road's business, and listing
		// the shapes it accepts here would be that list written twice.
		//
		// 🛑 It WAS written twice — "VALUETYPE on one side AND a TYPE(...) call on the other" — and the
		// day the fold learned to take a type from a &parameter, this half went on routing that
		// sentence down the flat road, which has never heard of the fold: `VALUETYPE(x) = &Kind` was
		// refused with "VALUETYPE cannot be used as a computed value here", about a query the tier one
		// call away had just been taught to answer (2026-09-06).
		auto isValueTypeCall = [](const ibQueryAstExprPtr& side) {
			return side && side->m_kind == ibQueryAstExprKind::ScalarCall
			            && side->m_scalar == ibQueryScalarFn::ValueType;
		};
		return !(isValueTypeCall(e.m_lhs) || isValueTypeCall(e.m_rhs));
	}
	// …of a FIELD: a constant on the left is the tree's to compare (BuildWherePredicate, figureOf).
	case ibQueryAstExprKind::Like:
	case ibQueryAstExprKind::Between: return !e.m_negated && !IsConstantSide(*e.m_lhs);
	// `x REFS Document.Order` is a predicate of its own — the flat road carries conditions, not kinds,
	// so it goes with Not / In / IsNull down the road that has one.
	default:                       return false;   // Not / In / IsNull / Refs
	}
}

// Build an L3 computed-column expression (ibQueryColumnExpr) from an AST expression — arithmetic, CASE,
// a plain column, a literal, or a &parameter. The provider lowers it to the L2 IR and projects it AS an
// alias. Plain columns only (no dot-walk inside a computed expression yet). Single source.
// ⭐⭐ `SUM(x) OVER (Item ORDER BY Date)` — the AST's windowed call, as an L3 expression. RANK and RECORDAUTONUMBER come here too:
// they fold nothing, and that is carried by the absence of an argument.
//
// ⭐⭐ THE ROWS IT LOOKS AT ARE ANSWERED BY THE ORDER, because that is SQL's own rule and the server obeys it whatever is decided
// here. With no order it is all of them — the denominator of a share. With one it is every row through this one AND those that
// stand beside it in that order: three movements of one period are one period's worth of stock, in whatever order they were entered.
//
// 🛑 Deciding "all of them" for both was one query giving two numbers by the road it took: a running total over a joined source
// read 90 on every row while the same window over a single table read 19, 40, 63, 90 — the single table went to the server, which
// applied its own default, and the join was folded here, which applied this one (measured 2026-09-06).
ibQueryColumnExprPtr BuildWindowExprFromAst(const std::vector<ibSourceBinding>& sources,
                                            const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	RefuseIfQueryStackLow(e.m_line, e.m_col);
	std::vector<ibQueryColumnExprPtr> partition;
	std::vector<std::pair<ibQueryColumnExprPtr, bool>> order;
	ibQueryWindowFrame frame = ibQueryWindowFrame::Whole;
	if (e.m_over) {
		for (const ibQueryAstExprPtr& key : e.m_over->m_partitionBy)
			if (key) partition.push_back(BuildColumnExprFromAst(sources, *key, params));
		for (const ibQueryOrderItem& key : e.m_over->m_orderBy)
			if (key.m_expr) order.emplace_back(BuildColumnExprFromAst(sources, *key.m_expr, params), key.m_ascending);
		frame = order.empty() ? ibQueryWindowFrame::Whole : ibQueryWindowFrame::Range;
	}
	// The input, where there is one. `COUNT(*)` and a row's place have none.
	ibQueryColumnExprPtr arg;
	if (!e.m_star && e.m_arg && !ibIsRankingKeyword(e.m_func))
		arg = BuildColumnExprFromAst(sources, *e.m_arg, params);

	return ibQueryColumnExpr::WindowAgg(WindowFnOf(e.m_func), std::move(arg), std::move(partition),
	                                    std::move(order), frame);
}

// The calendar WORD an argument names — `Month`, `Day`, `Quarter`. It arrives as an ordinary Column
// node holding one segment, because that is what it looks like to a parser that was deliberately not
// taught these words (queryKeywords.h says why). Read here, against the one vocabulary the language
// has for calendar units, so `Turnovers(&A, &B, Month)` and `BEGINOFPERIOD(x, Month)` cannot come to
// mean different things by the same word.
ibTotalsPeriod ReadUnitArgument(const ibQueryAstExpr& call, size_t index, const ibString& what)
{
	if (index >= call.m_args.size() || !call.m_args[index])
		ThrowQueryException(call.m_line, call.m_col, ibString::Format(
			_("%s needs a period: Second, Minute, Hour, Day, Week, Month, Quarter, HalfYear or Year"), what));

	const ibQueryAstExpr& arg = *call.m_args[index];
	ibTotalsPeriod unit = ibTotalsPeriod::Month;
	if (arg.m_kind != ibQueryAstExprKind::Column || arg.m_path.size() != 1 || !ibReadPeriodUnit(arg.m_path.front(), unit))
		ThrowQueryException(arg.m_line, arg.m_col, ibString::Format(
			_("'%s' is not a period. %s takes one of: Second, Minute, Hour, Day, Week, Month, Quarter, HalfYear, Year"),
			arg.m_path.empty() ? ibString() : arg.m_path.front(), what));
	return unit;
}

// …and a unit to MOVE a date by or to COUNT in.
// ⚠ TENDAYS IS A BUCKET, NOT A LENGTH — its third one runs to the end of the month, so "one
// ten-day later" names nothing. Refused HERE, once, rather than left to each dialect to be
// missing from: a unit the engine silently substituted would be a wrong date that still runs.
// A date has a bucket it lies in, though, and BEGINOFPERIOD answers it — every dialect does: refused there too, a
// register's turnovers with `Auto` could not be read by `SELECT *`, whose fields list the ten days (2026-12-23).
ibTotalsPeriod ReadLengthArgument(const ibQueryAstExpr& call, size_t index, const ibString& what)
{
	const ibTotalsPeriod unit = ReadUnitArgument(call, index, what);
	if (unit == ibTotalsPeriod::TenDays)
		ThrowQueryException(call.m_args[index]->m_line, call.m_args[index]->m_col, ibString::Format(
			_("TenDays cannot be moved by or counted in: its last bucket is not ten days long. %s takes a unit of fixed meaning"), what));
	return unit;
}

// The same word read as a PART of a date — `YEAR(x)` and its nine companions. A separate mapping
// from the unit above for the reason the two enums are separate: truncating to a month answers with
// a date, taking the month answers with 9.
bool ReadDatePartOf(ibQueryScalarFn fn, ibDatePart& part)
{
	switch (fn) {
	case ibQueryScalarFn::Year:      part = ibDatePart::Year;      return true;
	case ibQueryScalarFn::Quarter:   part = ibDatePart::Quarter;   return true;
	case ibQueryScalarFn::Month:     part = ibDatePart::Month;     return true;
	case ibQueryScalarFn::DayOfYear: part = ibDatePart::DayOfYear; return true;
	case ibQueryScalarFn::Day:       part = ibDatePart::Day;       return true;
	case ibQueryScalarFn::Week:      part = ibDatePart::Week;      return true;
	case ibQueryScalarFn::WeekDay:   part = ibDatePart::WeekDay;   return true;
	case ibQueryScalarFn::Hour:      part = ibDatePart::Hour;      return true;
	case ibQueryScalarFn::Minute:    part = ibDatePart::Minute;    return true;
	case ibQueryScalarFn::Second:    part = ibDatePart::Second;    return true;
	default:                                                       return false;
	}
}

// The value a question is put to (PRESENTATION, VALUETYPE, a CAST) may be a WALK — see ibValueAskWalk: its leaf
// stands in the tree, and the walk is left for the projection to bring into the row.
ibQueryColumnExprPtr AskedOfValue(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& a,
                                  const std::map<ibString, ibValue>& params)
{
	if (t_valueAskWalks != nullptr && a.m_kind == ibQueryAstExprKind::Column
	    && (a.m_path.size() > 1 || (a.m_arg && a.m_arg->m_kind == ibQueryAstExprKind::Cast))) {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, a);
		if (cols.size() > 1) {
			t_valueAskWalks->push_back({ cols.back(), cols, &a });
			return ibQueryColumnExpr::Col(cols.back());
		}
	}
	return BuildColumnExprFromAst(sources, a, params);
}

ibQueryColumnExprPtr BuildScalarCallFromAst(const std::vector<ibSourceBinding>& sources,
                                            const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	const ibString word = ibQueryScalarFnText(e.m_scalar);
	auto arg = [&](size_t i) {
		return BuildColumnExprFromAst(sources, *e.m_args[i], params);
	};
	auto askedOf = [&]() { return AskedOfValue(sources, *e.m_args[0], params); };

	ibDatePart part = ibDatePart::Year;
	if (ReadDatePartOf(e.m_scalar, part))
		return ibQueryColumnExpr::DatePart(arg(0), part);

	switch (e.m_scalar) {
	case ibQueryScalarFn::BeginOfPeriod:
		return ibQueryColumnExpr::PeriodTrunc(arg(0), ReadUnitArgument(e, 1, word));
	case ibQueryScalarFn::EndOfPeriod:
		return ibQueryColumnExpr::PeriodEnd(arg(0), ReadLengthArgument(e, 1, word));
	case ibQueryScalarFn::DateAdd:
		// DATEADD(<date>, <unit>, <count>) — the unit is named SECOND, as a person says it: "add to
		// this date, in months, three".
		return ibQueryColumnExpr::DateAdd(arg(0), ReadLengthArgument(e, 1, word), arg(2));
	case ibQueryScalarFn::DateDiff:
		// DATEDIFF(<from>, <to>, <unit>) — the unit is LAST here, and that difference is exactly why
		// the position is asked of the table rather than assumed.
		return ibQueryColumnExpr::DateDiff(arg(0), arg(1), ReadLengthArgument(e, 2, word));
	case ibQueryScalarFn::Substring:
		return ibQueryColumnExpr::Substring(arg(0), arg(1), arg(2));

	// ⭐⭐ THE THREE QUESTIONS PUT TO THE VALUE — one node, three askings.
	//
	// `PRESENTATION(x)` is what the METATYPE says the value shows, and it says it off the LOADED
	// object (GenerateDataDesc). There is no set of "presentation fields" in the metadata to project
	// and no SQL that could assemble one — which is why this is not a gap in the dialects but a
	// question that belongs on our side of the wire. `VALUETYPE(x)` is the same shape: the type is
	// carried by the value, not stored beside it.
	//
	// So the input column is projected as usual and the question is put to the value that came back
	// (ibDataQueryResult::SetComputedOverRow). `REFPRESENTATION` is the reference-only spelling of
	// the first — one answer, because a value that is not a reference shows itself either way.
	case ibQueryScalarFn::Presentation:
		return ibQueryColumnExpr::ValueAsk(askedOf(), ibQueryValueAsk::Presentation);
	case ibQueryScalarFn::RefPresentation:
		return ibQueryColumnExpr::ValueAsk(askedOf(), ibQueryValueAsk::RefPresentation);
	case ibQueryScalarFn::ValueType:
		return ibQueryColumnExpr::ValueAsk(askedOf(), ibQueryValueAsk::ValueType);

	// ⭐ DATETIME(y, m, d[, h, mi, s]) IS A LITERAL, not a call: every argument is a constant by
	// construction, so it is folded HERE and travels as the date it denotes. An engine asked to build
	// a date out of six numbers per row would be doing work for a value that never varies.
	case ibQueryScalarFn::DateTime: {
		int parts[6] = { 0, 1, 1, 0, 0, 0 };
		for (size_t i = 0; i < e.m_args.size() && i < 6; ++i) {
			const ibQueryAstExpr& a = *e.m_args[i];
			const ibValue v = (a.m_kind == ibQueryAstExprKind::Literal || a.m_kind == ibQueryAstExprKind::Param
			                || a.m_kind == ibQueryAstExprKind::Value)
				? EvalValue(a, params) : ibValue();
			if (v.GetType() != ibValueTypes::TYPE_NUMBER)   // …a zero is one: midnight is `0, 0, 0`
				ThrowQueryException(a.m_line, a.m_col,
					_("DATETIME builds a date out of CONSTANTS: give it numbers or parameters, not fields"));
			parts[i] = static_cast<int>(v.GetNumber().ToInt());
		}
		return ibQueryColumnExpr::Const(DateTimeOfParts(parts, e));
	}

	default:
		// The type tests, PRESENTATION and GROUPING are answered elsewhere (or not yet at all) — say
		// which call it was rather than "unsupported expression", so the reader knows what to look up.
		ThrowQueryException(e.m_line, e.m_col, ibString::Format(
			_("%s cannot be used as a computed value here"), word));
		return nullptr;
	}
}

ibQueryColumnExprPtr BuildColumnExprFromAst(const std::vector<ibSourceBinding>& sources,
                                            const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	RefuseIfQueryStackLow(e.m_line, e.m_col);
	switch (e.m_kind) {
	case ibQueryAstExprKind::Column: {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, e);
		if (cols.size() != 1)
			ThrowQueryException(e.m_line, e.m_col, _("a computed expression takes plain columns (no dot-walk)"));
		return ibQueryColumnExpr::Col(cols[0]);
	}
	case ibQueryAstExprKind::Literal:
		return ibQueryColumnExpr::Const(ibValue(e.m_literal));
	case ibQueryAstExprKind::Param:
	case ibQueryAstExprKind::Value:   // value(...) resolves to a constant, exactly like a &parameter
		return ibQueryColumnExpr::Const(EvalValue(e, params));

	case ibQueryAstExprKind::Arith: {
		// A '+' that answers a string is concatenation. The one typing says so, the same that types
		// the output (TypeOfExpr); nothing downstream guesses it again.
		const auto concat = [&]() {
			const ibTypeDescription t = TypeOfExpr(sources, e, params);
			return t.GetClsidCount() == 1 && t.ContainType(ibValueTypes::TYPE_STRING);
		};
		const ibQueryColumnArithOp op =
			e.m_arith == ibQueryArithOp::Add ? (concat() ? ibQueryColumnArithOp::Concat : ibQueryColumnArithOp::Add)
			: e.m_arith == ibQueryArithOp::Sub ? ibQueryColumnArithOp::Sub
			: e.m_arith == ibQueryArithOp::Mul ? ibQueryColumnArithOp::Mul
			: e.m_arith == ibQueryArithOp::Div ? ibQueryColumnArithOp::Div
			                                   : ibQueryColumnArithOp::Mod;
		return ibQueryColumnExpr::Arith(op, BuildColumnExprFromAst(sources, *e.m_lhs, params),
		                                    BuildColumnExprFromAst(sources, *e.m_rhs, params));
	}

	case ibQueryAstExprKind::Case: {
		auto c = std::make_shared<ibQueryColumnExpr>();
		c->m_kind = ibQueryColumnExprKind::Case;
		for (const auto& wt : e.m_cases)   // …answered by whoever evaluates the expression (ibHierarchyAnswer::Here)
			c->m_cases.emplace_back(BuildWherePredicate(sources, *wt.first, params, /*allowDotWalk*/false, ibHierarchyAnswer::Here),
			                        BuildColumnExprFromAst(sources, *wt.second, params));
		if (e.m_else)
			c->m_else = BuildColumnExprFromAst(sources, *e.m_else, params);
		return c;
	}

	// ⭐ A CONDITION AS A VALUE is the CASE that says so: TRUE where it holds, FALSE where its negation
	// does — and neither where a NULL operand leaves it UNKNOWN, so the value is NULL there exactly as the
	// server's own boolean would be. Built through the WHERE builder, the one reading of a condition; twice,
	// so the two arms share no node a later pass might rewrite under the other.
	case ibQueryAstExprKind::Compare:
	case ibQueryAstExprKind::Logical:
	case ibQueryAstExprKind::Not:
	case ibQueryAstExprKind::Like:
	case ibQueryAstExprKind::In:
	case ibQueryAstExprKind::Between:
	case ibQueryAstExprKind::IsNull:
	case ibQueryAstExprKind::Refs: {
		auto c = std::make_shared<ibQueryColumnExpr>();
		c->m_kind = ibQueryColumnExprKind::Case;
		c->m_cases.emplace_back(BuildWherePredicate(sources, e, params, /*allowDotWalk*/false, ibHierarchyAnswer::Here),
		                        ibQueryColumnExpr::Const(ibValue(true)));
		c->m_cases.emplace_back(ibQueryPredicate::Not(BuildWherePredicate(sources, e, params, /*allowDotWalk*/false, ibHierarchyAnswer::Here)),
		                        ibQueryColumnExpr::Const(ibValue(false)));
		return c;
	}

	// ⭐ THE SCALAR CALLS — read here rather than in the parser, because THIS is where a word can be
	// checked against the application and refused with the position it was written at. The unit of
	// a period call arrives as an ordinary name (`Month`), and it is looked up in the SAME vocabulary
	// the virtual tables read their periodicity from: one list of calendar words for the language,
	// not one per place that needed one.
	case ibQueryAstExprKind::ScalarCall:
		return BuildScalarCallFromAst(sources, e, params);

	// ⭐ A CAST STANDING AS A VALUE — the fourth question put to the value (ibValueAsType): answered over the row
	// that came back, by both roads alike, with its input projected like PRESENTATION's.
	//
	// ⭐⭐ …EXCEPT A STRING FIELD BROUGHT TO A LENGTH, WHICH IS CUT, NOT ASKED (Max, 2026-11-10: "CAST(a string AS
	// String(n)) is there to cut the string"). Its first n characters are a reading the engine computes —
	// SUBSTRING(x, 1, n), a string of n (the provider's Substring) — so a string of no limit is compared, ordered and
	// grouped by the server (CheckUnlimitedStringsAreCast), not over every row read back. A walk is a plain field here, read
	// one level down (ibQueryRewrite: ComputesThroughAWalk); a value of any other type stays the question it was.
	case ibQueryAstExprKind::Cast: {
		if (!e.m_arg)
			ThrowQueryException(e.m_line, e.m_col, _("CAST takes the value it brings to a type"));
		const ibTypeDescription type = CastTargetType(e);
		if (type.GetClsidCount() == 1 && type.ContainType(ibValueTypes::TYPE_STRING) && type.GetLength() > 0
		    && e.m_arg->m_kind == ibQueryAstExprKind::Column && !e.m_arg->m_arg) {
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, *e.m_arg);
			const std::shared_ptr<const ibBackendQueryColumn> held = cols.size() == 1 ? cols.front() : nullptr;
			if (held != nullptr && held->GetTypeDesc().GetClsidCount() == 1 && held->GetTypeDesc().ContainType(ibValueTypes::TYPE_STRING))
				return ibQueryColumnExpr::Substring(BuildColumnExprFromAst(sources, *e.m_arg, params),
					ibQueryColumnExpr::Const(ibValue(ibNumber(1))), ibQueryColumnExpr::Const(ibValue(ibNumber(static_cast<int>(type.GetLength())))));
		}
		return ibQueryColumnExpr::AsType(AskedOfValue(sources, *e.m_arg, params), type);
	}

	// ⭐⭐ A FOLD INSIDE AN EXPRESSION — declared as the aggregate it is, and referred to by name.
	//
	// `ISNULL(MIN(B.Period), &Till)`, `DATEDIFF(a, MIN(b), Day)`, `MAX(x) * 2`: the call folds rows,
	// so it cannot be evaluated per row like everything else in this builder. It is REGISTERED
	// instead — the same `Aggregate` verb a bare `MIN(x) AS m` uses — and what stands in the tree is
	// a reference to the name it will be published under. The expression is then evaluated after the
	// fold, over the group row. Nothing about folding changes; the expression simply reads its result.
	//
	// Only where a sink is armed (a projection that has somewhere to attach the finished expression).
	// Elsewhere this falls through and is refused in the words it always was.
	case ibQueryAstExprKind::Func:
		if (t_aggregateSink != nullptr && t_aggregateSink->m_declared != nullptr) {
			const auto declared = t_aggregateSink->m_declared->find(&e);
			if (declared != t_aggregateSink->m_declared->end())
				return ibQueryColumnExpr::OutputRef(declared->second);
		}
		if (t_aggregateSink != nullptr && t_aggregateSink->m_builder != nullptr
		    && ibIsAggregateKeyword(e.m_func) && !e.m_over) {
			const ibString aggAlias = ibString::Format(ibT("_agg%d"), (*t_aggregateSink->m_seq)++);
			ibDataQueryBuilder& ab = *t_aggregateSink->m_builder;
			if (e.m_star)
				ab.Aggregate(AggFn(e.m_func), std::shared_ptr<const ibBackendQueryColumn>(), aggAlias, e.m_distinctArg);
			else if (e.m_arg && IsComputedExprAst(*e.m_arg))
				ab.Aggregate(AggFn(e.m_func), BuildColumnExprFromAst(sources, *e.m_arg, params), aggAlias, e.m_distinctArg);
			else if (e.m_arg && e.m_arg->m_kind != ibQueryAstExprKind::Column)
				ab.Aggregate(AggFn(e.m_func), BuildColumnExprFromAst(sources, *e.m_arg, params), aggAlias, e.m_distinctArg);
			else {
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> argCols = ResolvePath(sources, *e.m_arg);
				if (argCols.empty())
					ThrowQueryException(e.m_line, e.m_col,
						_("%s() has nothing to fold - that argument resolves to no column of the "
						  "tables this query reads."), e.m_func);
				ab.Aggregate(AggFn(e.m_func), argCols, aggAlias, e.m_distinctArg);
			}
			return ibQueryColumnExpr::OutputRef(aggAlias);
		}
		// Named, like the WHERE one: the author's own fragment, not just the category it fell into.
		ThrowQueryException(e.m_line, e.m_col,
			ibString::Format(_("unsupported expression in a computed column: %s"), ibRenderQueryExpr(e)));
		return nullptr;

	default:
		ThrowQueryException(e.m_line, e.m_col,
			ibString::Format(_("unsupported expression in a computed column: %s"), ibRenderQueryExpr(e)));
		return nullptr;
	}
}

// How far apart two NAMED QUERIES' column blocks stand (DeclareNamedResultAsCte). Wide enough that
// a named query's whole output fits inside its own block; the blocks are numbered from the RUN's
// source count, so they restart with every execution instead of climbing forever.
const ibQueryId kCteColumnStride = 4096;

// ⭐⭐ A HANDLE ON A PROJECTION READS THE STATEMENT'S SPELLING. What `b.SelectExpr(expr, alias)` projects
// is written into the SQL as ibSqlAliasOf(alias) — `out_Twice` — and a raw column reads the result set by
// its own physical name. Named after the bare alias, the handle asked for a field the statement never
// had: "Field 'Twice' not found in the resultset" for every computed measure (`TOTALS SUM(Twice)` over
// `A.Days * 2 AS Twice`), every second aggregate over one column (`SUM(Days), COUNT(Days)` — its repeat
// is projected as `agg<N>`) and every windowed receiver, since the prefix arrived (2026-09-02). Found by
// the payroll demo on 2026-09-10, where reports declaring one resource twice came back empty; the
// composer's own reports had kept working only because they read such a field as a COLUMN of the
// nested author query. The RAM road reads a column by its id, so the spelling asks nothing of it.
std::shared_ptr<ibSyntheticScalarColumn> ProjectionHandle(const ibString& alias, ibQueryId id,
	ibBackendColumnRawDB::RawType type = ibBackendColumnRawDB::RawType::Number)
{
	return std::make_shared<ibSyntheticScalarColumn>(ibSqlAliasOf(alias), id, type);
}

// ⭐ AN OUTPUT COLUMN THAT IS A COLUMN. Name, TYPE (whole, reference and all) and an id of its own.
//
// A query's output used to be a column only when a real source column stood behind it. Everything
// read BY ALIAS — a dot-walk, an aggregate, a computed expression, any projection of a JOIN — had a
// null m_col, and a null column is nobody:
//
//   * the list's fetch keys each row's values BY COLUMN ID (listFetchDriver) and skipped them, so
//     the values never arrived;
//   * a form could see the field in the source explorer and not bind to it, because there was no id
//     to bind (Max: "I cannot use such elements on a form");
//   * where a foreign column WAS borrowed for the id, the binding pointed at another table's
//     attribute — right-looking and wrong;
//   * and a temp table built from such a schema had columns with no type (the hop had nothing to
//     walk into).
//
// So every output column gets one, minted here, held by the schema (ibQueryOutputColumn::m_col) so it
// outlives the door that made it — the schema travels with the selection. Unlike the scalar synthetic
// above it carries a full ibTypeDescription, because an output can perfectly well BE a reference.
class ibSyntheticOutputColumn : public ibBackendQueryColumn
{
public:
	// Takes the ORDINARY id the door minted and stamps its own kind on it inside — exactly the way a
	// clsid separates a reference from an object from a manager (clsid.h). The caller hands a plain
	// number and knows nothing about the layout; the class is what knows which kind it is.
	// `available` — whether what it is computed from may be shown (IsExprAvailable), taken when it is minted.
	// `metaData` — the application whose values it holds (GetMetaData), the query's.
	ibSyntheticOutputColumn(const ibString& name, const ibTypeDescription& type, ibQueryId id, const ibMetaData* metaData,
	                        bool available = true)
		: m_name(name), m_type(type), m_id(SyntheticId(SyntheticKind::Output, id)), m_metaData(metaData), m_available(available) {}

	ibString           GetName()         const override { return m_name; }
	ibString           GetPhysicalName() const override { return m_name; }
	ibTypeDescription& GetTypeDesc()     const override { return m_type; }   // the interface hands back a non-const ref
	ibQueryId           GetColumnId()     const override { return m_id; }
	// COMPUTED: it exists in the result and nowhere else — minted for an output that has no column
	// behind it, and read back by its alias.
	Kind               GetColumnKind()   const override { return Kind::Computed; }
	bool               IsAvailable()     const override { return m_available; }
	const ibMetaData*  GetMetaData()     const override { return m_metaData; }

private:
	ibString                  m_name;
	mutable ibTypeDescription m_type;   // mutable: GetTypeDesc() is const and returns a non-const ref
	ibQueryId                  m_id;
	const ibMetaData*         m_metaData;
	bool                      m_available;
};

// ⭐ WHETHER A COMPUTED OUTPUT MAY BE SHOWN — every column it reads, every hop of every walk, available in this
// base (feature options, ibBackendQueryColumn::IsAvailable). One of them taken away and the result goes with
// it: a value computed from a hidden field would show that field under another name. A name this select does not
// resolve is not this question — the lowering refuses it on its own terms.
bool IsExprAvailable(const std::vector<ibSourceBinding>& sources, const ibQueryAstExprPtr& e)
{
	std::vector<ibQueryAstExprPtr> columns;
	CollectColumns(e, columns);
	for (const ibQueryAstExprPtr& column : columns) {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> path;
		try { path = ResolvePath(sources, *column); }
		catch (const ibCoreException&) { continue; }
		if (!ibIsWalkAvailable(path))
			return false;
	}
	return true;
}

// ⭐ A NUMBER WHOSE SCALE NOBODY CAN STATE — precision 0, the type system's "no limit": nothing is rounded to
// it (valueType.cpp) and it is shown with the digits it has. What arithmetic and an average answer with. A bare
// Number(10,0) claims a scale of none, and a report written through the type would show `1500.5` as `1501`.
static ibTypeDescription UnboundedNumber()
{
	return ibTypeDescription(g_valueNumberCLSID, ibTypeDescription::ibTypeData(0, 0));
}

// …and a text of no limit: nothing is cut to it.
static ibTypeDescription UnboundedString()
{
	return ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(0)));
}

// ⭐ THE TYPE THAT HOLDS A VALUE — its class's, with the qualifiers wide enough for the value itself. A class alone is a
// String(10) and a Number(10, 0): a column of a literal or a parameter cut a text to ten characters, read 1.75 as 2 and
// 12345678901234 as -9999999999, with nothing said (#1031).
ibTypeDescription TypeOfValue(const ibValue& value)
{
	if (value.GetType() == ibValueTypes::TYPE_EMPTY)
		return ibTypeDescription();   // UNDEFINED is no type: what a value holds when nobody put anything in it
	const ibTypeDescription type(value.GetClassType());
	if (value.GetType() == ibValueTypes::TYPE_STRING) {
		const size_t length = value.GetString().length();
		return length <= type.GetStringQualifier().m_length ? type
			: ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(length <= ibQualifierString::kMaxLength ? length : 0)));
	}
	if (value.GetType() == ibValueTypes::TYPE_NUMBER) {
		const ibString text = value.GetNumber().Abs().ToString();
		const size_t point = text.find(ibT('.'));
		const size_t end = point == ibString::npos ? text.length() : text.find_last_not_of(ibT('0')) + 1;
		const size_t whole = std::min(point, text.length()), scale = end > whole ? end - whole - 1 : 0;
		return whole + scale > static_cast<size_t>(ibQualifierNumber::kMaxPrecision) ? UnboundedNumber()
			: type.Union(ibTypeDescription(g_valueNumberCLSID,
				ibTypeDescription::ibTypeData(static_cast<unsigned char>(whole + scale), static_cast<unsigned char>(scale))));
	}
	return type;
}

// …and the one that holds two texts put together: no limit where either has none, or no type.
static ibTypeDescription TypeOfConcat(const ibTypeDescription& a, const ibTypeDescription& b)
{
	const int la = a.GetStringQualifier().m_length, lb = b.GetStringQualifier().m_length;
	return a.GetClsidCount() == 0 || b.GetClsidCount() == 0 || la == 0 || lb == 0 || la + lb > ibQualifierString::kMaxLength ? UnboundedString()
		: ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(la + lb)));
}

// ⭐ WHAT A FOLD ANSWERS WITH, given what it folds — asked alike by a SELECT's aggregate (TypeOfExpr) and a
// TOTALS resource. A SUM is in the units of what it adds up (kopecks summed are kopecks), MIN / MAX are one of
// the values they compared, COUNT counts. An AVERAGE divides, and no scale holds for a quotient.
static ibTypeDescription TypeOfFold(ibQueryKeyword func, const ibTypeDescription& argType)
{
	switch (func) {
	case ibQueryKeyword::Count:
	case ibQueryKeyword::RecordAutoNumber:   // a place among the rows is a count of them
	case ibQueryKeyword::Rank:
		return ibTypeDescription(g_valueNumberCLSID);
	case ibQueryKeyword::Sum:
		return argType.GetClsidCount() == 1 && argType.ContainType(ibValueTypes::TYPE_NUMBER)
			? argType : UnboundedNumber();
	case ibQueryKeyword::Avg:
		return UnboundedNumber();
	case ibQueryKeyword::Min:
	case ibQueryKeyword::Max:
		return argType;
	default:
		return ibTypeDescription();
	}
}

// ⭐ WHAT A COMPUTED OUTPUT HOLDS — the type an expression ANSWERS WITH.
//
// A column brings its type with it; an expression has to be asked. Nobody was asking, so every
// computed output went out untyped, and untyped is not a small gap: the CTE publishes this type to
// whoever selects from it, and the value codec has nothing else to read the field back BY — a
// computed output is one field with no `_TYPE` beside it, so an untyped one degrades to an empty
// cell (Max, 2026-08-24: a constant is a legitimate grouping key, and so is a CASE).
//
// The rule is one line long: ANSWER ONLY WHERE THE ANSWER IS CERTAIN. A type that is merely
// plausible is worse than none — the empty description keeps the old road, a wrong one is read as
// a value nobody vouched for. So mixed arithmetic, disagreeing CASE arms and everything not listed
// return {} on purpose.
static ibTypeDescription TypeOfExpr(const std::vector<ibSourceBinding>& sources,
	const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	const ibTypeDescription number(g_valueNumberCLSID);

	switch (e.m_kind) {
	case ibQueryAstExprKind::Literal:
	case ibQueryAstExprKind::Value:
	case ibQueryAstExprKind::Param: {
		// Resolved right here — the value knows what it is (a number, a string, an empty reference),
		// because the lexer typed it on the way in (SetNumber / SetString / SetDate, queryLexer.cpp).
		// UNDEFINED written is a value of its own type, as NULL is, and laid out as its tag (ExprSpreadColumn); a parameter
		// not given yet says nothing.
		const ibValue value = EvalValue(e, params);
		return e.m_kind == ibQueryAstExprKind::Literal && value.GetType() == ibValueTypes::TYPE_EMPTY
			? ibTypeDescription(g_valueUndefinedCLSID) : TypeOfValue(value);
	}

	case ibQueryAstExprKind::Column: {
		// The LEAF of the path is what the output holds — the same answer the projection branches give.
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, e);
		return cols.empty() ? ibTypeDescription() : cols.back()->GetTypeValueDesc();
	}

	case ibQueryAstExprKind::Arith: {
		if (!e.m_lhs || !e.m_rhs)
			return ibTypeDescription();
		const ibTypeDescription l = TypeOfExpr(sources, *e.m_lhs, params);
		const ibTypeDescription r = TypeOfExpr(sources, *e.m_rhs, params);
		const bool lNum = l.GetClsidCount() == 1 && l.ContainType(ibValueTypes::TYPE_NUMBER);
		const bool rNum = r.GetClsidCount() == 1 && r.ContainType(ibValueTypes::TYPE_NUMBER);
		if (lNum && rNum)
			return UnboundedNumber();
		// A date SHIFTED by a number is still a date; a date TIMES anything is not a date, and two
		// dates subtracted are not one either — neither is claimed here.
		const bool shift = e.m_arith == ibQueryArithOp::Add || e.m_arith == ibQueryArithOp::Sub;
		if (shift && l.GetClsidCount() == 1 && l.ContainType(ibValueTypes::TYPE_DATE) && rNum)
			return l;
		// A string added to a string is a string. One side may be untyped (a carried column this
		// select cannot see); a number or a date on either side is not concatenation, and stays
		// unclaimed the way mixed arithmetic always has.
		const bool lStr = l.GetClsidCount() == 1 && l.ContainType(ibValueTypes::TYPE_STRING);
		const bool rStr = r.GetClsidCount() == 1 && r.ContainType(ibValueTypes::TYPE_STRING);
		if (e.m_arith == ibQueryArithOp::Add && (lStr || rStr)
		    && (lStr || l.GetClsidCount() == 0) && (rStr || r.GetClsidCount() == 0))
			return TypeOfConcat(l, r);
		return ibTypeDescription();
	}

	case ibQueryAstExprKind::Case: {
		// The arms ARE the output: it holds the values of them all (Union); one that nothing types leaves it untyped. Arms of
		// two types were left untyped as well, and a union read in memory took that for a branch that gives no value: typed by
		// the next one alone, it lost every value of the CASE (2026-12-29).
		ibTypeDescription held;
		bool typed = true;
		auto fold = [&](const ibQueryAstExprPtr& arm) {
			if (!arm)
				return;
			const ibTypeDescription t = TypeOfExpr(sources, *arm, params);
			typed = typed && t.GetClsidCount() > 0;
			held = held.Union(t);
		};
		for (const std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>& c : e.m_cases)
			fold(c.second);
		fold(e.m_else);
		return typed ? held : ibTypeDescription();
	}

	case ibQueryAstExprKind::Func:
		return TypeOfFold(e.m_func, e.m_arg ? TypeOfExpr(sources, *e.m_arg, params) : ibTypeDescription());

	// A CAST says its type — that is what it is written for.
	case ibQueryAstExprKind::Cast:
		return CastTargetType(e);

	// A condition asked for its value answers with a Boolean — certain from its kind alone.
	case ibQueryAstExprKind::Compare:
	case ibQueryAstExprKind::Logical:
	case ibQueryAstExprKind::Not:
	case ibQueryAstExprKind::Like:
	case ibQueryAstExprKind::In:
	case ibQueryAstExprKind::Between:
	case ibQueryAstExprKind::IsNull:
	case ibQueryAstExprKind::Refs:
		return ibTypeDescription(g_valueBooleanCLSID);

	case ibQueryAstExprKind::ScalarCall: {
		// 🛑 THE CALLS WERE NOT HERE, so every one of them went out untyped: `MONTH(Date)`,
		// `DATEDIFF(a, b, Day)`, and `DATEDIFF(…) + 1` with them (the arithmetic above needs both sides
		// typed). The statement road did not mind; a report did — the composer reads its author's query
		// as a nested source, the nested source is declared as a CTE, and the untyped field came back as
		// an empty cell: a timesheet of zeros over days the query plainly counted (payroll demo,
		// 2026-09-10). Each answer below is certain from the call alone.
		ibDatePart part = ibDatePart::Year;
		if (ReadDatePartOf(e.m_scalar, part))
			return number;   // a part of a date is a number: the month is 9
		const ibTypeDescription date(g_valueDateCLSID);
		// A date moved or truncated keeps the argument's own date type (its qualifiers included) when it
		// has one; a DATEDIFF counts.
		const auto dateOfFirst = [&]() {
			const ibTypeDescription t = e.m_args.empty() || !e.m_args.front()
				? ibTypeDescription() : TypeOfExpr(sources, *e.m_args.front(), params);
			return t.GetClsidCount() == 1 && t.ContainType(ibValueTypes::TYPE_DATE) ? t : date;
		};
		switch (e.m_scalar) {
		case ibQueryScalarFn::DateDiff:
			return number;
		case ibQueryScalarFn::BeginOfPeriod:
			return dateOfFirst();
		// …but the end of a day and a day moved by hours have a time, whatever they are taken of: of a field kept without one the
		// answer was cut to midnight as it was put into a table (2026-12-31).
		case ibQueryScalarFn::EndOfPeriod:
		case ibQueryScalarFn::DateAdd:
			return ibTypeDescription(g_valueDateCLSID, ibTypeDescription::ibTypeData(ibDateFractions::ibDateFractions_DateTime));
		case ibQueryScalarFn::DateTime:
			return date;
		// As many characters as it is asked for, where that is said by a constant; else as many as the text it is cut from.
		case ibQueryScalarFn::Substring: {
			const ibTypeDescription text = !e.m_args.empty() && e.m_args.front()
				? TypeOfExpr(sources, *e.m_args.front(), params) : ibTypeDescription();
			const ibValue count = e.m_args.size() > 2 && e.m_args[2] && IsConstantSide(*e.m_args[2]) ? EvalValue(*e.m_args[2], params) : ibValue();
			const std::int64_t length = count.GetType() == ibValueTypes::TYPE_NUMBER ? count.GetNumber().ToInt() : 0;
			return length > 0 && length <= ibQualifierString::kMaxLength
				? ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(length)))
				: text.GetClsidCount() == 1 && text.ContainType(ibValueTypes::TYPE_STRING) ? text : UnboundedString();
		}
		// A text shows itself; any other value shows what its type says of it, and that is a text of a field's length.
		case ibQueryScalarFn::Presentation:
		case ibQueryScalarFn::RefPresentation: {
			const ibTypeDescription shown = !e.m_args.empty() && e.m_args.front()
				? TypeOfExpr(sources, *e.m_args.front(), params) : ibTypeDescription();
			return shown.GetClsidCount() == 1 && shown.ContainType(ibValueTypes::TYPE_STRING) ? shown
				: ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(static_cast<unsigned short>(MAX_LENGTH_STRING)));
		}
		default:
			return ibTypeDescription();
		}
	}

	default:
		return ibTypeDescription();
	}
}

// ⭐⭐ THE SCHEMA OUTLIVES THE DOOR, SO IT MAY NOT POINT INTO IT.
//
// A subquery wrapper is built for ONE run and owns the columns it publishes; `subOwners` releases
// them the moment the lowering returns. The OUTPUT SCHEMA, by contrast, travels out with the
// selection and is read long afterwards — a script reading a field, a watch window in the debugger
// expanding the selection minutes later.
//
// It survived only while a nested table published its SOURCE's columns, which the metadata owns and
// which outlive everything. The day it began publishing its own output honestly — an alias, a
// dot-walk, a computed expression, all allocated by the wrapper — every such schema entry became a
// pointer into memory the allocator had already handed to somebody else. That is not a rare race:
// the first read after the query returns is already too late.
//
// Nothing the schema does needs the door, so the schema HOLDS what it names: an entry's m_col is a share
// of the very column the run read — the wrapper's own included — and lives as long as the schema does.

// ⭐⭐ THE ROWS AS THE AUTHOR SEES THEM, STANDING AS A SOURCE. Drained as `INTO` drains them (DrainIntoSnapshot): every
// output, read the way its reader reads it, numbered from 1 — and the table stands as a temp table we filled
// (ibQueryTempDataStore), read by the provider of tables in memory. The steps no engine could take over these rows
// (DISTINCT, a grouping, an order by such an output) are asked of a DOOR over that source: the lowering links the door,
// and folds, dedupes and sorts nothing itself. `cols` — that source's column for each output, in the schema's order; the
// schema is told each output is now that column, a plain cell. What DedupeOverRow, RefoldOverRow and SortOverRow stand on.
//
// 🛑 IT HAD A DRAIN OF ITS OWN, keyed by each output's SOURCE column, and two things followed (#693): an output read by its
// alias has no such column, so a fold (`SUM(a) + SUM(b) AS Q`) was left out of the table and read back as 0; and the
// schema kept asking the result with the source column, whose fields the copy read in memory does not hold, so every
// other output came back empty — the row count right, every value blank.
std::shared_ptr<const ibBackendQueryable> ReadVisibleRows(ibDataQueryResult& rows, std::vector<ibQueryOutputColumn>& schema,
                                                          std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols)
{
	ibQueryTempDataStore store;   // one table — held by its source once the store is gone
	store.Put(ibT("the finished rows"), DrainIntoSnapshot(rows, schema), {}, ibSourceMetaDataScope::Get());
	const std::shared_ptr<const ibBackendQueryable> source = store.Sources().begin()->second;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> published = source->GetQueryColumns();
	for (size_t i = 0; i < schema.size(); ++i) {
		ibQueryOutputColumn& oc = schema[i];
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : published)
			if (c->GetColumnId() == static_cast<ibQueryId>(i + 1)) {   // DrainIntoSnapshot numbers the outputs from 1
				oc.m_col = c;
				break;
			}
		cols.push_back(oc.m_col);
		oc.m_byAlias = false;
		oc.m_objectPrefix.Clear();
	}
	return source;
}

// ⭐ DISTINCT, ANSWERED WHERE THE OUTPUTS ARE. A statement whose output is a question put to the finished
// row (`VALUETYPE(x)`) cannot be deduplicated by the engine that never sees that output. So the rows are
// read as the author sees them (ReadVisibleRows) and a door over them drops the duplicates of the whole
// visible row (first one kept, order kept), `top` counting what remains.
ibDataQueryResult DedupeOverRow(ibDataQueryResult rows, std::vector<ibQueryOutputColumn>& schema, long top)
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
	const std::shared_ptr<const ibBackendQueryable> read = ReadVisibleRows(rows, schema, cols);

	ibDataQueryBuilder over;
	over.From(read).Distinct(cols);
	ibReadPageRequest page;
	page.m_count = top;   // 0 — every row
	return over.Execute(page);
}

// ⭐⭐ A GROUP KEY ANSWERED OVER THE ROW GROUPS COARSER THAN WHAT THE ENGINE WAS ASKED TO GROUP BY — so the
// groups that came back are folded once more, by what the author sees.
//
// `GROUP BY VALUETYPE(x)` cannot be put to an engine (the question is asked of the value), so the engine
// groups by x, the input. Beside `PRESENTATION(x)` that is right — a key's presentation cannot vary inside
// its own group — and for a type it is not: a type holds many values, and every value came back as a group
// of its own (measured 2026-09-17 over the ledger's analytics: 50 rows for four types).
//
// A figure folds again only where folding the folds gives the fold of the rows: SUM and COUNT add, MIN and
// MAX keep theirs. AVG, COUNT(DISTINCT), a fold inside an expression and a HAVING judged on the finer groups
// do not, and they are refused rather than answered with a number that looks right.
ibDataQueryResult RefoldOverRow(ibDataQueryResult rows, std::vector<ibQueryOutputColumn>& schema, const ibQuerySelect& ast, long top)
{
	enum class Fold { Key, Add, Min, Max };
	if (ast.m_having)
		ThrowQueryException(ast.m_having->m_line, ast.m_having->m_col,
			_("HAVING cannot stand beside a grouping answered over the finished row: the groups it would judge "
			  "are formed only after the engine has read them. Filter in an outer query instead"));

	auto projectionNamed = [&ast](const ibString& name) -> const ibQueryProjection* {
		for (const ibQueryProjection& p : ast.m_projections)
			if (p.m_expr && ibQueryOutputName(p).CmpNoCase(name) == 0)
				return &p;
		return nullptr;
	};

	// What each output is over the coarser groups — a key, or a figure folded once more.
	std::vector<ibQueryOutputColumn*> outputs;
	std::vector<Fold> folds;
	for (ibQueryOutputColumn& oc : schema) {
		Fold fold = Fold::Key;
		if (const ibQueryProjection* p = projectionNamed(oc.m_name)) {
			const ibQueryAstExpr& e = *p->m_expr;
			if (e.m_kind == ibQueryAstExprKind::Func && !e.m_over && !e.m_distinctArg
			    && (e.m_func == ibQueryKeyword::Sum || e.m_func == ibQueryKeyword::Count))
				fold = Fold::Add;
			else if (e.m_kind == ibQueryAstExprKind::Func && !e.m_over && e.m_func == ibQueryKeyword::Min)
				fold = Fold::Min;
			else if (e.m_kind == ibQueryAstExprKind::Func && !e.m_over && e.m_func == ibQueryKeyword::Max)
				fold = Fold::Max;
			else if (ibQueryMentionsAggregate(p->m_expr))
				ThrowQueryException(e.m_line, e.m_col, ibString::Format(
					_("'%s' cannot be grouped by a key answered over the finished row: only SUM, COUNT, MIN and "
					  "MAX give the same figure when groups are folded together"), oc.m_name));
		}
		outputs.push_back(&oc);
		folds.push_back(fold);
	}

	// ORDER BY was the engine's, over the finer groups — said again over these, by the outputs it names.
	std::vector<std::pair<size_t, bool>> by;   // (the output, ascending)
	for (const ibQueryOrderItem& item : ast.m_orderBy) {
		size_t named = outputs.size();
		if (item.m_expr) {
			const ibString written = ibRenderQueryExpr(*item.m_expr);
			for (size_t k = 0; k < outputs.size(); ++k) {
				const ibQueryProjection* p = projectionNamed(outputs[k]->m_name);
				if (outputs[k]->m_name.CmpNoCase(written) == 0 || (p != nullptr && ibRenderQueryExpr(*p->m_expr) == written)) {
					named = k;
					break;
				}
			}
		}
		if (named == outputs.size())
			ThrowQueryException(item.m_expr ? item.m_expr->m_line : 0, item.m_expr ? item.m_expr->m_col : 0,
				_("beside a grouping answered over the finished row, ORDER BY may name only the fields the query selects"));
		by.emplace_back(named, item.m_ascending);
	}

	// …and the groups folded once more by a door over the rows as the author sees them (ReadVisibleRows): a key is
	// its grouping, SUM and COUNT add up as a SUM, MIN and MAX keep theirs, and a figure is read back by its name, as
	// every fold's is. The groups keep the order their first row came back in; the order written and TOP follow.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
	const std::shared_ptr<const ibBackendQueryable> read = ReadVisibleRows(rows, schema, cols);

	ibDataQueryBuilder over;
	over.From(read);
	for (size_t k = 0; k < outputs.size(); ++k) {
		if (folds[k] == Fold::Key) {
			over.GroupBy(cols[k]);
			continue;
		}
		over.Aggregate(folds[k] == Fold::Add ? ibDataQueryBuilder::AggregateFn::Sum
			: folds[k] == Fold::Min ? ibDataQueryBuilder::AggregateFn::Min
			: ibDataQueryBuilder::AggregateFn::Max, cols[k], outputs[k]->m_name);
		outputs[k]->m_alias   = outputs[k]->m_name;
		outputs[k]->m_byAlias = true;
	}
	for (const std::pair<size_t, bool>& key : by) {
		if (folds[key.first] == Fold::Key)
			over.OrderBy(cols[key.first], key.second);
		else
			over.OrderByOutput(outputs[key.first]->m_name, key.second);
	}
	if (top > 0)
		over.Top(top);
	return over.SelectAggregate();
}

// (The SCHEMA holds what it names — each output's m_col is a share of the very column the run read, so the
// query dies and the schema still names the same column, same id, same type object. The RESULT keeps its
// sources: a source built for the query reaches the builder as an owning handle — From / Join / Union take a
// shared_ptr — and the builder hands that ownership to the result when it stamps it.)

// The raw read-type of a PLAIN SCALAR column (string / number / date / bool, single CLSID). Returns false
// for a reference / enum / composite leaf — those are not single-field scalars and cannot ride a synthetic
// raw column (a multi-type totals dimension is a separate feature).
bool ScalarRawType(const std::shared_ptr<const ibBackendQueryColumn>& col, ibBackendColumnRawDB::RawType& out)
{
	const ibTypeDescription& td = col->GetTypeDesc();
	if (td.GetClsidCount() != 1) return false;
	if      (td.ContainType(ibValueTypes::TYPE_STRING))  out = ibBackendColumnRawDB::RawType::String;
	else if (td.ContainType(ibValueTypes::TYPE_NUMBER))  out = ibBackendColumnRawDB::RawType::Number;
	else if (td.ContainType(ibValueTypes::TYPE_DATE))    out = ibBackendColumnRawDB::RawType::Date;
	else if (td.ContainType(ibValueTypes::TYPE_BOOLEAN)) out = ibBackendColumnRawDB::RawType::Boolean;
	else return false;
	return true;
}

// WHAT SHALL WE CALL IT — a different question from "what is it called". The name it HAS comes from
// ibQueryOutputName (one answer, one place, shared with the constructor); only where there is
// none does this invent one, which is the part that belongs to execution alone.
// WHAT TO CALL AN OUTPUT COLUMN AT EXECUTION. The proposal first — the SAME answer every host uses
// when it adds a field, so a query assembled in the constructor and one typed by hand produce the
// same column names — and only where there is no proposal does this invent one.
ibString OutputNameFor(const ibQuerySelect& select, const ibQueryProjection& p, int idx)
{
	const ibString named = ibQueryProposedName(select, p);
	if (!named.IsEmpty()) return named;

	const ibQueryAstExpr& e = *p.m_expr;
	if (e.m_kind == ibQueryAstExprKind::Func) {
		const ibString f = ibQueryKeywordText(e.m_func);
		if (e.m_star) return f + ibT("_all");
		return f + ibT("_") + (e.m_arg && !e.m_arg->m_path.empty() ? e.m_arg->m_path.back() : ibString());
	}
	return ibString::Format(ibT("col%d"), idx);
}

// ⭐ WHICH ROW OF A NESTED QUERY IS WHICH, where its reader says so by the names of its outputs (ibQuerySelect::m_rowKey).
static void StampRowKey(const ibQuerySelect& sel, const std::vector<ibQueryOutputColumn>& schema, ibDataQueryBuilder& inner)
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns;
	for (const ibQueryOutputColumn& oc : schema)
		if (std::any_of(sel.m_rowKey.begin(), sel.m_rowKey.end(), [&oc](const ibString& key) { return key.IsSameAs(oc.m_name, false); }))
			columns.push_back(oc.m_col);
	inner.RowKey(std::move(columns));
}

// ⭐ WHAT EACH OUTPUT OF A SELECT IS IN A BALANCE — stamped on the outputs once the schema is built, so whatever publishes one
// a level up (a nested query, a declaration) or describes it hands the role on: the select's own word (`<expr> ROLE OPENING
// AS Opening`), else the column's, and beside those two what follows from them.
//
// ⭐⭐ WHAT KEEPS A BALANCE APART IS ANSWERED HERE, WHERE THE BALANCE IS READ OR SAID, for only here is it known whose it is.
// A TABLE's own is kept apart by that table's keys and by nothing read beside it. A balance the SELECT says itself, naming no
// `DIMENSION`, is kept apart by the fields it reads — a number is no such field, it is a figure. Decided at the fold, by what
// came up without a word, a document's number, an amount and an analytic of the entry joined each made a key, and an
// interval's opening was the sum of its documents' (2026-12-30).
static void StampBalanceRoles(const ibQuerySelect& sel, const std::vector<ibSourceBinding>& sources, std::vector<ibQueryOutputColumn>& schema)
{
	std::vector<std::pair<ibQueryOutputColumn*, const ibQueryProjection*>> fields;   // the outputs that are a field, no word said of them
	std::vector<const ibQueryProjection*> balances;                                  // …and the balances a table says
	bool said = false, keyed = false;
	int idx = 0;
	for (const ibQueryProjection& p : sel.m_projections) {
		if (p.m_star || !p.m_expr)
			continue;
		const ibString name = OutputNameFor(sel, p, idx++);
		const auto oc = std::find_if(schema.begin(), schema.end(), [&name](const ibQueryOutputColumn& output) { return output.m_name.IsSameAs(name, false); });
		if (oc == schema.end())
			continue;
		if (p.m_roleSaid) {
			oc->m_roleSaid    = true;
			oc->m_balanceRole = p.m_role;
			oc->m_periodRank  = p.m_periodRank;
		}
		const ibBalanceRole role = oc->GetBalanceRole();
		const bool isField = p.m_expr->m_kind == ibQueryAstExprKind::Column && !p.m_expr->m_path.empty();
		keyed = keyed || role == ibBalanceRole::Dimension;
		if (role == ibBalanceRole::Opening || role == ibBalanceRole::Closing) {
			said = said || oc->m_roleSaid;
			if (!oc->m_roleSaid && isField)
				balances.push_back(&p);
		}
		else if (!oc->m_roleSaid && isField)
			fields.emplace_back(&*oc, &p);
	}
	if (!said && balances.empty())
		return;

	const auto isOf = [&sources](const ibQueryProjection& p, const ibSourceBinding& source) {
		return source.m_q != nullptr && source.m_q->ContainColumn(ResolvePath(sources, *p.m_expr).front());
	};
	for (const auto& [oc, p] : fields) {
		const ibBalanceRole role = oc->GetBalanceRole();
		if (said) {
			const ibTypeDescription& type = oc->GetTypeDesc();
			if (keyed || role != ibBalanceRole::None || ResolvePath(sources, *p->m_expr).front()->GetBalanceRole() == ibBalanceRole::Moment
			    || (type.GetClsidCount() == 1 && type.ContainType(ibValueTypes::TYPE_NUMBER)))
				continue;
			oc->m_balanceRole = ibBalanceRole::Dimension;
		}
		else {
			if (role == ibBalanceRole::None || std::any_of(sources.begin(), sources.end(), [&](const ibSourceBinding& source) {
					return isOf(*p, source) && std::any_of(balances.begin(), balances.end(), [&](const ibQueryProjection* balance) { return isOf(*balance, source); }); }))
				continue;
			oc->m_balanceRole = ibBalanceRole::None;
		}
		oc->m_roleSaid = true;
	}
}

// A source's fields as a star writes them: `T.<Field> AS <Field>`, in its order.
static void AppendFieldsOf(const ibString& alias, const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& columns,
	unsigned int line, unsigned int col, std::vector<ibQueryProjection>& projections)
{
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : columns) {
		if (c == nullptr)
			continue;
		ibQueryProjection field;
		field.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		field.m_expr->m_line = line;
		field.m_expr->m_col  = col;
		field.m_expr->m_path = alias.IsEmpty() ? std::vector<ibString>{ c->GetName() } : std::vector<ibString>{ alias, c->GetName() };
		field.m_alias = c->GetName();
		projections.push_back(std::move(field));
	}
}

// ⭐ `T.*` IS EVERY FIELD OF ONE SOURCE, IN ITS ORDER (#707) — written out here, once the sources are bound, as
// `T.<Field> AS <Field>`, so every reading after this one sees ordinary fields: the check, the fold, the totals, a
// table put away INTO. It keeps the one side of a JOIN a bare `*` cannot (`SELECT Items.* FROM Items INNER JOIN
// Catalog.Goods …`), and a table whose fields are not known when the text is written — a temporary one filled from a
// value table handed in — gives the ones it has. A source a reading cannot see into (the check's opaque one) gives
// none. Null when the select writes no star.
ibQuerySelectPtr WithStarsSpelled(const ibQuerySelect& sel, const std::vector<ibSourceBinding>& sources)
{
	if (std::none_of(sel.m_projections.begin(), sel.m_projections.end(), [](const ibQueryProjection& p) { return p.m_star; }))
		return nullptr;

	ibQuerySelectPtr spelled = std::make_shared<ibQuerySelect>(sel);
	spelled->m_projections.clear();
	for (const ibQueryProjection& p : sel.m_projections) {
		if (!p.m_star) {
			spelled->m_projections.push_back(p);
			continue;
		}
		const unsigned int line = p.m_expr ? p.m_expr->m_line : 0, col = p.m_expr ? p.m_expr->m_col : 0;
		const ibString name = p.m_expr && !p.m_expr->m_path.empty() ? p.m_expr->m_path.front() : ibString();
		const auto source = std::find_if(sources.begin(), sources.end(),
			[&name](const ibSourceBinding& s) { return s.m_alias.CmpNoCase(name) == 0; });
		if (source == sources.end())
			ThrowQueryException(line, col,
				_("'%s.*' names no table of this query: write the name or the alias it has after FROM or JOIN"), name);
		if (source->m_q != nullptr)
			AppendFieldsOf(source->m_alias, source->m_q->GetQueryColumns(), line, col, spelled->m_projections);
	}
	return spelled;
}

// ⭐ A MOMENT READ WITHOUT THE ONES ABOVE IT IS NO MOMENT. A register read by recorder publishes its period, its
// recorder and its line as one moment, the senior first; a select that takes the recorder and leaves the period
// hands on documents ordered by their reference, and a balance totalled over them opened at whichever document
// sorted first rather than the earliest (2026-10-28, an item's opening 35 where nothing had come before it). So
// the seniors it left out go along as outputs nobody reads, the way a level's field does (WithSelectOneLevelDown).
//
// ⭐⭐ …AND A BALANCE READ WITHOUT WHAT KEEPS IT APART IS THE SUM OF NOBODY'S. It is folded per key at its first and last moment
// (AggregateAsBalance), by the fields that say they are one. A table the select calls cuts its rows by what the select reads
// of it (ibQueryReadColumns): a key read and not put out (`ON B.Item = G.Ref`) goes along, one not read is no key of those
// rows. A nested query and a table a package filled have their rows cut ALREADY, so all they carry goes: a composition reads
// its author's query as `FROM (…) AS AuthorQuery` and names only its figures and levels, and every balance of the report was
// added up over its documents (2026-09-29).
//
// Null when nothing is missing - and where the select folds into one row or DISTINCTs, since an output added there would
// change its rows; one that says its moments itself is given no other.
//
// ⭐ …AND A SELECT THAT GROUPS BY THE JUNIOR ONE TAKES THE LEAST OF THE SENIOR'S, which adds no group: a recorder's
// balances summed over the keys it leaves out closed the interval at whichever document sorted last (#977). A key it leaves out is
// summed over, and none goes along.
static ibQuerySelectPtr WithBalanceFieldsCarried(const ibQuerySelect& sel, const std::vector<ibSourceBinding>& sources)
{
	if (sel.m_selectAll || sel.m_distinct)
		return nullptr;
	const bool grouped = !sel.m_groupBy.empty();
	const auto isBalance = [](ibBalanceRole role) { return role == ibBalanceRole::Opening || role == ibBalanceRole::Closing; };
	bool saysMoments = false, saysBalance = false;
	for (const ibQueryProjection& p : sel.m_projections) {
		if (p.m_star || !p.m_expr || (!grouped && p.m_expr->m_kind == ibQueryAstExprKind::Func))
			return nullptr;
		saysMoments = saysMoments || (p.m_roleSaid && p.m_role == ibBalanceRole::Moment);
		saysBalance = saysBalance || (p.m_roleSaid && isBalance(p.m_role));
	}
	// Were the rows of the source cut before this select read them?
	const auto isCut = [&sel](const ibString& alias) {
		const auto cut = [&alias](const ibQuerySource& source) {
			return (source.m_subquery || source.m_name.size() == 1) && ibQuerySourceName(source).IsSameAs(alias, false);
		};
		return cut(sel.m_from) || std::any_of(sel.m_joins.begin(), sel.m_joins.end(), [&cut](const ibQueryAstJoin& join) { return cut(join.m_source); });
	};

	ibQuerySelectPtr carried;
	int index = 0;
	for (const ibSourceBinding& s : sources) {
		if (s.m_q == nullptr)
			continue;
		// What the select puts out of this source, the rank of the most junior moment among it, and whether a balance is.
		std::vector<ibString> read;
		int juniorRead = 0;
		bool readsBalance = saysBalance;
		for (const ibQueryProjection& p : sel.m_projections) {
			const ibQueryAstExpr& e = *p.m_expr;
			if (e.m_kind != ibQueryAstExprKind::Column || e.m_arg)
				continue;
			ibString column;
			if (e.m_path.size() == 2 && e.m_path[0].CmpNoCase(s.m_alias) == 0)
				column = e.m_path[1];
			else if (e.m_path.size() == 1 && sources.size() == 1)
				column = e.m_path[0];
			else
				continue;
			read.push_back(column);
			if (p.m_roleSaid)
				continue;   // something else, by the select's own word
			if (std::shared_ptr<const ibBackendQueryColumn> c = s.m_q->ResolveColumnByName(column)) {
				readsBalance = readsBalance || isBalance(c->GetBalanceRole());
				if (c->GetBalanceRole() == ibBalanceRole::Moment)
					juniorRead = std::max(juniorRead, c->GetPeriodRank());
			}
		}
		const bool keepsApart = readsBalance && !grouped;
		if (juniorRead == 0 && !keepsApart)
			continue;
		const bool cut = isCut(s.m_alias);
		const ibQueryReadColumns named = ReadColumnsOf(&sel, s.m_alias);
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : s.m_q->GetQueryColumns()) {
			if (c == nullptr)
				continue;
			const bool isMoment = c->GetBalanceRole() == ibBalanceRole::Moment;
			const bool goes = isMoment
				? !saysMoments && ((c->GetPeriodRank() > 0 && c->GetPeriodRank() < juniorRead) || (keepsApart && cut))
				: c->GetBalanceRole() == ibBalanceRole::Dimension && keepsApart && (cut || named.Reads(c->GetName()));
			if (!goes || std::any_of(read.begin(), read.end(), [c](const ibString& name) { return name.CmpNoCase(c->GetName()) == 0; }))
				continue;
			if (!carried)
				carried = std::make_shared<ibQuerySelect>(sel);
			ibQueryProjection beside;
			beside.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
			beside.m_expr->m_path = { s.m_alias, c->GetName() };
			if (grouped) {
				const ibQueryAstExprPtr least = ibQueryAstExpr::Make(ibQueryAstExprKind::Func);
				least->m_func = ibQueryKeyword::Min;
				least->m_arg = beside.m_expr;
				beside.m_expr = least;
				beside.m_roleSaid = true;
				beside.m_role = ibBalanceRole::Moment;
				beside.m_periodRank = c->GetPeriodRank();
			}
			beside.m_alias = ibString::Format(isMoment ? ibT("q_moment%d") : ibT("q_key%d"), index++);
			carried->m_projections.push_back(std::move(beside));
		}
	}
	return carried;
}

// ⭐⭐ `Auto` — THE PERIODICITY IS WHAT IS READ (Max, 2026-12-22). `Turnovers(&From, &To, Auto)` offers every field of the
// period — PeriodDay, PeriodMonth …, the recorder, the line — and the table is cut by the finest of those the query
// reads once nobody's outputs are left out: a report grouped by the month is read by months, the same query grouped by
// the day by days, and by nothing of the period, whole. So a reader picks the periodicity by picking the field.
//
// In two steps, for what is read is known only after the rewrite: a grain is spelled over the one period column a cut
// table has (BEGINOFPERIOD(T.Period, Month)), its seniority said with it, so a balance over months made of days is still
// taken at the month's first and last day; then, the unread left out, the word is put in Auto's place.
struct ibAutoPeriods
{
	size_t   m_at = 0;        // the periodicity's place; the names are the table's own
	ibString m_period, m_recorder, m_line;
};

bool AutoPeriodsOf(const ibQuerySource& source, ibAutoPeriods& out)
{
	if (source.m_subquery || source.m_name.size() < 3)
		return false;
	const auto isAuto = [](const ibQueryAstExprPtr& arg) {
		return arg && arg->m_kind == ibQueryAstExprKind::Column && !arg->m_arg && arg->m_path.size() == 1 && arg->m_path[0].IsSameAs(ibT("Auto"), false);
	};
	const auto said = std::find_if(source.m_args.begin(), source.m_args.end(), isAuto);
	if (said == source.m_args.end())
		return false;
	out.m_at = static_cast<size_t>(said - source.m_args.begin());
	const ibQueryableSourceDescriptor* const descriptor = FindDescriptor(source);
	if (descriptor == nullptr)
		return false;
	std::vector<ibValue> args(out.m_at + 1);
	args[out.m_at] = ibValue(ibString(ibT("Record")));   // the finest: the period, the document and the line, each once
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : descriptor->GetQueryColumns(args))
		if (column != nullptr && column->GetBalanceRole() == ibBalanceRole::Moment)
			(column->GetPeriodRank() == g_registerRecorderRank ? out.m_recorder
				: column->GetPeriodRank() == g_registerLineNumberRank ? out.m_line : out.m_period) = column->GetName();
	return !out.m_period.IsEmpty();
}

// The field of `source` a column names, or empty: qualified by its name, or bare in a query of one table.
static ibString FieldOf(const ibQuerySelect& s, const ibQuerySource& source, const ibQueryAstExpr& e)
{
	if (e.m_kind != ibQueryAstExprKind::Column || e.m_arg || e.m_path.empty())
		return ibString();
	if (e.m_path.size() > 1 && e.m_path[0].IsSameAs(ibQuerySourceName(source), false))
		return e.m_path[1];
	return s.m_joins.empty() && &source == &s.m_from ? e.m_path[0] : ibString();
}

// The unit a grain's name ends with — `PeriodMonth` over `Period` — by its place in ibPeriodUnits, or npos.
static size_t UnitOfGrain(const ibString& field, const ibString& period)
{
	const auto& units = ibPeriodUnits();
	for (size_t u = 0; u < units.size(); ++u)
		if (field.IsSameAs(period + units[u].second, false))
			return u;
	return static_cast<size_t>(-1);
}

// Does the expression read an Auto table's period and nothing else? Such an output nobody names is left out.
static bool ReadsAutoPeriods(const ibQuerySelect& s, const ibQueryAstExprPtr& e)
{
	std::vector<ibQueryAstExprPtr> columns;
	CollectColumns(e, columns);
	const auto ofPeriod = [&s](const ibQuerySource& source, const ibQueryAstExpr& column) {
		ibAutoPeriods names;
		const ibString field = FieldOf(s, source, column);
		return !field.IsEmpty() && AutoPeriodsOf(source, names)
		    && (field.IsSameAs(names.m_period, false) || field.IsSameAs(names.m_recorder, false) || field.IsSameAs(names.m_line, false)
		        || UnitOfGrain(field, names.m_period) != static_cast<size_t>(-1));
	};
	return !columns.empty() && std::all_of(columns.begin(), columns.end(), [&](const ibQueryAstExprPtr& column) {
		return ofPeriod(s.m_from, *column) || std::any_of(s.m_joins.begin(), s.m_joins.end(),
			[&](const ibQueryAstJoin& join) { return ofPeriod(join.m_source, *column); });
	});
}

// Every expression of one select that may name a field.
static void EachExpressionOf(ibQuerySelect& s, const std::function<void(ibQueryAstExprPtr&)>& visit)
{
	for (ibQueryProjection& p : s.m_projections) visit(p.m_expr);
	for (ibQueryAstJoin& join : s.m_joins) visit(join.m_on);
	visit(s.m_where);
	for (ibQueryAstExprPtr& key : s.m_groupBy) visit(key);
	visit(s.m_having);
	for (ibQueryOrderItem& item : s.m_orderBy) visit(item.m_expr);
	for (ibQueryTotalAggregate& figure : s.m_totalsAggregates) visit(figure.m_expr);
	const auto levels = [&visit](std::vector<ibQueryTotalDim>& dims) {
		for (ibQueryTotalDim& dim : dims)
			for (ibQueryTotalField& field : dim.m_fields) visit(field.m_expr);
	};
	levels(s.m_totalsBy);
	for (ibQueryTotalSplit& split : s.m_totalsSplits) levels(split.m_levels);
}

static bool SaysAuto(const ibQuerySelect& sel)
{
	bool says = false;
	ibQueryForEachSelect(sel, [&says](const ibQuerySelect& s) {
		ibAutoPeriods names;
		says = says || AutoPeriodsOf(s.m_from, names);
		for (const ibQueryAstJoin& join : s.m_joins)
			says = says || AutoPeriodsOf(join.m_source, names);
	});
	return says;
}

// EVERYTHING OF AN AUTO TABLE — `T.*`, or `*` where it stands alone — is written out field by field: what is read of it is
// then told as any other's, and what a reader above leaves unread cuts nothing.
static void SpellStarsOfAuto(ibQuerySelect& s)
{
	const auto fieldsOf = [](const ibQuerySource& source) {
		std::vector<ibQueryProjection> fields;
		ibAutoPeriods names;
		if (AutoPeriodsOf(source, names)) {
			std::vector<ibValue> args(names.m_at + 1);
			args[names.m_at] = ibValue(ibString(ibT("Auto")));
			AppendFieldsOf(ibQuerySourceName(source), FindDescriptor(source)->GetQueryColumns(args), source.m_line, source.m_col, fields);
		}
		return fields;
	};
	if (s.m_selectAll && s.m_joins.empty())
		if (std::vector<ibQueryProjection> fields = fieldsOf(s.m_from); !fields.empty()) {
			s.m_selectAll   = false;
			s.m_projections = std::move(fields);
		}
	std::vector<ibQueryProjection> projections;
	for (ibQueryProjection& p : s.m_projections) {
		std::vector<ibQueryProjection> fields;
		if (p.m_star && p.m_expr && !p.m_expr->m_path.empty()) {
			const auto named = [&p](const ibQuerySource& source) { return ibQuerySourceName(source).IsSameAs(p.m_expr->m_path.front(), false); };
			if (named(s.m_from))
				fields = fieldsOf(s.m_from);
			for (const ibQueryAstJoin& join : s.m_joins)
				if (named(join.m_source))
					fields = fieldsOf(join.m_source);
		}
		if (fields.empty())
			projections.push_back(std::move(p));
		else
			std::move(fields.begin(), fields.end(), std::back_inserter(projections));
	}
	s.m_projections = std::move(projections);
}

// The first step: each grain over the period, with its seniority — a year is compared before a month.
static ibQuerySelectPtr WithGrainsSpelled(const ibQuerySelect& sel)
{
	if (!SaysAuto(sel))
		return nullptr;
	const ibQuerySelectPtr spelled = ibQueryRewrite::Clone(sel);
	ibQueryForEachSelect(*spelled, [](ibQuerySelect& s) {
		SpellStarsOfAuto(s);
		const auto spell = [&s](const ibQuerySource& source) {
			ibAutoPeriods names;
			if (!AutoPeriodsOf(source, names))
				return;
			const auto grain = [&](const ibQueryAstExprPtr& e) { return e ? UnitOfGrain(FieldOf(s, source, *e), names.m_period) : static_cast<size_t>(-1); };
			for (ibQueryProjection& p : s.m_projections)
				if (const size_t unit = grain(p.m_expr); unit != static_cast<size_t>(-1)) {
					p.m_alias = ibQueryOutputName(p);
					if (!p.m_roleSaid) {
						p.m_roleSaid   = true;
						p.m_role       = ibBalanceRole::Moment;
						p.m_periodRank = static_cast<int>(ibPeriodUnits().size() - unit);
					}
				}
			const std::function<void(ibQueryAstExprPtr&)> over = [&](ibQueryAstExprPtr& e) {
				if (!e)
					return;
				if (const size_t unit = grain(e); unit != static_cast<size_t>(-1)) {
					const ibQueryAstExprPtr period = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
					period->m_path = { ibQuerySourceName(source), names.m_period };
					period->m_line = e->m_line; period->m_col = e->m_col;
					const ibQueryAstExprPtr word = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
					word->m_path = { ibPeriodUnits()[unit].second };
					const ibQueryAstExprPtr call = ibQueryAstExpr::Make(ibQueryAstExprKind::ScalarCall);
					call->m_scalar = ibQueryScalarFn::BeginOfPeriod;
					call->m_args   = { period, word };
					call->m_line = e->m_line; call->m_col = e->m_col;
					e = call;
					return;
				}
				ibQueryForEachOperand(*e, [&over](ibQueryAstExprPtr& child) { over(child); });
				if (e->m_over) {
					for (ibQueryAstExprPtr& key : e->m_over->m_partitionBy) over(key);
					for (ibQueryOrderItem& item : e->m_over->m_orderBy)     over(item.m_expr);
				}
			};
			EachExpressionOf(s, over);
		};
		spell(s.m_from);
		for (const ibQueryAstJoin& join : s.m_joins)
			spell(join.m_source);
	});
	return spelled;
}

// The second: from the outermost select in, a nested one without the period fields nobody reads, and each Auto the word
// of the finest left. A week is no part of a month, so the two together are read by days.
static void DecideAuto(ibQuerySelect& sel)
{
	ibQueryForEachSelect(sel, [](ibQuerySelect& s) {
		const auto narrow = [&s](ibQuerySource& source) {
			if (source.m_subquery && SaysAuto(*source.m_subquery))
				if (const ibQuerySelectPtr less = WithUnreadLeftOut(*source.m_subquery, ReadColumnsOf(&s, ibQuerySourceName(source))))
					source.m_subquery = less;
		};
		narrow(s.m_from);
		for (ibQueryAstJoin& join : s.m_joins)
			narrow(join.m_source);

		const auto decide = [&s](ibQuerySource& source) {
			ibAutoPeriods names;
			if (!AutoPeriodsOf(source, names))
				return;
			const auto& units = ibPeriodUnits();
			bool line = s.m_selectAll, recorder = false, period = false;   // `*` beside a join reads all there is, the line too
			std::vector<bool> read(units.size(), false);
			const std::function<void(ibQueryAstExprPtr&)> look = [&](ibQueryAstExprPtr& e) {
				if (!e)
					return;
				if (e->m_kind == ibQueryAstExprKind::ScalarCall && e->m_scalar == ibQueryScalarFn::BeginOfPeriod && e->m_args.size() == 2
				    && e->m_args[0] && e->m_args[1] && FieldOf(s, source, *e->m_args[0]).IsSameAs(names.m_period, false)
				    && e->m_args[1]->m_path.size() == 1)
					for (size_t u = 0; u < units.size(); ++u)
						if (units[u].second.IsSameAs(e->m_args[1]->m_path[0], false)) {
							read[u] = true;
							return;
						}
				const ibString field = FieldOf(s, source, *e);
				line     = line     || (!field.IsEmpty() && field.IsSameAs(names.m_line, false));
				recorder = recorder || (!field.IsEmpty() && field.IsSameAs(names.m_recorder, false));
				period   = period   || (!field.IsEmpty() && field.IsSameAs(names.m_period, false));
				ibQueryForEachOperand(*e, [&look](ibQueryAstExprPtr& child) { look(child); });
				if (e->m_over) {
					for (ibQueryAstExprPtr& key : e->m_over->m_partitionBy) look(key);
					for (ibQueryOrderItem& item : e->m_over->m_orderBy)     look(item.m_expr);
				}
			};
			EachExpressionOf(s, look);

			ibString word = line ? ibString(ibT("Record")) : recorder ? ibString(ibT("Recorder")) : period ? ibString(g_autoOwnPeriod) : ibString();
			for (size_t u = 0; word.IsEmpty() && u < units.size(); ++u)
				if (read[u]) {
					word = units[u].second;
					if (units[u].first == ibTotalsPeriod::Week && std::find(read.begin() + static_cast<std::ptrdiff_t>(u) + 1, read.end(), true) != read.end())
						word = ibPeriodUnitWord(ibTotalsPeriod::Day);
				}
			ibQueryAstExprPtr& arg = source.m_args[names.m_at];
			arg = nullptr;   // nothing of the period: the interval whole
			if (!word.IsEmpty()) {
				arg = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
				arg->m_path = { word };
			}
			ibJournalInfo(ibT("query.road"), ibT("the periodicity of '%s' is %s, by the fields of the period read"),
				ibQuerySourceName(source), word.IsEmpty() ? ibString(ibT("the interval whole")) : word);
			ibQueryProfiler::AddPlanStep(word.IsEmpty() ? ibString::Format(_("%s is read for the interval whole: no field of its period is used"), PlanNameOf(source))
				: ibString::Format(_("%s is read by %s, the finest of the period's fields used"), PlanNameOf(source), word));
		};
		decide(s.m_from);
		for (ibQueryAstJoin& join : s.m_joins)
			decide(join.m_source);
	});
}

// WHAT IS SAID OF THE WHOLE STATEMENT AND NOT OF ITS ROWS — the totals, the order, the limit, the table it goes into — taken off a
// select that is to be a part of one: a nested query under the totals, a branch of a union.
static void DropClausesOfTheWhole(ibQuerySelect& s)
{
	s.m_hasTotals = s.m_totalsOverall = false;
	s.m_totalsBy.clear();
	s.m_totalsSplits.clear();
	s.m_totalsAggregates.clear();
	s.m_orderBy.clear();
	s.m_indexBy.clear();
	s.m_top = 0;
	s.m_intoTemp.clear();
	s.m_ontoName.clear();
}

// A select of a grouping by several sets as one of them has it: a key it goes without is NULL, and GROUPING(<key>) says 1 of it.
static void KeepOneSet(ibQuerySelect& s, const std::vector<size_t>& set)
{
	std::vector<ibString> written;
	for (const ibQueryAstExprPtr& key : s.m_groupBy)
		written.push_back(ibRenderQueryExpr(*key));
	const auto keyOf = [&written](const ibQueryAstExpr& e) {
		const ibString text = ibRenderQueryExpr(e);
		return static_cast<size_t>(std::find_if(written.begin(), written.end(), [&text](const ibString& key) { return key.IsSameAs(text, false); }) - written.begin());
	};
	const auto has = [&set](size_t key) { return std::find(set.begin(), set.end(), key) != set.end(); };
	bool folds = s.m_having != nullptr;
	const std::function<void(ibQueryAstExprPtr&)> over = [&](ibQueryAstExprPtr& e) {
		if (!e)
			return;
		const bool asks = e->m_kind == ibQueryAstExprKind::ScalarCall && e->m_scalar == ibQueryScalarFn::Grouping && !e->m_args.empty() && e->m_args.front();
		const size_t key = keyOf(asks ? *e->m_args.front() : *e);
		if (key < written.size()) {
			if (!asks && has(key))
				return;
			const ibQueryAstExprPtr said = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
			said->m_literal = asks ? ibVariant(ibNumber(has(key) ? 0 : 1)) : ibVariant(ibValueTypes::TYPE_NULL);
			said->m_line = e->m_line; said->m_col = e->m_col;
			e = said;
			return;
		}
		if (e->m_kind == ibQueryAstExprKind::Func && !e->m_over && ibIsAggregateKeyword(e->m_func)) {   // a fold reads the rows, which have every field
			folds = true;
			return;
		}
		ibQueryForEachOperand(*e, [&over](ibQueryAstExprPtr& child) { over(child); });
		if (e->m_over) {
			for (ibQueryAstExprPtr& field : e->m_over->m_partitionBy) over(field);
			for (ibQueryOrderItem& item : e->m_over->m_orderBy)       over(item.m_expr);
		}
	};
	for (ibQueryProjection& p : s.m_projections)
		over(p.m_expr);
	over(s.m_having);

	std::vector<ibQueryAstExprPtr> keys;
	for (const size_t key : set)
		keys.push_back(s.m_groupBy[key]);
	s.m_groupBy = std::move(keys);
	s.m_groupingSets.clear();
	if (set.empty() && !folds)
		s.m_distinct = true;   // everything as one group, and nothing worked out over it: one row
}

// ⭐⭐ SEVERAL GROUPINGS OF THE SAME ROWS ARE AS MANY SELECTS, ONE UNDER ANOTHER — which is what an author without the words writes by
// hand, and every server runs: neither Firebird nor SQLite groups by sets. Before anything else is decided about the select,
// so a condition laid on top meets the subtotals as the rows they are. The order, the totals, the limit and the table it
// goes INTO are the whole's and stay with the first, as a union's do. Null where no select says it.
ibQuerySelectPtr WithSetsSpelled(const ibQuerySelect& sel)
{
	bool said = false;
	ibQueryForEachSelect(sel, [&said](const ibQuerySelect& s) { said = said || !s.m_groupingSets.empty(); });
	if (!said)
		return nullptr;
	const ibQuerySelectPtr spelled = ibQueryRewrite::Clone(sel);
	ibQueryForEachSelect(*spelled, [](ibQuerySelect& s) {
		if (s.m_groupingSets.empty())
			return;
		// The outputs keep the names they had, and the order goes by those: a later set has the same field as a NULL.
		for (ibQueryProjection& p : s.m_projections)
			p.m_alias = ibQueryOutputName(p);
		for (ibQueryOrderItem& item : s.m_orderBy)
			for (const ibQueryProjection& p : s.m_projections)
				if (item.m_expr && p.m_expr && !p.m_alias.IsEmpty() && ibRenderQueryExpr(*item.m_expr).IsSameAs(ibRenderQueryExpr(*p.m_expr), false)) {
					item.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
					item.m_expr->m_path = { p.m_alias };
					break;
				}

		ibQuerySelect rows = s;
		DropClausesOfTheWhole(rows);
		rows.m_unions.clear();
		rows.m_unionAll = !s.m_distinct;   // SELECT DISTINCT is asked of all the rows together

		std::vector<std::shared_ptr<ibQuerySelect>> others;
		for (size_t at = 1; at < s.m_groupingSets.size(); ++at) {
			others.push_back(ibQueryRewrite::Clone(rows));
			KeepOneSet(*others.back(), s.m_groupingSets[at]);
		}
		s.m_unions.insert(s.m_unions.begin(), others.begin(), others.end());
		KeepOneSet(s, std::vector<size_t>(s.m_groupingSets.front()));
	});
	return spelled;
}

// Both, for a select no rewrite stands between — a check of names, a named result. Null: nothing says Auto.
ibQuerySelectPtr WithAutoDecided(const ibQuerySelect& sel)
{
	const ibQuerySelectPtr decided = WithGrainsSpelled(sel);
	if (decided)
		DecideAuto(*decided);
	return decided;
}

// ⭐ A NESTED SOURCE LOSES THE OUTPUTS ITS READER DOES NOT NAME (docs/private/query-builder.md § 4.1) — and with them,
// once its sources are built, the joins only they read (CanLeaveOutJoin). A composer reads its author's query as
// `SELECT <the fields picked> FROM (<the author's>) AS AuthorQuery`, and the author's query went to the server whole:
// fifteen columns and three joins for the two fields a reader picked (12-22).
//
// An output stays when its reader names it, and wherever leaving it out could move a row or a name:
//   * a bare column of the inner's FROM source — the key and the sort a declaration publishes are among them, and a
//     dynamic list pages by that key, a composer tells its groups by it;
//   * anything but a stored table's column — a virtual table may cut its rows by what is read of it (an accounting
//     register's turnover by the correspondent), and a nested select, a cast, a window are not reasoned about here. But
//     where the reader picks fields (ibQuerySelect::m_picked), a dimension it does not pick is no key of the table: read
//     all the same, it split a balance by the analytics a report did not show, and the report added up both its sides
//     (69 005.88 / 12 268.08 where the period's balance is 56 737.80, #986);
//   * a role said, or a bare name the inner's own GROUP BY or HAVING names.
// None goes under DISTINCT (it counts every output), UNION (its branches line up by place), TOTALS, INTO, `*`, or a fold
// with no GROUP BY. A kept output the select gives no name of its own takes the one its place gave it, so a `col<n>`
// stays the column its reader named. Null when nothing goes; one output always stays.
ibQuerySelectPtr WithUnreadLeftOut(const ibQuerySelect& sel, const ibQueryReadColumns& read)
{
	if (read.m_all || sel.m_distinct || !sel.m_unions.empty() || sel.m_hasTotals || !sel.m_intoTemp.IsEmpty()
	    || sel.m_selectAll)
		return nullptr;
	for (const ibQueryProjection& p : sel.m_projections)
		if (p.m_star || !p.m_expr || (sel.m_groupBy.empty() && ibQueryMentionsAggregate(p.m_expr)))
			return nullptr;
	if (sel.m_groupBy.empty() && sel.m_having)
		return nullptr;

	// A source whose columns are a table's own, by the name the select reads it with.
	const auto storedTable = [&sel](const ibString& name) {
		const auto stored = [&name](const ibQuerySource& s) {
			return !s.m_subquery && !s.m_parameter && s.m_args.empty() && s.m_name.size() == 2
			    && ibQuerySourceName(s).IsSameAs(name, false);
		};
		return stored(sel.m_from)
		    || std::any_of(sel.m_joins.begin(), sel.m_joins.end(), [&stored](const ibQueryAstJoin& j) { return stored(j.m_source); });
	};
	std::function<bool(const ibQueryAstExprPtr&)> readsBeyondStoredTables = [&](const ibQueryAstExprPtr& e) {
		if (!e)
			return false;
		if (e->m_subquery || e->m_over)
			return true;
		if (e->m_kind == ibQueryAstExprKind::Column
		    && (e->m_arg || e->m_path.size() < 2 || !storedTable(e->m_path.front())))
			return true;
		bool beyond = false;
		ibQueryForEachOperand(*e, [&](const ibQueryAstExprPtr& child) { beyond = beyond || readsBeyondStoredTables(child); });
		return beyond;
	};
	// …and a bare name the inner itself groups or filters its groups by, which may be an output's. (No ORDER BY: the
	// parser refuses one in a nested table.)
	std::function<bool(const ibQueryAstExprPtr&, const ibString&)> names = [&](const ibQueryAstExprPtr& e, const ibString& name) {
		if (!e)
			return false;
		if (e->m_kind == ibQueryAstExprKind::Column && e->m_path.size() == 1 && e->m_path.front().IsSameAs(name, false))
			return true;
		bool said = false;
		ibQueryForEachOperand(*e, [&](const ibQueryAstExprPtr& child) { said = said || names(child, name); });
		return said;
	};
	const auto namedByInner = [&](const ibString& name) {
		return names(sel.m_having, name)
		    || std::any_of(sel.m_groupBy.begin(), sel.m_groupBy.end(), [&](const ibQueryAstExprPtr& key) { return names(key, name); });
	};
	const ibString from = ibQuerySourceName(sel.m_from);
	// A field of a register's table its balances are kept apart by, or one reached through it — as the table says.
	const auto isTableDimension = [&](const ibQueryAstExpr& e) {
		if (e.m_kind != ibQueryAstExprKind::Column || e.m_arg || e.m_path.empty())
			return false;
		const bool qualified = e.m_path.size() > 1;
		const ibQuerySource* source = !qualified && sel.m_joins.empty() ? &sel.m_from : nullptr;
		if (qualified && ibQuerySourceName(sel.m_from).IsSameAs(e.m_path.front(), false))
			source = &sel.m_from;
		for (const ibQueryAstJoin& join : sel.m_joins)
			if (qualified && ibQuerySourceName(join.m_source).IsSameAs(e.m_path.front(), false))
				source = &join.m_source;
		if (source == nullptr || source->m_subquery || source->m_parameter)
			return false;
		const ibQueryableSourceDescriptor* const table = FindDescriptor(*source);
		if (table == nullptr)
			return false;
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns = table->GetQueryColumns({});
		return std::any_of(columns.begin(), columns.end(), [&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
			return column != nullptr && column->GetBalanceRole() == ibBalanceRole::Dimension
				&& column->GetName().IsSameAs(e.m_path[qualified ? 1 : 0], false); });
	};
	const auto mustStay = [&](const ibQueryProjection& p, const ibString& name) {
		const ibQueryAstExpr& e = *p.m_expr;
		if (sel.m_picked && !p.m_roleSaid && isTableDimension(e))
			return namedByInner(name);
		const bool bareFromColumn = e.m_kind == ibQueryAstExprKind::Column && !e.m_arg
		    && (e.m_path.size() == 1 || (e.m_path.size() == 2 && e.m_path[0].IsSameAs(from, false)));
		if (ReadsAutoPeriods(sel, p.m_expr))
			return namedByInner(name);   // the table is cut by what is read of its period: that is what Auto says
		return p.m_roleSaid || bareFromColumn || readsBeyondStoredTables(p.m_expr) || namedByInner(name)
		    || std::any_of(sel.m_rowKey.begin(), sel.m_rowKey.end(), [&name](const ibString& key) { return key.IsSameAs(name, false); });
	};

	std::vector<ibString> outputs;
	std::vector<bool> stays;
	int idx = 0;
	for (const ibQueryProjection& p : sel.m_projections) {
		outputs.push_back(OutputNameFor(sel, p, idx++));
		stays.push_back(read.Reads(outputs.back()) || mustStay(p, outputs.back()));
	}
	if (std::all_of(stays.begin(), stays.end(), [](bool stay) { return stay; }))
		return nullptr;
	if (std::none_of(stays.begin(), stays.end(), [](bool stay) { return stay; }))
		stays.front() = true;

	ibQuerySelectPtr narrowed = std::make_shared<ibQuerySelect>(sel);
	narrowed->m_projections.clear();
	ibString left;
	unsigned int leftOut = 0;
	for (size_t i = 0; i < sel.m_projections.size(); ++i) {
		if (!stays[i]) {
			left << (left.IsEmpty() ? ibT("") : ibT(", ")) << outputs[i];
			++leftOut;
			continue;
		}
		const int place = static_cast<int>(narrowed->m_projections.size());
		narrowed->m_projections.push_back(sel.m_projections[i]);
		if (OutputNameFor(sel, sel.m_projections[i], place) != outputs[i])
			narrowed->m_projections.back().m_alias = outputs[i];   // `col<n>` is its place's, and its place moved
	}
	if (leftOut == 0)
		return nullptr;   // the one output that always stays was the only one to go
	ibJournalInfo(ibT("query.road"), ibT("nested source: %u output(s) nobody reads are left out (%s)"), leftOut, left);
	ibQueryProfiler::AddPlanStep(ibString::Format(_("Not read, nothing uses them: %s"), left));
	return narrowed;
}

// Does any table of the query, nested ones too, take an argument that is a parameter?
static bool GivesArgumentsByParameter(const ibQuerySelect& sel)
{
	bool gives = false;
	ibQueryForEachSelect(sel, [&gives](const ibQuerySelect& s) {
		const auto look = [&gives](const ibQuerySource& source) {
			gives = gives || std::any_of(source.m_args.begin(), source.m_args.end(),
				[](const ibQueryAstExprPtr& arg) { return arg && arg->m_kind == ibQueryAstExprKind::Param; });
		};
		look(s.m_from);
		for (const ibQueryAstJoin& join : s.m_joins)
			look(join.m_source);
	});
	return gives;
}

// The query with every column its parameters may give it — for a door that describes (GetWidestChoice). Null: none decides.
ibQuerySelectPtr WithEveryColumn(const ibQuerySelect& sel)
{
	if (!GivesArgumentsByParameter(sel))
		return nullptr;   // most queries: no copy is made to look
	const ibQuerySelectPtr every = ibQueryRewrite::Clone(sel);
	bool decided = false;
	ibQueryForEachSelect(*every, [&decided](ibQuerySelect& s) {
		const auto open = [&decided](ibQuerySource& source) {
			size_t at = 0;
			const ibQueryableSourceDescriptor* const descriptor = ColumnsByParameter(source, at);
			if (descriptor == nullptr)
				return;
			source.m_args[at] = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
			source.m_args[at]->m_path = { descriptor->GetWidestChoice(at) };   // a periodicity's is Auto: every period field is there
			decided = true;
		};
		open(s.m_from);
		for (ibQueryAstJoin& join : s.m_joins)
			open(join.m_source);
	});
	return decided ? every : nullptr;
}

// …and as it runs: an output reading a column the value given leaves out is empty, and nothing is grouped or sorted by
// one. A condition over it stays, and is refused in its own words. Null: every column named is there.
ibQuerySelectPtr WithAbsentColumnsEmpty(const ibQuerySelect& sel, const std::map<ibString, ibValue>& params)
{
	if (!GivesArgumentsByParameter(sel))
		return nullptr;   // most queries: no copy is made to look
	const ibQuerySelectPtr present = ibQueryRewrite::Clone(sel);
	ibString left;
	bool said = false;   // Auto, given by the parameter
	ibQueryForEachSelect(*present, [&](ibQuerySelect& s) {
		const auto settle = [&](ibQuerySource& source) {
			size_t at = 0;
			ibQueryableSourceDescriptor* const descriptor = ColumnsByParameter(source, at);
			if (descriptor == nullptr)
				return;
			const ibValue* const given = FindParam(params, source.m_args[at]->m_paramName);
			if (given == nullptr)
				return;   // refused where it is read: a parameter nobody set
			if (const ibValue word = ibTurnoverWord(*given); word.GetType() == TYPE_STRING && word.GetString().IsSameAs(ibT("Auto"), false)
			    && given->GetType() != TYPE_STRING) {
				source.m_args[at] = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);   // Auto, said by the reader: as if written
				source.m_args[at]->m_path = { word.GetString() };
				said = true;
				return;
			}
			const std::vector<ibString> there = ColumnsGivenBy(*descriptor, at, ibTurnoverWord(*given));
			std::vector<ibString> absent;
			for (const ibString& name : ColumnsGivenBy(*descriptor, at, ibValue(descriptor->GetWidestChoice(at))))
				if (std::none_of(there.begin(), there.end(), [&name](const ibString& t) { return t.IsSameAs(name, false); }))
					absent.push_back(name);
			if (absent.empty())
				return;

			const ibString alias = ibQuerySourceName(source);
			const std::function<bool(const ibQueryAstExprPtr&)> reads = [&](const ibQueryAstExprPtr& e) {
				if (!e)
					return false;
				if (e->m_kind == ibQueryAstExprKind::Column && !e->m_arg && !e->m_path.empty()) {
					const bool qualified = e->m_path.size() > 1 && e->m_path[0].IsSameAs(alias, false);
					if (!qualified && !s.m_joins.empty())
						return false;
					const ibString& name = e->m_path[qualified ? 1 : 0];
					return std::any_of(absent.begin(), absent.end(), [&name](const ibString& a) { return a.IsSameAs(name, false); });
				}
				bool found = false;
				ibQueryForEachOperand(*e, [&](const ibQueryAstExprPtr& child) { found = found || reads(child); });
				return found;
			};
			int place = 0;
			for (ibQueryProjection& p : s.m_projections) {
				const ibString name = OutputNameFor(s, p, place++);
				if (!reads(p.m_expr))
					continue;
				p.m_alias = name;
				p.m_expr  = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
				p.m_expr->m_literal = ibVariant(ibValueTypes::TYPE_NULL);
				left << (left.IsEmpty() ? ibT("") : ibT(", ")) << name;
			}
			std::erase_if(s.m_groupBy, reads);
			std::erase_if(s.m_orderBy, [&reads](const ibQueryOrderItem& item) { return reads(item.m_expr); });
		};
		settle(s.m_from);
		for (ibQueryAstJoin& join : s.m_joins)
			settle(join.m_source);
	});
	if (!left.IsEmpty())
		ibJournalInfo(ibT("query.road"), ibT("empty by the periodicity given: %s"), left);
	return said || !left.IsEmpty() ? present : nullptr;
}

// ibSubqueryOwner owns the ibSubqueryQueryable instances built for a single Execute — they must outlive
// the door's terminal call (declared above for IN-subquery). RAM-materialised on Execute, so a local
// list living to the return statement is enough (no cross-call lifetime). (docs §22 / §23)
bool PopulateBuilder(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
                     const std::vector<ibSourceBinding>& sources, ibDataQueryBuilder& b,
                     std::vector<ibQueryOutputColumn>& outSchema, bool asSubquery,
                     const std::vector<ibQueryAstExprPtr>& sourceConditions = std::vector<ibQueryAstExprPtr>(),
                     // ⭐ …AND THE OUTPUTS THIS QUERY CANNOT ASK AN ENGINE FOR — an expression standing
                     // OVER a fold. Filled here, attached to the RESULT by the caller
                     // (ibDataQueryResult::SetComputedOverRow). Null = the caller has no result to
                     // attach them to, and such a projection is refused as before.
                     std::vector<ibQueryColumnSelect>* outComputedOverRow = nullptr);

// Resolve a FROM / source to a queryable: a plain metaobject source via the factory, or a nested
// SELECT wrapped in ibSubqueryQueryable (built recursively, its own FROM resolved the same way).
// QUALIFY A CONDITION WRITTEN INSIDE A SOURCE CALL. Its identifiers name THAT source's own columns
// — `Balance(&P, Warehouse = &W)` means the balance's Warehouse — but once the condition joins the
// query's WHERE it stands among every other source, so each path gets the source's name in front.
// Works on a CLONE: the author's AST keeps what they wrote, and the text goes on rendering it inside
// the brackets where they put it.
ibQueryAstExprPtr QualifyToSource(const ibQueryAstExprPtr& expr, const ibString& sourceName)
{
	if (!expr)
		return nullptr;

	// COPIES AS IT QUALIFIES — one pass, not a clone followed by a rewrite. The author's AST is left
	// exactly as written (the text goes on rendering the condition inside the brackets), and nothing
	// here duplicates the optimizer's cloner: this builds the expression it needs.
	ibQueryAstExprPtr copy = std::make_shared<ibQueryAstExpr>(*expr);

	// Only a Column's path names a source; a Cast's path is a TYPE and a Value's a meta-path, so
	// both keep theirs untouched and are followed through their argument instead.
	if (copy->m_kind == ibQueryAstExprKind::Column && !copy->m_path.empty()
	    && !sourceName.IsEmpty() && !copy->m_path.front().IsSameAs(sourceName, false))
		copy->m_path.insert(copy->m_path.begin(), sourceName);

	copy->m_arg  = QualifyToSource(expr->m_arg,  sourceName);
	copy->m_lhs  = QualifyToSource(expr->m_lhs,  sourceName);
	copy->m_rhs  = QualifyToSource(expr->m_rhs,  sourceName);
	copy->m_low  = QualifyToSource(expr->m_low,  sourceName);
	copy->m_high = QualifyToSource(expr->m_high, sourceName);
	copy->m_else = QualifyToSource(expr->m_else, sourceName);

	copy->m_list.clear();
	for (const ibQueryAstExprPtr& item : expr->m_list)
		copy->m_list.push_back(QualifyToSource(item, sourceName));

	copy->m_cases.clear();
	for (const auto& branch : expr->m_cases)
		copy->m_cases.emplace_back(QualifyToSource(branch.first, sourceName),
		                           QualifyToSource(branch.second, sourceName));
	return copy;
}

// The source as an OWNING handle. A metaobject source is owned by the metadata and outlives every
// query, so it comes back as a non-owning share (aliasing ctor: a pointer with no control block) —
// the caller passes both kinds to From / Join the same way, and only the ones that CAN die carry a
// refcount. (Max, 2026-08-19: "safer to run everything through shared_ptr and not keep track of
// which raw pointer is in what state".)
// ⭐⭐ A NAMED RESULT AS A CTE — declared on the reader's own door and read by NAME.
//
// The inner query is built exactly as a nested source is (the same PopulateBuilder over the same
// kind of door); what differs is where it ends up: `.With(name, inner)` writes it into the reader's
// statement as `WITH <name> AS (…)`, and the source becomes an ibCteQueryable — a NAME the server
// resolves. The rows never come back to us, and the join is the DBMS's.
//
// Returns null when this select cannot travel that way, and the caller then takes the old road (a
// nested source, materialised in RAM). Nothing here refuses a query: it either has a server-side
// form or it does not.
//
// `reader` — by name, or by place: a union's branch hands on what it wrote and nothing beside it (ibSubqueryReader).
std::shared_ptr<const ibBackendQueryable> DeclareNamedResultAsCte(ibDataQueryBuilder& outer,
	const ibString& name, const ibQuerySelect& sel,
	const std::map<ibString, ibValue>& params, ibSubqueryOwner& owner, ibSubqueryReader reader);
// …a union's, its branches declared and stacked, and the end of both.
static std::shared_ptr<const ibBackendQueryable> DeclareUnionAsCte(ibDataQueryBuilder& outer, const ibString& given,
	const ibQuerySelect& sel, const std::map<ibString, ibValue>& params, ibSubqueryOwner& owner);
static std::shared_ptr<const ibBackendQueryable> PublishAsCte(ibDataQueryBuilder& outer, const ibString& name,
	const ibDataQueryBuilder& inner, const std::vector<ibCteQueryable::Field>& fields, ibSubqueryOwner& owner);

// FROM + every JOIN into one door and one set of bindings — defined below, beside the read that
// first needed it. A DECLARED query opens its sources exactly the same way (see
// DeclareNamedResultAsCte): "which tables does this select read" has one answer, wherever the
// select is going to be written.
void BuildSourceTree(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
                     ibSubqueryOwner& owner, std::vector<ibSourceBinding>& sources, ibDataQueryBuilder& b,
                     std::vector<ibQueryAstExprPtr>* sourceConditions);

std::shared_ptr<const ibBackendQueryable> ResolveFrom(const ibQuerySource& src,
                                      const std::map<ibString, ibValue>& params,
                                      ibSubqueryOwner& owner,
                                      std::vector<ibQueryAstExprPtr>* conditionsOut,
                                      ibDataQueryBuilder& outer, const ibQuerySelect& readBy)
{
	// ⭐ A BARE NAME MAY BE A RESULT AN EARLIER STATEMENT NAMED — a query result link. Two roads lead
	// from here and the choice is made ONCE, here: declare it to the server (`WITH`) when the engine
	// can read a named query, otherwise take its rows as a nested source.
	if (!src.m_subquery && !src.m_parameter && src.m_name.size() == 1) {
		if (const ibQuerySelectPtr named = ibNamedResultScope::Find(src.m_name.front())) {
			if (std::shared_ptr<const ibBackendQueryable> cte =
			        DeclareNamedResultAsCte(outer, src.m_name.front(), *named, params, owner, ibSubqueryReader::ByName))
				return cte;
			return WrapSelectAsQueryable(*named, params, owner, ibSubqueryReader::ByName);   // its ROWS, read here — the old road
		}
	}

	if (!src.m_subquery) {
		// A virtual table's CONDITION argument comes back here rather than being evaluated: it is a
		// predicate over the table's own columns, and it is applied by ANDing it into the WHERE —
		// from where the ordinary machinery pushes plain conditions INTO ComputeRows, so a balance
		// filters before folding rather than after.
		std::vector<ibQueryAstExprPtr> own;
		std::shared_ptr<const ibBackendQueryable> q = ResolveSource(src, params, &own, &readBy);
		if (conditionsOut != nullptr)
			for (const ibQueryAstExprPtr& condition : own)
				if (ibQueryAstExprPtr qualified = QualifyToSource(condition, ibQuerySourceName(src)))
					conditionsOut->push_back(qualified);
		// THIS reading, owned as ResolveSource handed it: a virtual table's is the query's own, and the builder
		// and the result keep it for as long as they name it; a table's own queryable comes shared without owning.
		return q;
	}
	// ⭐⭐ AND AN ANONYMOUS NESTED SOURCE TAKES THE VERY SAME ROAD — `FROM (SELECT …) AS s` declared to
	// the server as `WITH <name> AS (…)` and read by that name.
	//
	// It is the SAME question the named result answered above ("can the server read this itself?"),
	// asked about a query that simply never got a name — so it is given one. That matters far beyond
	// a hand-written subquery: a COMPOSITION always renders its source as a nested query
	// (`SELECT … FROM (<the author's query>) AS AuthorQuery`, dataComposer.cpp), and a nested source
	// is computed in RAM BY CONSTRUCTION (ibSubqueryQueryable vends the computed provider) — which is why no
	// report could fold its totals server-side at any setting, on any engine, whatever its shape.
	// Not a refusal anybody wrote: the road simply ended before the gate was ever reached.
	//
	// The name is SYNTHETIC rather than the source's alias: the reader still writes its own
	// (`FROM q_sub0 AS AuthorQuery`), so nothing about how the outer query names its columns moves.
	// Numbered off `owner`, which counts THIS run's sources and resets with it — and numbered by the
	// declaration itself, once what it reads is built (an empty name here): a nested source inside
	// this one is declared first and counted, so the two cannot be handed the same name.
	// …WITHOUT THE OUTPUTS ITS READER DOES NOT NAME, on either road (WithUnreadLeftOut). A result an earlier statement
	// named may have several readers in one statement, so it is read whole above: a later rung (query-builder.md § 4.1).
	const ibQuerySelectPtr narrowed = WithUnreadLeftOut(*src.m_subquery, ReadColumnsOf(&readBy, ibQuerySourceName(src)));
	const ibQuerySelect& inner = narrowed ? *narrowed : *src.m_subquery;
	if (std::shared_ptr<const ibBackendQueryable> cte =
	        DeclareNamedResultAsCte(outer, ibString(), inner, params, owner, ibSubqueryReader::ByName))
		return cte;
	return WrapSelectAsQueryable(inner, params, owner, ibSubqueryReader::ByName);   // FROM (SELECT …) AS alias
}

// THE OUTPUT AN ORDER KEY NAMES — by the name the selection gave it (ibQuerySortTarget) or written out as its
// expression; empty when the key sorts by something the query does not select.
ibString OrderedOutputName(const ibQuerySelect& ast, const ibQueryAstExprPtr& key)
{
	const ibQueryAstExprPtr target = ibQuerySortTarget(ast, key);
	if (!target)
		return ibString();
	const ibString written = ibRenderQueryExpr(*target);
	for (const ibQueryProjection& p : ast.m_projections)
		if (p.m_expr && (p.m_expr == target || ibRenderQueryExpr(*p.m_expr) == written))
			return ibQueryOutputName(p);
	return ibString();
}

// …and whether one of the keys names an output answered over the finished row — then no engine can sort.
bool SortsOverRow(const ibQuerySelect& ast, const std::vector<ibQueryColumnSelect>& overRow)
{
	for (const ibQueryOrderItem& o : ast.m_orderBy) {
		const ibString name = OrderedOutputName(ast, o.m_expr);
		if (!name.IsEmpty() && std::any_of(overRow.begin(), overRow.end(),
		        [&name](const ibQueryColumnSelect& over) { return over.m_alias.CmpNoCase(name) == 0; }))
			return true;
	}
	return false;
}

// …and whether a GROUP BY key is one of them — which the engine could only group by its input, so the groups are
// folded again once the key is known (RefoldOverRow). Recognised as the key the author also SELECTS, compared as
// text the way the grouping compares a computed key with a projection.
bool GroupsOverRow(const ibQuerySelect& ast, const std::vector<ibQueryColumnSelect>& overRow)
{
	for (const ibQueryAstExprPtr& g : ast.m_groupBy) {
		if (!g || !IsComputedExprAst(*g))
			continue;
		const ibString written = ibRenderQueryExpr(*g);
		for (const ibQueryProjection& p : ast.m_projections) {
			if (!p.m_expr || ibRenderQueryExpr(*p.m_expr) != written)
				continue;
			for (const ibQueryColumnSelect& over : overRow)
				if (over.m_alias.CmpNoCase(ibQueryOutputName(p)) == 0)
					return true;
		}
	}
	return false;
}

// ⭐ ORDER BY AN OUTPUT ANSWERED OVER THE FINISHED ROW — `ORDER BY Qty` over `CAST(G.Qty AS Number(15, 2)) AS Qty`,
// a PRESENTATION, a VALUETYPE. No engine sees such an output, so none can sort by it: the rows are read as the
// author sees them (ReadVisibleRows) and a door over them sorts by EVERY key the query names — so the order written
// holds together — and counts `top` after. A key that names no output cannot be read off the finished row, and is
// refused in words rather than dropped.
ibDataQueryResult SortOverRow(ibDataQueryResult rows, std::vector<ibQueryOutputColumn>& schema, const ibQuerySelect& ast, long top)
{
	std::vector<std::pair<size_t, bool>> keys;   // (the output among those read, ascending)
	for (const ibQueryOrderItem& o : ast.m_orderBy) {
		const ibString name = OrderedOutputName(ast, o.m_expr);
		size_t at    = 0;
		bool   found = false;
		for (const ibQueryOutputColumn& oc : schema) {
			if (!name.IsEmpty() && oc.m_name.CmpNoCase(name) == 0) {
				found = true;
				break;
			}
			++at;
		}
		if (!found)
			ThrowQueryException(o.m_expr ? o.m_expr->m_line : 0, o.m_expr ? o.m_expr->m_col : 0, ibString::Format(
				_("ORDER BY '%s' beside a value computed over the finished row: sort by fields the query selects"),
				o.m_expr ? ibRenderQueryExpr(*o.m_expr) : ibString()));
		keys.emplace_back(at, o.m_ascending);
	}

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
	const std::shared_ptr<const ibBackendQueryable> read = ReadVisibleRows(rows, schema, cols);

	ibDataQueryBuilder over;
	over.From(read);
	for (const std::pair<size_t, bool>& key : keys)
		over.OrderBy(cols[key.first], key.second);
	ibReadPageRequest page;
	page.m_count = top;   // 0 — every row
	return over.Execute(page);
}

// ⭐⭐ A PLAIN COLUMN PROJECTED UNDER A NAME, AND HOW IT IS READ BACK — one rule for a field the SELECT names, for
// every field a SELECT * spells, and for a totals query's detail.
//
// 🛑 AN ALIAS IS NOT HOW A METADATA COLUMN IS READ. Only a RAW column is one projected field that a name can fetch;
// everything else is a spread of physical fields, and the provider projects it under ITS OWN names — so a by-alias
// read finds nothing and hands back the type's default (an empty date, False, an empty string), which is
// indistinguishable from a table full of blank rows. That is how a report over `(SELECT Document1.Ref, …)` came out
// empty. ⭐ The test is the column's own (Max: "there are not just those four types — there's a unique identifier,
// there can be anything"): IsRawColumn, the question a composite's join asks when it plans a projection.
// Several sources read the spread back under the name as a prefix — it is what tells two same-named columns apart;
// one source has nothing to disambiguate, so the column itself is the read.
//
// The star and the totals detail each kept a copy of this, and the star's fetched every field by its name: once a
// totals query read its SELECT * one level down, every cell asked for `out_Quantity` from a statement that wrote
// `fld1189_N` — a total of 0, and a swallowed "not found in the resultset" per cell in the journal (2026-09-29).
void ProjectPlainColumn(ibDataQueryBuilder& b, ibQueryOutputColumn& oc, const std::shared_ptr<const ibBackendQueryColumn>& c,
                        const ibString& alias, bool multiSource)
{
	b.Select(c, alias);
	oc.m_type = c->GetTypeValueDesc();   // read by alias or not, it is still THAT column
	// ⭐ A RAW COLUMN IS READ AS ANY OTHER — on its column over one source, under its alias through itself over several —
	// so its own codec makes the value: a section's `Ref` is sixteen bytes and a target, and only the column knows the
	// target. It was read by name alone: the bytes came back as text in a JOIN, empty in a nested query (one source's
	// read writes no alias), and `D.Ref IN (SELECT L.Ref FROM <section> …)` matched nothing (2026-12-21).
	if (multiSource) {
		oc.m_alias        = alias;
		oc.m_byAlias      = true;
		oc.m_objectPrefix = alias;
		oc.m_col          = c;
	}
	else
		oc.m_col = c;
}

// ⭐ WHAT A SUM OF A BALANCE IS IN A BALANCE: that balance still, where the statement groups by the moment the balance stands
// at — the most junior its source tells its readings apart by, a recorder before its period. Its groups add up parts of
// one reading, and a total over them that takes them for figures adds up every document's opening (#977). Over several
// moments a sum of openings is no opening, and nothing is said of it.
static ibBalanceRole BalanceRoleOfSum(const std::vector<ibSourceBinding>& sources, const ibQuerySelect& ast,
	const std::shared_ptr<const ibBackendQueryColumn>& column)
{
	const ibBalanceRole role = column->GetBalanceRole();
	if (role != ibBalanceRole::Opening && role != ibBalanceRole::Closing)
		return ibBalanceRole::None;
	std::shared_ptr<const ibBackendQueryColumn> junior;
	for (const ibSourceBinding& s : sources)
		if (s.m_q != nullptr && s.m_q->ContainColumn(column))
			for (const std::shared_ptr<const ibBackendQueryColumn>& c : s.m_q->GetQueryColumns())
				if (c != nullptr && c->GetBalanceRole() == ibBalanceRole::Moment && (junior == nullptr || c->GetPeriodRank() > junior->GetPeriodRank()))
					junior = c;
	return junior != nullptr && std::any_of(ast.m_groupBy.begin(), ast.m_groupBy.end(), [&](const ibQueryAstExprPtr& key) {
		return key && key->m_kind == ibQueryAstExprKind::Column && ResolvePath(sources, *key) == std::vector{ junior };
	}) ? role : ibBalanceRole::None;
}

// Populate the door from a single SELECT's clauses (projections / GROUP BY / HAVING / WHERE / ORDER /
// DISTINCT). Shared by the top-level execute, nested subqueries, and JOIN queries. The source set
// (1 = single source, >1 = JOIN) drives column resolution. explicitProjection (a subquery's inner
// query OR any multi-source query) PROJECTS plain columns via Select(col, alias) so the output schema
// is explicit; a plain single-source query instead records them in outSchema and reads the result
// column directly. Returns whether the query is in aggregate mode (GROUP BY / aggregate projection).
bool PopulateBuilder(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
                     const std::vector<ibSourceBinding>& sources, ibDataQueryBuilder& b,
                     std::vector<ibQueryOutputColumn>& outSchema, bool asSubquery,
                     const std::vector<ibQueryAstExprPtr>& sourceConditions,
                     std::vector<ibQueryColumnSelect>* outComputedOverRow)
{
	const bool multiSource      = sources.size() > 1;
	const bool explicitProjection = asSubquery || multiSource;
	// (A source no statement of the base reads — computed in memory, or read on another connection — is lowered as any
	//  other: its walks are the statement's too, read in a base in memory beside the tables they go into
	//  (ibQueryComposer::OverMemorySpace, query-one-road.md §7, S4).)
	std::map<ibString, std::shared_ptr<const ibBackendQueryable>> dwJoined; int dwAliasSeq = 0;   // dot-walk join dedup (multi-source projection)

	// ⭐⭐ THE EXPANSION, ARMED FOR THE WHOLE LOWERING — one door, every clause (ExpandDotWalkHere).
	//
	// It sits here rather than beside the WHERE because the SELECT list, the GROUP BY and the sort all
	// walk the same paths and share one dedup map: a prefix joined for the projection must not be
	// joined again for the filter. Armed for a multi-source read.
	const ibDotWalkExpansion dotWalkExpansion{ &b, &dwJoined, &dwAliasSeq };
	const ibDotWalkExpansionScope dotWalkScope(multiSource ? &dotWalkExpansion : nullptr);

	int aggExprSeq = 0;   // names the folds registered from inside an expression (_agg0, _agg1, …)

	// ⭐ THE ONLY PLACE THAT HAS TO COUNT — so it counts for itself.
	//
	// Every other minted column takes its number from something it already has: a twin from the
	// column it stands for, a named query from this run's count of sources, the folds from the
	// position they are already walking. Only an output with nothing behind it has no such
	// number, and one running ordinal over THIS query's outputs is the whole of what it needs — the
	// synthetic column stamps its own kind onto it, which is what makes it negative and distinct.
	ibQueryId outputOrdinal = 0;
	auto nextOutputId = [&outputOrdinal]() { return ++outputOrdinal; };

	// EVERY OUTPUT IS A COLUMN. Where a branch below found a real one (a plain read, or a non-scalar
	// dot-walk leaf reassembled by prefix) it stands; where the value is read BY ALIAS and nothing
	// backs it, one is minted — so the output has an identity and a type like any other column.
	// …and says whether it may be shown — what it is read or computed from (ibQueryOutputColumn::m_available).
	// `minted` keeps which ones were made here: DISTINCT leaves them out (see there).
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> minted;
	auto giveIdentity = [&nextOutputId, &minted](ibQueryOutputColumn& oc) {
		if (oc.m_col != nullptr)
			return;
		oc.m_col = std::make_shared<ibSyntheticOutputColumn>(oc.m_name, oc.m_type, nextOutputId(), ibSourceMetaDataScope::Get(),
		                                                     oc.m_available);
		minted.push_back(oc.m_col);
	};

	// ⭐⭐ IS THIS A FOLDING QUERY — asked as "does anything fold rows", not as "is there a call".
	//
	// A WINDOWED call is a call and folds NOTHING: `SUM(x) OVER (…)` returns a value on every row,
	// which is the whole point of it. Read as "there is a Func", the question answered yes and sent
	// the statement to the aggregate terminal, where a window is not projected at all — so
	// `SELECT Period, SUM(Rate) OVER (ORDER BY Period)` came back with the right number of rows, the
	// plain column filled and the computed one BLANK, and no error anywhere (measured 2026-09-06).
	// A row's place — `RANK(x)`, `RECORDAUTONUMBER()` — is the same shape and was swept up the same way.
	//
	// The right question already exists and is documented as exactly this one
	// (ibQueryMentionsAggregate, "does this expression fold rows"). Asking it here is what keeps the
	// two from drifting — and it reads the whole TREE, so a fold buried inside an expression
	// (`ISNULL(SUM(x), 0)`) is seen, which the kind test on the root node could never be.
	bool aggregate = !ast.m_groupBy.empty();
	for (const ibQueryProjection& p : ast.m_projections)
		if (ibQueryMentionsAggregate(p.m_expr)) aggregate = true;
	// …and a HAVING that folds folds the statement, as in SQL: with no GROUP BY the whole result is one group. Not
	// asked, `SELECT … HAVING SUM(x) = &v` went the read's road, where no HAVING is applied — every row, in silence.
	if (ibQueryMentionsAggregate(ast.m_having)) aggregate = true;

	// ⭐⭐ …AND A FOLDING QUERY IS COMPLETE, OR IT DOES NOT RUN. The aggregate terminal builds its SELECT list from
	// the group keys and the folds alone, so a projection that is neither never reaches the database: the schema
	// declares it, and the caller gets it EMPTY with nothing said. Only the CHECK refused that (query_check,
	// report_query, the constructor), and no road that RUNS a query passed the check — a script's Execute, the
	// composer, a dynamic list, a report (2026-10-01: compose_run ran what query_check refused, and the column
	// came back blank). Here is the one door every SELECT of every road is filled through, nested ones included.
	if (aggregate)
		RefuseUngrouped(ast, sources);
	CheckUnlimitedStringsAreCast(ast, sources);

	// projections -> output schema (+ door select for dot-walk / aggregates / explicit projection)
	outSchema.clear();
	if (ast.m_selectAll) {
		// SELECT * — every column of every source (a JOIN flattens all sides; a single source = its own).
		for (const ibSourceBinding& s : sources)
			for (const std::shared_ptr<const ibBackendQueryColumn>& c : s.m_q->GetQueryColumns()) {
				ibQueryOutputColumn oc;
				oc.m_name = c->GetName();
				oc.m_type = c->GetTypeValueDesc();   // the column IS the output: its type travels whichever way it is read
				oc.m_available = c->IsAvailable();   // …and so does whether it may be shown: the star, materialised
				if (explicitProjection) ProjectPlainColumn(b, oc, c, c->GetName(), multiSource);
				else                    oc.m_col = c;
				giveIdentity(oc);
				outSchema.push_back(oc);
			}
	}
	else {
		int idx = 0;
		for (const ibQueryProjection& p : ast.m_projections) {
			const ibQueryAstExpr& e = *p.m_expr;
			const ibString alias = OutputNameFor(ast, p, idx++);
			ibQueryOutputColumn oc;
			oc.m_name = alias;
			// Whether it may be shown, whichever branch below reads it: every column the expression reads,
			// every hop of every walk — a walk read through its real LEAF included, which answers for itself.
			oc.m_available = IsExprAvailable(sources, p.m_expr);

			// ⭐⭐ A WINDOWED CALL IS A PROJECTED EXPRESSION, NOT AN AGGREGATE. `SUM(x) OVER (…)` folds
			// nothing away — it returns a value on every row — so it goes into the selection as a
			// computed column (ibQueryColumnExprKind::WindowAgg → ibRenderOverClause), and the engine that
			// computes it is the SERVER. An engine without windows is refused: with the OVER dropped, a
			// plain total would stand under the name of a running one.
			if (e.m_kind == ibQueryAstExprKind::Func && (e.m_over || ibIsRankingKeyword(e.m_func))) {
				if (!b.CanPushWindow())
					ThrowQueryException(e.m_line, e.m_col,
						_("this database does not compute window functions - OVER (...) cannot be run here"));
				b.SelectExpr(BuildWindowExprFromAst(sources, e, params), alias);
				oc.m_alias = alias; oc.m_byAlias = true;   // read back by name — a computed column
				// …and of the type the same fold without an OVER has. Untyped, it lay in a temporary table as a column of any type, and
				// arithmetic over it in an ON (`X.W > Y.W - 1`) took a field that held nothing: no rows, with nothing said (2026-12-31).
				oc.m_type = TypeOfExpr(sources, e, params);
				outSchema.push_back(oc);
				continue;
			}

			if (e.m_kind == ibQueryAstExprKind::Func) {
				// Aggregate input: a plain column, a reference dot-walk leaf (SUM(Producer.Weight)), or a
				// COMPUTED expression (SUM(Qty * Price) — the provider lowers it). Over a JOIN as well: the join is
				// read as a composite, and the fold of its columns is the composite's like any other.
				if (e.m_star) {
					b.Aggregate(AggFn(e.m_func), std::shared_ptr<const ibBackendQueryColumn>(), alias, e.m_distinctArg);
				}
				else if (e.m_arg && IsComputedExprAst(*e.m_arg)) {
					b.Aggregate(AggFn(e.m_func), BuildColumnExprFromAst(sources, *e.m_arg, params), alias, e.m_distinctArg);
				}
				// ⭐⭐ AND AN AGGREGATE OVER A CONSTANT IS ORDINARY. `SUM(1)`, `MAX(&Limit)`,
				// `MIN(VALUE(…))` — the argument is a value, not a column, and folding it is perfectly
				// legitimate: SUM(1) counts the rows of each group, MAX of a constant is that constant.
				// The expression builder already speaks literals, parameters, VALUE(), arithmetic and
				// CASE, so this is one more way in rather than a new mechanism - and no source gate,
				// because a constant reads from nothing.
				//
				// 🛑 IT USED TO REACH THE COLUMN PATH AND RESOLVE TO NO COLUMNS AT ALL, and the empty
				// list travelled into the builder, which indexes it: a vector subscript out of range -
				// an assert in Debug, undefined behaviour in Release. A hand-written query CRASHED THE
				// RUNNING APPLICATION (2026-09-03, `SELECT G.Description, SUM(1) FROM Catalog.Goods`),
				// and query_check passed it beforehand, because a name that is not there is not the
				// problem: nothing was checking the SHAPE.
				else if (e.m_arg && e.m_arg->m_kind != ibQueryAstExprKind::Column) {
					b.Aggregate(AggFn(e.m_func), BuildColumnExprFromAst(sources, *e.m_arg, params), alias, e.m_distinctArg);
				}
				else {
					const std::vector<std::shared_ptr<const ibBackendQueryColumn>> argCols = ResolvePath(sources, *e.m_arg);

					// ⚠ AND A COLUMN THAT RESOLVED TO NOTHING IS STILL REFUSED, not passed on: the
					// builder indexes what it is given, so an empty list is a crash rather than an
					// answer. The constant case is handled above; anything else that gets here is a
					// path the sources do not offer.
					if (argCols.empty())
						ThrowQueryException(e.m_line, e.m_col,
							_("%s() has nothing to fold - that argument resolves to no column of the "
							  "tables this query reads."), e.m_func);
					// A dot-walk aggregate input over one source rides the provider's join chain; a JOIN expands SQL leaves - but one
					// through a reference of several kinds, which stays a walk there as a key does (below).
					if (argCols.size() > 1 && multiSource && OwnerOfPathLeaf(sources, *e.m_arg, argCols) != nullptr) {
						// dot-walk aggregate input over a JOIN — expand the ref path into LEFT-join leaves and
						// aggregate the qualified leaf (same mechanism as the TOTALS dimension / projection).
						std::shared_ptr<const ibBackendQueryColumn> dwLeaf =
							ExpandDotWalkHere(sources, argCols, *e.m_arg);
						b.Aggregate(AggFn(e.m_func), dwLeaf, alias, e.m_distinctArg);
					}
					else
						b.Aggregate(AggFn(e.m_func), argCols, alias, e.m_distinctArg);
					if (argCols.size() == 1 && e.m_func == ibQueryKeyword::Sum && !e.m_distinctArg) {
						oc.m_balanceRole = BalanceRoleOfSum(sources, ast, argCols.front());
						oc.m_roleSaid    = oc.m_balanceRole != ibBalanceRole::None;
					}
				}
				oc.m_type = TypeOfExpr(sources, e, params);   // a fold answers too — see TypeOfFold
				oc.m_alias = alias;
				oc.m_byAlias = true;
			}
			else if (e.m_kind == ibQueryAstExprKind::Column) {
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> pathCols = ResolvePath(sources, e);
				// …and through a reference of several kinds over a JOIN too: the GROUP BY below keeps it a walk under its
				// name (#366), and what is grouped under a name is read back by it. Read by the leaf, the cell came back
				// empty (CI 2026-12-21, GroupAndFilterByAFieldOfACompositeReferenceOverAJoin).
				const bool groupedAsWalk = pathCols.size() > 1
					&& (!multiSource || OwnerOfPathLeaf(sources, e, pathCols) == nullptr);
				if (aggregate && groupedAsWalk) {
					// A WALK over one physical source is grouped under a name of its own (GroupedWalkAlias) and
					// read back by it — the flat read's own reading of a walk: a plain scalar by the name, an
					// object reassembled from its spread under the name as a prefix.
					const ibString keyAlias = GroupedWalkAlias(pathCols);
					const ibTypeDescription& ltd = pathCols.back()->GetTypeValueDesc();
					oc.m_alias   = keyAlias;
					oc.m_byAlias = true;
					oc.m_type    = ltd;
					const bool plainScalar = ibReadsBackAsItself(ltd);
					if (!plainScalar) {
						oc.m_objectPrefix = keyAlias;
						oc.m_col          = pathCols.back();
					}
				}
				else if (aggregate) {
					// AGGREGATE mode: a projected column is a GROUP BY key (a non-aggregate output must be
					// grouped). The provider GROUPS BY + projects it (plain or dot-walk leaf) and the result is
					// read back by the leaf column — NOT via SelectPath (the read-path machinery).
					// A dot-walk GROUP BY key over a JOIN expands SQL join leaves; the key IS the leaf column (read
					// back by GetColumnId).
					oc.m_col = (pathCols.size() > 1 && multiSource)
						? ExpandDotWalkHere(sources, pathCols, e)   // JOIN -> expand the ref path, through the one door
						: pathCols.back();
				}
				else if (pathCols.size() == 1 && !explicitProjection) {
					oc.m_col  = pathCols[0];
					oc.m_type = pathCols[0]->GetTypeValueDesc();
				}
				else if (pathCols.size() == 1)
					ProjectPlainColumn(b, oc, pathCols[0], alias, multiSource);   // explicit: under its alias
				else if (multiSource && OwnerOfPathLeaf(sources, e, pathCols) != nullptr) {
					// MULTI-SOURCE dot-walk projection — `SelectPath` is the single-source door's join; a JOIN
					// has none. Expand the path into explicit LEFT-join leaves (ExpandDotWalkJoins) and
					// project the qualified leaf column, read back by alias (a scalar value or a whole reference
					// cell). Paths sharing a prefix reuse one join via dwJoined.
					// ⭐ …ONE KIND AT EVERY HOP (OwnerOfPathLeaf). A walk through a reference of SEVERAL kinds has no one
					// table to join, and was refused here — "must be a single-target reference" (#733) — while over one
					// source it is read from whichever kind the row holds. It takes that road below: the join is read as
					// the composite it is, one source (OverComposite), and its statement walks every kind as one table's.
					std::shared_ptr<const ibBackendQueryColumn> dwLeaf =
						ExpandDotWalkHere(sources, pathCols, e);
					b.Select(dwLeaf, alias);
					oc.m_alias = alias;
					oc.m_byAlias = true;
					oc.m_type = dwLeaf->GetTypeValueDesc();   // the LEAF of the walk is what the output holds
				}
				else {
					b.SelectPath(pathCols, alias);   // records m_dotWalks — the provider's statement joins it
					oc.m_alias = alias;
					oc.m_byAlias = true;
					oc.m_type   = pathCols.back()->GetTypeValueDesc();
					// A NON-scalar leaf (reference / enum / composite) is read by reassembling its full field
					// spread (the provider projects it under the alias prefix). A plain single-primitive scalar
					// keeps the by-alias single-field read. Same type test as the provider's scalar/object split.
					const ibTypeDescription& ltd = pathCols.back()->GetTypeValueDesc();
					const bool plainScalar = ibReadsBackAsItself(ltd);
					if (!plainScalar) {
						oc.m_objectPrefix = alias;
						oc.m_col          = pathCols.back();
					}
				}
			}
			// A SCALAR CALL IS A COMPUTED COLUMN, on exactly the terms arithmetic and CASE are: it answers
			// per row, it has no physical name to be read back by, and it carries its alias. Listed beside
			// them rather than given a branch of its own — one rule for "an expression in the selection",
			// so `YEAR(Date)` groups in an aggregate query the same way `a * b` does.
			//
			// ⭐ ASKED OF THE ONE DOOR, not listed again here: this was a second copy of IsComputedExprAst's
			// list, and a condition in the selection (`Qty > 100 AS Big`) was missing from both.
			else if (IsComputedExprAst(e)) {
				// ⭐⭐ …UNLESS NO ENGINE CAN BE ASKED FOR IT. `PRESENTATION(x)` and `VALUETYPE(x)` are
				// questions put to the VALUE, not readings of a field, so there is nothing to render:
				// the INPUT is projected and the question is answered over the row that came back.
				//
				// Built first and then ASKED (ExprIsAnsweredHere), rather than switched on the written
				// word: `ISNULL(PRESENTATION(x), "-")` is our side too, and a test on the outer call
				// would have said otherwise. In an aggregate query the input is grouped by, exactly as a
				// plain projected column would be — the presentation of a key cannot vary inside its own
				// group, so this decides nothing that grouping by the column itself did not.
				// ⭐⭐ ONE BUILD, ONE ARMING — and the second of each is what was wrong here.
				//
				// A fold inside an expression is not evaluated in place: it is REGISTERED as the
				// aggregate it is and replaced by a reference to the name it will be published under
				// (ibAggregateSink, and the Func case in BuildColumnExprFromAst). That needs the sink
				// armed AT THE BUILD — and this expression was built twice: once here to ask it what
				// it is, once further down to hand it to the builder, with the sink armed only on the
				// second. So `MAX(x) * 2` met the builder unarmed on the FIRST build and was refused
				// as "unsupported", while the road that could have taken it was never reached.
				//
				// Built once, armed once, and every road below reads the SAME expression.
				const ibAggregateSink sink{ &b, &aggExprSeq };
				const ibAggregateSinkScope armed(&sink);
				std::vector<ibValueAskWalk> walks;
				ibQueryColumnExprPtr built;
				{
					const ibValueAskWalksScope walking(&walks);
					built = BuildColumnExprFromAst(sources, e, params);
				}
				// A walk recorded for a question that turned out NOT to be answered here would stand in the tree as a
				// bare leaf of another table — so it is refused in the words it always was.
				if (!walks.empty() && !(built && ExprIsAnsweredHere(built)))
					ThrowQueryException(e.m_line, e.m_col, _("a computed expression takes plain columns (no dot-walk)"));
				if (built && ExprIsAnsweredHere(built)) {
					if (outComputedOverRow == nullptr)
						ThrowQueryException(e.m_line, e.m_col,
							_("this expression is answered over the finished row and cannot be read back here"));
					// Every source column it reads has to be projected, or the question is put to a value that never came
					// back. (The fold's own outputs are read by name and need nothing here.)
					std::vector<std::shared_ptr<const ibBackendQueryColumn>> inputs;
					ibProvider::GatherColumnExprColumns(built, [&inputs](const std::shared_ptr<const ibBackendQueryColumn>& in) {
						if (in != nullptr && std::find(inputs.begin(), inputs.end(), in) == inputs.end())
							inputs.push_back(in);
					});
					ibQueryColumnSelect ours;
					ours.m_expr  = built;
					ours.m_alias = alias;
					// The name an input is projected under goes into the STATEMENT when the read is rendered: a word an
					// engine takes as an identifier — no sign, no leading underscore (`out__vin-1` was a syntax error).
					auto inputAlias = [&nextOutputId]() { return ibString::Format(ibT("vin%d"), static_cast<int>(nextOutputId())); };
					for (const std::shared_ptr<const ibBackendQueryColumn>& in : inputs) {
						// ⭐ A WALKED INPUT ARRIVES AS A WALK IN THE SELECTION WOULD — joined, grouped by where the query
						// folds, and read back the way that road reads it: by its column over a computed source or a
						// join, under a name of its own (an object reassembled under it as a prefix) over one table.
						const auto walked = std::find_if(walks.begin(), walks.end(),
							[in](const ibValueAskWalk& w) { return w.m_leaf == in; });
						if (walked != walks.end()) {
							if (multiSource) {
								const std::shared_ptr<const ibBackendQueryColumn> leaf = ExpandDotWalkHere(sources, walked->m_path, *walked->m_written);
								if (aggregate) b.GroupBy(leaf);
								else           b.Select(leaf, inputAlias());
								ours.m_inputs.push_back({ leaf, ibString(), false });
							}
							else {
								const ibString walkAlias = aggregate ? GroupedWalkAlias(walked->m_path)
								                                     : inputAlias();
								if (aggregate) b.GroupBy(walked->m_path, walkAlias);
								else           b.SelectPath(walked->m_path, walkAlias);
								ours.m_inputs.push_back({ in, walkAlias, !ibReadsBackAsItself(in->GetTypeDesc()) });
							}
							continue;
						}
						// ⭐⭐ IN A FOLD THE INPUT IS A GROUP KEY, and a key comes back under its OWN
						// identity — the column id it always had. So it is grouped by and remembered
						// AS ITSELF; giving it a name of ours here would be inventing a second name
						// for a thing that already has one, and the result has never heard of it.
						//
						// 🛑 That is exactly how it failed, and silently: `DATEDIFF(A.Period,
						// MIN(B.Period), Day)` was projected as `_vinN`, a fold's result carries no
						// such column, so A.Period read as an empty date — and the answer was 739635,
						// the distance from the date zero. A plausible figure and the wrong one
						// (measured 2026-09-06). The reader has always been able to read an input by
						// its column (ibResultRow::Get — "an input with no prefix"); this side was
						// the one naming it something the reader could not find.
						if (aggregate) {
							b.GroupBy(in);
							ours.m_inputs.push_back({ in, ibString(), false });
							continue;
						}
						// ⭐⭐ …AND OUTSIDE A FOLD IT IS READ BY ITS COLUMN TOO. It was remembered under a projection
						// name, `_vinN`, and neither road that reads such a row answers to it: a read of one table
						// is `SELECT *` (or `main.*` beside a walk), where no such name was ever written, and a
						// join was stitched into a table filed by column id, whose name for it is the door's
						// spelling rather than the statement's. Every `PRESENTATION(x)` / `VALUETYPE(x)` came back
						// blank — on a catalog, a register, a join alike (measured 2026-09-17). A multi-source read
						// is still TOLD about the input, or its projection would not bring it at all.
						if (explicitProjection)
							b.Select(in, inputAlias());
						ours.m_inputs.push_back({ in, ibString(), false });
					}
					outComputedOverRow->push_back(std::move(ours));
					oc.m_alias   = alias;
					oc.m_byAlias = true;
					// The schema is read by whoever displays this column, and an output that will not name its type
					// reads as an empty cell: a PRESENTATION is a string and says so, the rest say what they answer with.
					oc.m_type    = TypeOfExpr(sources, e, params);
					giveIdentity(oc);
					outSchema.push_back(oc);
					continue;
				}
				// COMPUTED column (a * b, CASE …). The provider lowers the L3 expression tree + projects it
				// AS the alias — in the base's statement, or in that of a base in memory a computed source
				// is copied into.
				if (aggregate) {
					// ⭐ IN AN AGGREGATE QUERY A COMPUTED PROJECTION IS A GROUP KEY — the very answer the plain
					// column above gets, reached through GroupByExpr because an expression has no physical name
					// to be read back by and must carry its alias. The statement already honours a computed key:
					// it GROUPs BY the lowered tree and projects it (dbTableProvider) — this branch was the only
					// one not using it.
					//
					// AND GROUPING BY IT DECIDES NOTHING. The expression is built from group keys, so inside a
					// group it cannot vary: adding it is "a spelling the server requires", exactly as the
					// dot-walk rule below says of `Producer.Region` beside `Producer`. One rule, now stated for
					// expressions too, instead of a refusal where the rule already had the answer.
					//
					// 🛑 `ISNULL(Balance, 0) AS Rest` beside `SUM(Qty) AS Needed` — ordinary SQL, written by a
					// stock control that has to read a missing row as zero — was refused outright, and the
					// posting that asked it failed with a sentence about the platform instead of an answer
					// (Max, 2026-09-03: "ISNULL is normal, the platform must support it").
					// ⭐⭐ AN EXPRESSION THAT MENTIONS A FOLD IS NOT A GROUP KEY — it is an output computed
					// AFTER the fold, and that is the whole difference. It does not need a branch of its
					// own: the fold was replaced at the build above by a reference to the name it is
					// published under, and `ExprIsAnsweredHere` says yes to exactly that — so it left on
					// the road above, alongside PRESENTATION, with its plain columns projected and
					// grouped by. Two roads for one question, and the second one was the poorer of the
					// two: it attached the expression with no inputs at all, so `DATEDIFF(A.Period,
					// MIN(B.Period), Day)` had nowhere to read A.Period from.
					//
					// 🛑 The shape used to be refused outright: `ISNULL(MIN(Period), &Till)` — a stock
					// statement's ordinary way of saying "and if there is no next one, use this" — came
					// back as a sentence about the platform (Max, 2026-09-05, the rate-duration scenario).
					b.GroupByExpr(built, alias);
				}
				else {
					b.SelectExpr(built, alias);
				}
				oc.m_type = TypeOfExpr(sources, e, params);   // what the expression answers with — see TypeOfExpr
				oc.m_alias = alias;
				oc.m_byAlias = true;
			}
			else if (e.m_kind == ibQueryAstExprKind::Literal || e.m_kind == ibQueryAstExprKind::Value
			      || e.m_kind == ibQueryAstExprKind::Param) {
				// SELECT 2 AS x / SELECT value(<Kind>.<Name>.<Member>) [AS x] / SELECT &param [AS x] — project a
				// CONSTANT column (a plain literal / an empty ref / a predefined item / a bound &parameter value),
				// resolved now. Common to tag a UNION branch or seed a constant column.
				//
				// ⭐ A PLAIN LITERAL BELONGS HERE and was the odd one out: `2 AS iuytfds` is ordinary SQL, the
				// parser reads it, EvalValue has always answered it — and the projection alone refused, with
				// "unsupported projection expression" on a query that is not wrong (Max, 2026-08-24: "an error
				// that is not an error"). One kind was missing from a list of three that do the same thing.
				//
				// ⭐ AND IT CARRIES ITS TYPE. The value is resolved right here, so the output has no
				// excuse to be untyped: `15 AS x` IS a number and says so. Everything downstream reads
				// the schema — the CTE publishes this type to whoever selects from it, and the value
				// codec needs it to read the field back (a computed output has ONE field and no `_TYPE`
				// beside it, so the tag can only come from what the output IS). Left empty, the read
				// asks for a discriminator that was never projected and degrades to an empty cell —
				// silently, 496 times per report (Max, 2026-08-24).
				//
				// ⭐⭐ …AND A VALUE THAT IS AN OBJECT — a reference, a member, a type — IS ANSWERED OVER THE FINISHED ROW,
				// as `CAST(&P AS Catalog.Goods)` of the same value always was. A computed output is one field (the codec's
				// read of it, columnCodec.cpp), and a reference needs two — its type and its key. Sent to the engine it went
				// out cast to a number, and `SELECT &Article AS Article` — the fixed article of
				// a UNION's branch — came back empty: a report row with no name (#905).
				const ibQueryColumnExprPtr constant = ibQueryColumnExpr::Const(EvalValue(e, params));
				if (constant->m_const.GetType() >= ibValueTypes::TYPE_REFFER) {
					if (outComputedOverRow == nullptr)
						ThrowQueryException(e.m_line, e.m_col,
							_("this expression is answered over the finished row and cannot be read back here"));
					ibQueryColumnSelect ours;
					ours.m_expr  = constant;
					ours.m_alias = alias;
					outComputedOverRow->push_back(std::move(ours));
				}
				else
					b.SelectExpr(constant, alias);
				oc.m_type = TypeOfExpr(sources, e, params);
				oc.m_alias = alias;
				oc.m_byAlias = true;
			}
			else {
				// Named, like its two siblings. This message in particular has a history of being
				// wrong about a query that was not (the note above: `SELECT 2 AS x`), and a refusal
				// that quotes what it refused is the one that makes such a case obvious on sight
				// rather than after a bisect.
				ThrowQueryException(e.m_line, e.m_col,
					ibString::Format(_("unsupported projection expression: %s"), ibRenderQueryExpr(e)));
			}
			giveIdentity(oc);
			outSchema.push_back(oc);
		}
	}

	// GROUP BY — plain column OR a reference dot-walk leaf (GROUP BY Producer.Region). The path overload
	// routes size-1 to a plain key; the provider joins a longer path (single source only — JOIN is A1).
	std::vector<std::vector<std::shared_ptr<const ibBackendQueryColumn>>> groupKeys;   // resolved, for the walk rule below
	for (const ibQueryAstExprPtr& g : ast.m_groupBy) {
		// ⭐ A COMPUTED KEY IS GROUPED BY THE EXPRESSION, not by a column it does not have.
		// `GROUP BY MONTH(Period)` names no field — arithmetic, a CASE and a scalar call all answer
		// per row and have to be grouped as the expression they are (GroupByExpr, the door the
		// projection already uses for the same shape). Sent to ResolvePath instead, a call arrived
		// with an EMPTY path and the resolver indexed into it (Max, 2026-09-05: a debug break in
		// `ResolvePath`, `vector subscript out of range`) — so the guard is here, where the kind is
		// known, and ResolvePath below also refuses an empty path in words rather than dying on it.
		// (A constant is such a key too, the same in every row: `SELECT "Goods" AS Section … GROUP BY "Goods"`.)
		if (g && (IsComputedExprAst(*g) || IsConstantSide(*g))) {
			// …and grouped ONCE. A projection that computes the same expression has already grouped by
			// it (the aggregate branch above sends a computed projection through GroupByExpr), so the
			// key is added here only when the author grouped by something they did not also select.
			// The two are compared as TEXT, through the renderer that writes this language — the same
			// answer the person sees, and cheaper than an equality over trees.
			const ibString written = ibRenderQueryExpr(*g);
			bool alreadyProjected = false;
			int keyIndex = 0;
			for (const ibQueryProjection& p : ast.m_projections) {
				++keyIndex;
				if (p.m_expr && IsComputedExprAst(*p.m_expr) && ibRenderQueryExpr(*p.m_expr) == written) {
					alreadyProjected = true;
					break;
				}
			}
			if (!alreadyProjected)
				b.GroupByExpr(BuildColumnExprFromAst(sources, *g, params),
					ibString::Format(ibT("gk%d"), keyIndex));
			groupKeys.push_back({});
			continue;
		}
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> gcols = ResolvePath(sources, *g);
		// A dot-walk GROUP BY over a JOIN expands SQL join leaves; a single source auto-joins the ref chain.
		// ⭐ …AND ONE THROUGH A REFERENCE OF SEVERAL KINDS stays a walk over a JOIN too, as its projection does (#733): the
		// join is read as the composite it is, one source, whose statement walks every kind. Expanded, it was refused as
		// "must be a single-target reference" (#366).
		if (gcols.size() > 1 && multiSource && OwnerOfPathLeaf(sources, *g, gcols) != nullptr)
			b.GroupBy(ExpandDotWalkHere(sources, gcols, *g));   // JOIN -> expand the ref path, through the one door
		else if (gcols.size() > 1)
			b.GroupBy(gcols, GroupedWalkAlias(gcols));           // a walk keeps a name of its own — see the helper
		else
			b.GroupBy(gcols);
		groupKeys.push_back(gcols);
	}

	// ⭐ A WALK IS FIXED BY WHAT IT WALKS FROM. Group by `Producer` and `Producer.Region` comes with it:
	// one reference value per group, so one region — the field cannot vary inside the group, and making
	// the author list every child of a key he already grouped by is asking him to repeat what he said.
	//
	// SQL does not know that, and would refuse the projection ("must appear in the GROUP BY"). So the
	// key it needs is added HERE, where the fact is known. Grouping additionally by a value that cannot
	// vary within the group changes no result — it is a spelling the server requires, not a decision.
	if (aggregate && !ast.m_selectAll) {
		for (const ibQueryProjection& projection : ast.m_projections) {
			const ibQueryAstExprPtr& e = projection.m_expr;
			if (e == nullptr || e->m_kind != ibQueryAstExprKind::Column || e->m_path.size() < 2)
				continue;
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> pcols = ResolvePath(sources, *e);
			bool extendsAKey = false;
			for (const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& key : groupKeys) {
				if (key.empty() || key.size() >= pcols.size())
					continue;   // an EXACT key is already grouped; a longer one is not this key's child
				bool prefix = true;
				for (size_t k = 0; k < key.size() && prefix; ++k)
					prefix = (key[k] == pcols[k]);
				if (prefix) { extendsAKey = true; break; }
			}
			if (!extendsAKey)
				continue;
			if (pcols.size() > 1 && multiSource && OwnerOfPathLeaf(sources, *e, pcols) != nullptr)   // as a key (above)
				b.GroupBy(ExpandDotWalkHere(sources, pcols, *e));
			else if (pcols.size() > 1)
				b.GroupBy(pcols, GroupedWalkAlias(pcols));
			else
				b.GroupBy(pcols);
			groupKeys.push_back(pcols);   // a second projection walking the same leaf must not add it twice
		}
	}

	// HAVING — the groups' condition. Over a computed source too: its rows are read as a table of a base in memory, and
	// the statement's HAVING filters the groups there as on a server.
	//
	// ⭐⭐ WHERE'S GRAMMAR, OVER FIGURES. The clause is built as a WHERE is, with the aggregate sink armed: each fold in it
	// is declared beside the others and read by the name it is published under (OutputRef), as a fold inside a computed
	// output is — so `SUM(A) + SUM(B) <> 0`, `SUM(ISNULL(A, 0)) <> 0`, `SUM(A) <> 0 OR SUM(B) <> 0` and `SUM(A) > SUM(B)`
	// are one condition each, and the provider writes each named fold into the statement's HAVING. It took only
	// `AGG(field) <op> value` joined by AND, and refused the rest — an expression folded came back as "'' walks through a
	// reference", with no name at all (#873: seven reports of one application, "only items that moved").
	//
	// `Here`: the statement answers the condition over its groups, so a subtree is read into a list here, as for a
	// condition inside an expression — no word is handed to a filter of rows.
	if (ast.m_having) {
		const ibAggregateSink sink{ &b, &aggExprSeq };
		const ibAggregateSinkScope armed(&sink);
		b.Having(BuildWherePredicate(sources, *ast.m_having, params, /*allowDotWalk*/ false, ibHierarchyAnswer::Here));
	}

	// Dot-walk in WHERE / ORDER is realizable only on a single-source, non-aggregate READ (the provider's
	// BuildPageIR builds the reference join + qualifies the leaf). An aggregate / JOIN query rejects it.
	const bool allowDotWalk = !aggregate && !multiSource;
	// ⭐ …EXCEPT A GROUPED READ'S FILTER, which walks now. The aggregate joins it through the chain its GROUP
	// BY keys already ride (ibRefJoinChain::PathConditions, BuildAggregateQuery), and the two roads that
	// could not — ROLLUP totals and the group-level page — decline it to the fold, which reads through the
	// page road. Refused before, because the aggregate's WHERE skipped a condition with a path and the
	// filter would have fallen away: the payroll statement of one store could not be printed (2026-09-11).
	// The ORDER stays as it was: a grouped sort by a walk rides its group key (below), not a join.
	const bool allowWhereDotWalk = !multiSource;

	// (The dot-walk expansion is armed at the top of this function — one door for every clause.)

	// WHERE — a FLAT AND-of-simple WHERE rides the door's verb conditions (plain columns + dot-walk
	// leaves); a BOOLEAN WHERE (OR / NOT / IN / IS NULL) goes through the predicate tree. The tree
	// supports the full boolean for a single source — INCLUDING dot-walk leaves (Compare/LIKE/BETWEEN)
	// when allowWhereDotWalk; the provider joins them. For a JOIN the tree lowers over the composite the
	// join is read as, and a dot-walk leaf there is rejected (allowWhereDotWalk is false).
	if (ast.m_where) {
		// The equalities through a reference, asked of the tables it points into first (AskThroughReferences) — and
		// what is left of the WHERE goes on by the road it would have taken, conjunct by conjunct.
		std::vector<ibQueryPredicatePtr> asked;
		std::vector<ibQueryAstExprPtr>   rest;
		const bool split = AskThroughReferences(sources, ast.m_where, params, asked, rest);
		for (const ibQueryPredicatePtr& condition : asked)
			b.Where(condition);
		const std::vector<ibQueryAstExprPtr> lowered = split ? rest
			: std::vector<ibQueryAstExprPtr>{ ast.m_where };
		for (const ibQueryAstExprPtr& where : lowered) {
			if (IsFlatAndWhere(*where))
				LowerFlatWhere(b, sources, *where, params, allowWhereDotWalk);
			else
				b.Where(BuildWherePredicate(sources, *where, params, allowWhereDotWalk));
		}
	}

	// A VIRTUAL TABLE'S CONDITION ARGUMENT lands here, alongside the written WHERE and by exactly the
	// same road. `Balance(&P, Warehouse = &W)` says "compute the balance over this slice", and the
	// slice IS a condition — so once it is qualified with its source's name (QualifyToSource) there
	// is nothing left to distinguish it from a condition the author typed in WHERE.
	//
	// That is the point: from here the ordinary machinery carries it, and plain conditions are pushed
	// INTO ComputeRows. The balance therefore filters BEFORE folding, which is what an argument of the
	// table means and what a WHERE over the finished result could not do.
	for (const ibQueryAstExprPtr& condition : sourceConditions) {
		if (!condition)
			continue;
		if (IsFlatAndWhere(*condition))
			LowerFlatWhere(b, sources, *condition, params, allowWhereDotWalk);
		else
			b.Where(BuildWherePredicate(sources, *condition, params, allowWhereDotWalk));
	}

	// ORDER BY — plain column or reference dot-walk leaf; the statement joins the walk and sorts on the leaf column.
	const bool allowOrderDotWalk = allowDotWalk;
	// ⭐ AN ORDER NO ENGINE CAN GIVE is not asked of one: when a key names an output answered over the finished row,
	// the whole ORDER is applied once the outputs are known (SortOverRow), every key together.
	const bool sortedOverRow = outComputedOverRow != nullptr && SortsOverRow(ast, *outComputedOverRow);
	for (const ibQueryOrderItem& o : ast.m_orderBy) {
		if (sortedOverRow)
			break;
		const ibQueryAstExprPtr target = ibQuerySortTarget(ast, o.m_expr);
		const ibQueryAstExpr& oe = *target;
		// ORDER BY <expression> — a CASE / arithmetic ("sort by a condition") or a bare constant (value(...) /
		// &parameter): lower it to an EXPRESSION sort — the statement's over a table of the base, computed per row over
		// a source read in memory (the computed provider's sort). A computed sort is no keyset key, so the text-query
		// full read is the user. A plain column / dot-walk keeps the column sort below (it CAN keyset).
		if (IsComputedExprAst(oe)
		    || oe.m_kind == ibQueryAstExprKind::Param
		    || oe.m_kind == ibQueryAstExprKind::Value
		    || oe.m_kind == ibQueryAstExprKind::Literal) {
			if (IsComputedExprAst(oe))
				GateComputedExpr(sources, oe);
			// ⭐ A COMPUTED KEY OF THE GROUPS IS SORTED BY THE NAME IT IS PUBLISHED UNDER, as a fold is (below): written out again its
			// constants are parameters of their own, and an engine does not take it for the expression grouped by (2026-12-31).
			const ibTypeDescription held = aggregate && IsComputedExprAst(oe) ? TypeOfExpr(sources, oe, params) : ibTypeDescription();
			if (aggregate && IsComputedExprAst(oe) && (held.GetClsidCount() == 0 || ibIsPlainScalarType(held))) {
				const ibString written = ibRenderQueryExpr(oe);
				const auto key = std::find_if(ast.m_projections.begin(), ast.m_projections.end(), [&written](const ibQueryProjection& p) {
					return p.m_expr && ibRenderQueryExpr(*p.m_expr).IsSameAs(written, false); });
				if (key == ast.m_projections.end())
					ThrowQueryException(oe.m_line, oe.m_col, ibString::Format(_("ORDER BY %s: select it, and sort by its name"), written));
				b.OrderByOutput(key->m_alias.IsEmpty() ? ibQueryOutputName(*key) : key->m_alias, o.m_ascending);
				continue;
			}
			ibQueryColumnExprPtr sortBy = BuildColumnExprFromAst(sources, oe, params);
			// A value answered over the row that the query does not select has nothing to be sorted by here: no
			// engine can compute it, and the finished row does not hold it.
			if (ExprIsAnsweredHere(sortBy))
				ThrowQueryException(oe.m_line, oe.m_col, ibString::Format(
					_("ORDER BY %s: select it, and sort by its name"), ibRenderQueryExpr(oe)));
			b.OrderByExpr(std::move(sortBy), o.m_ascending);
			continue;
		}
		// ⭐⭐ A PATH THAT WAS GROUPED BY CAN BE SORTED BY. The gate above forbids a reference walk in
		// an aggregate query because the join it needs is built only on the single-source read path
		// — true in general, and false for exactly this case: GROUP BY has ALREADY built that join
		// for this very path, so the leaf is there to sort on and the SQL is valid (the key is in
		// the GROUP BY, which is what the server asks of a sorted column).
		//
		// 🛑 `SELECT Ref.Number, COUNT(*) … GROUP BY Ref.Number ORDER BY Ref.Number` is how anybody
		// writes this, and it was refused while the same query without the ORDER worked (measured
		// 2026-09-02). The rule is not "no walking under an aggregate"; it is "no walking to a place
		// nothing grouped by".
		bool ridesAGroupKey = false;

		if (aggregate && !groupKeys.empty()
			&& oe.m_kind == ibQueryAstExprKind::Column && oe.m_path.size() > 1) {

			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> ocols = ResolvePath(sources, oe);

			for (const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& key : groupKeys) {

				if (key.empty() || key.size() > ocols.size())
					continue;

				// The same prefix rule the projection uses above: a key fixes everything it walks
				// INTO, so `Producer` as a key makes `Producer.Region` a sortable leaf as well.
				bool prefix = true;
				for (size_t k = 0; k < key.size() && prefix; ++k)
					prefix = (key[k] == ocols[k]);

				if (prefix) { ridesAGroupKey = true; break; }
			}
		}

		// …AND THE REFUSAL SAYS THE RULE THAT ACTUALLY APPLIES. The shared guard below answers "needs
		// a single, non-aggregate source", which is the truth about a WHERE and only half of it
		// here: an aggregate query CAN sort by a walked path, provided it grouped by that path.
		// Told at the callsite, because this is the only place that knows what was grouped.
		if (aggregate && !allowOrderDotWalk && !ridesAGroupKey
			&& oe.m_kind == ibQueryAstExprKind::Column && oe.m_path.size() > 1) {

			ibString path;
			for (const ibString& segment : oe.m_path)
				path += (path.IsEmpty() ? ibString() : ibString(ibT("."))) + segment;

			ThrowQueryException(oe.m_line, oe.m_col, ibString::Format(
				_("ORDER BY '%s' needs that path among the GROUP BY keys - a grouped query can only "
				  "sort by what it grouped by. Add it to GROUP BY, or sort by one of the keys."),
				path));
		}

		// ⭐⭐ SORTING BY A FOLD — `ORDER BY SUM(Qty) DESC`, or by the NAME that fold was given
		// (`SUM(Qty) AS Total … ORDER BY Total`). Both are the same request and both name something
		// that exists only after the grouping, so neither can be resolved as a column of a source:
		// the first came back "expected a column", the second "unknown attribute 'Total' on source
		// 'M'" — about the alias the query itself had just written (2026-09-04). A TOP-N report is
		// made of this sentence, so the language has to be able to say it.
		//
		// Matched against the OUTPUT, which is the only place an aggregate has a name: by the alias
		// when the author sorted by one, and by the rendered call when they repeated it.
		if (aggregate) {
			ibString folded;
			if (oe.m_kind == ibQueryAstExprKind::Column && oe.m_path.size() == 1) {
				// ⚠ ASKED OF THE PROJECTION, NOT OF THE SCHEMA. Every output carries a column by now
				// (an aggregate gets a synthetic one), so "has no source column" no longer tells a fold
				// from a field — what does is whether the projection this name belongs to FOLDS.
				for (const ibQueryProjection& p : ast.m_projections) {
					if (!p.m_expr || !ibQueryMentionsAggregate(p.m_expr))
						continue;
					const ibString name = p.m_alias.IsEmpty() ? ibQueryOutputName(p) : p.m_alias;
					if (name.IsSameAs(oe.m_path.front(), false)) { folded = name; break; }
				}
			}
			else if (ibQueryMentionsAggregate(o.m_expr)) {
				const ibString written = ibRenderQueryExpr(oe);
				for (const ibQueryProjection& p : ast.m_projections)
					if (p.m_expr && ibRenderQueryExpr(*p.m_expr).IsSameAs(written, false)) {
						folded = p.m_alias.IsEmpty() ? ibQueryOutputName(p) : p.m_alias;
						break;
					}
				if (folded.IsEmpty())
					ThrowQueryException(oe.m_line, oe.m_col,
						_("ORDER BY an aggregate sorts by one this query SELECTS - add it to the selection (SUM(x) AS Total) and sort by that name"));
			}
			if (!folded.IsEmpty()) {
				b.OrderByOutput(folded, o.m_ascending);
				continue;
			}
		}

		// …OVER A JOIN THE KEY WAS JOINED, and its leaf is what the statement groups by, a plain column (above): the sort
		// asks for the same leaf. Left a walk, it named nothing the statement grouped by, and the provider left the sort
		// out without a word: `GROUP BY C.Ref.Price ORDER BY C.Ref.Price, Total` came back by the total alone.
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols =
			ResolveWhereTarget(sources, oe, allowOrderDotWalk || (ridesAGroupKey && !multiSource));
		if (ridesAGroupKey && cols.size() == 1)
			b.GroupBy(cols[0]);   // …which a sort walking on from a key adds: the key fixes it, so the groups stay the same

		// ⭐ …A REFERENCE OVER SEVERAL SOURCES SORTS BY ITS KIND'S ORDER TOO — by the walk to it, as over one source (there the
		// builder's OrderBy asks for it itself): the join is read as the composite it is, one source, and its statement walks
		// on from the reference, of one kind or of several. Joined here instead, the kind was one more source to copy where
		// the statement is read in memory, and its order, which has no field of its own, was not among what was copied:
		// `Column unknown: fld1031_S` (#967). Not in a grouped statement, where a sort may name only what it groups by.
		if (multiSource && cols.size() == 1 && b.GetGroupBy().empty() && b.GetAggregates().empty()) {
			const std::shared_ptr<const ibBackendQueryable> first = sources.front().m_q;
			if (const std::shared_ptr<const ibBackendQueryColumn> by = first->GetProvider().ResolveReferenceSortColumn(first, cols[0]))
				b.OrderBy({ cols[0], by }, o.m_ascending);
		}

		if (cols.size() > 1) b.OrderBy(cols, o.m_ascending);
		else                 b.OrderBy(cols[0], o.m_ascending);
	}

	if (ast.m_distinct) {
		// ⭐ WITH THE COLUMNS IT DISTINGUISHES BY — the OUTPUT is what "duplicate" is a question
		// about, and this is the only tier that knows what the output is. A single-source read
		// projects nothing (the result reads columns off the source), so without this the provider
		// could only compare whole rows — key included, and a key never repeats.
		//
		// A computed / constant output has no column to name; those stay out of the list, and a
		// query made ONLY of them dedupes the way it always did (the whole projected row).
		//
		// ⚠ AND NOT AT ALL WHEN AN OUTPUT IS ANSWERED OVER THE FINISHED ROW (`VALUETYPE(x)`, `PRESENTATION(x)`).
		// Its column is ours — a name the table has never had — and handed to the door it became the
		// statement's whole projection: `SELECT DISTINCT T AS T FROM AccumulationRegister1130`, refused with
		// "Column unknown" (2026-09-17). Nor would deduplicating by its INPUT be the answer: two recorders
		// of one type are two rows there and one row here. Such a statement dedupes after the question is
		// answered (ExecuteStatement, DedupeOverRow).
		const bool answeredOverRow = outComputedOverRow != nullptr && !outComputedOverRow->empty();
		if (!answeredOverRow) {
			// ⚠ NOT A COLUMN THE SCHEMA MINTED (a constant, a computed output — `minted`, above). While columns were
			// handed out bare it lived as long as the schema, and a declared query's schema dies with the function that
			// declared it while the door lives on in the WITH: kept here it was a dangling pointer the renderer asked
			// "are you synthetic?" — `SELECT DISTINCT W, 1 AS N` nested, a crash (2026-09-29). Nothing needs it: every
			// provider skips a synthetic column here (its value is projected as the expression it is), and the fold in
			// memory dedupes by the computed outputs too.
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> by;
			by.reserve(outSchema.size());
			for (const ibQueryOutputColumn& oc : outSchema)
				if (oc.m_col != nullptr && std::find(minted.begin(), minted.end(), oc.m_col) == minted.end()
				 && std::find(by.begin(), by.end(), oc.m_col) == by.end())
					by.push_back(oc.m_col);
			b.Distinct(std::move(by));
		}
	}

	StampBalanceRoles(ast, sources, outSchema);
	return aggregate;
}

// Build a SELECT's CORE (projections / FROM / WHERE / GROUP — NOT order/totals/unions) into an inner
// door and wrap it in ibSubqueryQueryable (owned in `owner`). Used for a subquery source AND for each
// branch of a UNION (the branch is itself a sub-SELECT). The wrapper exposes the branch's output
// columns (by their Select alias) — so the outer query / the UNION matches columns by name.
// ⭐⭐ THE STACK OF A UNION, built into `b` — ONE builder for both places a union is read. The first
// branch's core is wrapped as a queryable and read as the union's columns (by name); every further branch
// is checked for width against it and stacked under it with its own UNION / UNION ALL flag. Returns the
// first branch, whose columns ARE the union's.
//
// 🛑 IT LIVED ONLY IN THE STATEMENT ROAD (LowerUnion), and the other reader of a union - a SUBQUERY,
// `FROM (… UNION ALL …) AS x` - built its source from the first branch alone and dropped the rest
// without a word. The composer wraps every author's query exactly that way, so a report over a union
// showed half its rows: the payroll demo's statement lost its whole income-tax branch and summed to the
// accruals alone (2026-09-10). A `Query` over the same text was right, which is what made it look like
// the report's fault.
//
// `branchOf` — a branch as the source the stack reads (BuildUnionStack, below): null, and there is no stack.
static std::shared_ptr<const ibBackendQueryable> StackUnion(const ibQuerySelect& ast, ibDataQueryBuilder& b,
	std::vector<ibQueryOutputColumn>& outSchema,
	const std::function<std::shared_ptr<const ibBackendQueryable>(const ibQuerySelect&)>& branchOf)
{
	// First branch = ast's CORE (strip the whole-union ORDER / TOTALS / the union list itself).
	// Its TOP is stripped too: on the first core it means the WHOLE-union limit (like the trailing
	// ORDER BY) and applies to the whole; a later branch's TOP limits that branch only.
	ibQuerySelect core0 = ast;
	core0.m_orderBy.clear();
	core0.m_unions.clear();
	core0.m_totalsBy.clear();
	core0.m_totalsAggregates.clear();
	core0.m_totalsOverall = false;
	core0.m_hasTotals = false;
	core0.m_top = 0;

	const std::shared_ptr<const ibBackendQueryable> b0 = branchOf(core0);
	if (b0 == nullptr)
		return nullptr;

	b.From(b0);   // the branch is owned by the builder too, and travels on to the result it stamps
	b.Allowed(ast.m_allowed);   // the flag reaches every read of this statement, the stack included

	// The union's output = the first branch's columns (read back by name); each is the output schema.
	outSchema.clear();
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : b0->GetQueryColumns()) {
		if (c == nullptr) continue;
		b.Select(c, c->GetName());
		ibQueryOutputColumn oc; oc.m_name = c->GetName(); oc.m_alias = c->GetName(); oc.m_byAlias = true;
		oc.m_available = c->IsAvailable();   // the first branch's column carries its own answer
		oc.m_type = c->GetTypeValueDesc();   // …and its type, the later ones add to (below)
		outSchema.push_back(oc);
	}

	// Each branch carries its UNION-vs-ALL flag: plain UNION dedupes the accumulated rows at its
	// operator (SQL left-assoc semantics), UNION ALL keeps duplicates.
	//
	// ⭐⭐ EVERY BRANCH SELECTS THE SAME NUMBER OF COLUMNS, and this is where that is checked.
	//
	// Unchecked, a mismatch reached the SERVER, which answered in its own words about its own
	// generated column names — a message that names nothing the author wrote and points at no line
	// of their query. Worse, some engines do not refuse at all: they line the columns up by position
	// and hand back a result where one branch's value sits under another branch's heading, which is
	// not an error anywhere and is wrong everywhere.
	//
	// So the count is compared here, against the FIRST branch (whose columns are the union's own
	// output), and the complaint names both numbers and the branch that differs.
	int branchNumber = 1;
	for (const std::shared_ptr<ibQuerySelect>& u : ast.m_unions) {
		// ⭐ A LATER BRANCH IS NAMED BY THE FIRST, POSITION BY POSITION — the way a union is read, and the
		// way it is written: `SELECT a AS Amount … UNION ALL SELECT -b …` names its columns once. The
		// stack lines branches up BY NAME, so a later column that carried no alias (or another one)
		// matched nothing and arrived EMPTY - a tax branch of `-D.Result` summed to zero without a word
		// (the payroll demo, 2026-09-10). Where the branch lists its columns one by one, each is given
		// the first branch's name at its position; a `*` branch keeps the names its source gives.
		ibQuerySelect branch = *u;   // its ALLOWED the statement's where the statement says it (ibQueryRewrite: PassAllowedDown)
		const bool listed = !branch.m_selectAll && branch.m_projections.size() == outSchema.size()
			&& std::none_of(branch.m_projections.begin(), branch.m_projections.end(),
				[](const ibQueryProjection& p) { return p.m_star; });
		if (listed)
			for (size_t i = 0; i < branch.m_projections.size(); ++i)
				branch.m_projections[i].m_alias = outSchema[i].m_name;

		const std::shared_ptr<const ibBackendQueryable> bn = branchOf(branch);
		if (bn == nullptr)
			return nullptr;
		branchNumber++;

		size_t width = 0;
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : bn->GetQueryColumns())
			if (c != nullptr) width++;

		if (width != outSchema.size())
			ThrowQueryException(0, 0, ibString::Format(
				_("UNION branch %d selects %u column(s) while the first selects %u - every branch of a "
				  "union must select the same columns, in the same order"),
				branchNumber, static_cast<unsigned int>(width), static_cast<unsigned int>(outSchema.size())));

		// ⭐ A COLUMN HOLDS THE VALUES OF EVERY BRANCH — one type, folded branch by branch as a CASE folds its arms
		// (Union): a branch that gives no value adds nothing, the first that gives one types a column left untyped.
		// `NULL AS CorrAccount` in the first branch, the accounts in the next: read as the first branch's, a reader over the
		// union — a report's nested source — met a column of no type, and grouped by it, put every row under one empty key while
		// the values themselves came through (#738). `SUM(0)` in the first branch is a whole number, the next branch's sums have
		// decimals, and a nested query over the union read them to the first branch's scale: 3654.769 came back as 3655 (#831).
		// Each was a road of its own, and a third branch after a NULL one was widened by neither.
		//
		// 🛑 A CLASS LEFT OUT IS A VALUE LOST: the reader over the union takes it for one that is not the column's. `FROM
		// (SELECT S.Ref … UNION ALL SELECT R.Ref …) AS T` gave every receipt of the second branch as an empty reference
		// (2026-12-26), and `FROM (SELECT 7 AS D … UNION ALL SELECT S.Good …)` every good, with no word (2026-12-29) — while the
		// same union standing alone gave them: the output is laid out for every class its branches give (ibComposedQueryColumn).
		size_t at = 0;
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : bn->GetQueryColumns()) {
			if (c == nullptr) continue;
			if (at < outSchema.size())
				outSchema[at].m_type = outSchema[at].m_type.Union(c->GetTypeValueDesc());
			++at;
		}

		b.Union(bn, ibEmptyString, /*keepDuplicates*/ u->m_unionAll);
	}
	return b0;
}

// WHETHER A SERVER STACKS THESE BRANCHES AS THEY ARE KEPT — each column in all of them a spread under a tag, or in all of them the
// one field a statement computed, of one type. A `0` beside an attribute is one field beside several, and a NULL has none:
// those are lined up as values, in memory.
static bool AreUnionColumnsAlike(const std::vector<std::shared_ptr<const ibBackendQueryable>>& branches)
{
	if (branches.empty())
		return false;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> first = branches.front()->GetQueryColumns();
	return std::all_of(branches.begin(), branches.end(), [&first](const std::shared_ptr<const ibBackendQueryable>& branch) {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns = branch->GetQueryColumns();
		return columns.size() == first.size() && std::equal(columns.begin(), columns.end(), first.begin(),
			[](const std::shared_ptr<const ibBackendQueryColumn>& column, const std::shared_ptr<const ibBackendQueryColumn>& of) {
				if (column->GetTypeDesc().ContainType(g_valueNullCLSID) || ibIsTaggedColumn(*column) != ibIsTaggedColumn(*of))
					return false;
				return ibIsTaggedColumn(*column) || (column->GetColumnKind() == ibBackendQueryColumn::Kind::Computed
					&& column->GetTypeDesc().GetClsidCount() == 1 && column->GetTypeDesc().GetClsidList() == of->GetTypeDesc().GetClsidList());
			});
	});
}

// ⭐ THE SERVER STACKS WHAT IT READS: each branch is declared to it on `b` (DeclareNamedResultAsCte), and the union is one
// statement over the declarations - the first of them. Null - one of them is computed in memory, or keeps a column otherwise
// than another does, and what `b` was given is no statement.
static std::shared_ptr<const ibBackendQueryable> DeclareUnionBranches(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
	ibDataQueryBuilder& b, std::vector<ibQueryOutputColumn>& outSchema, ibSubqueryOwner& owner)
{
	const std::shared_ptr<const ibBackendQueryable> first = StackUnion(ast, b, outSchema, [&](const ibQuerySelect& branch) {
		return DeclareNamedResultAsCte(b, ibString(), branch, params, owner, ibSubqueryReader::ByPlace); });
	std::vector<std::shared_ptr<const ibBackendQueryable>> branches;
	return first != nullptr && b.GetSources(branches) && AreUnionColumnsAlike(branches) ? first : nullptr;
}

// THE BRANCHES OF A UNION AND THEIR STACK — declared where they can be (DeclareUnionBranches); otherwise every branch is its rows
// and the stack is made of those.
std::shared_ptr<const ibBackendQueryable> BuildUnionStack(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
                                                          ibDataQueryBuilder& b, std::vector<ibQueryOutputColumn>& outSchema,
                                                          ibSubqueryOwner& owner)
{
	ibDataQueryBuilder declared;
	if (const std::shared_ptr<const ibBackendQueryable> first = DeclareUnionBranches(ast, params, declared, outSchema, owner)) {
		b = declared;
		return first;
	}
	return StackUnion(ast, b, outSchema, [&](const ibQuerySelect& branch) -> std::shared_ptr<const ibBackendQueryable> {
		return WrapSelectAsQueryable(branch, params, owner, ibSubqueryReader::ByPlace); });
}

// ⭐ …AND THE STACK READ AS ONE SOURCE — the other half of reading a union, for whoever reads it as a table: a nested
// query over it (`FROM (… UNION ALL …) AS x`), its own TOTALS and ORDER BY (WithSelectOneLevelDown). The first
// branch's columns are published by name, as the stack selects them; `top` limits the whole union. A column whose type
// does not hold every branch's values takes the one the stack's schema folded for it (BuildUnionStack).
std::shared_ptr<ibSubqueryQueryable> WrapUnionStack(const ibDataQueryBuilder& stack, const ibBackendQueryable& first,
                                                    const std::vector<ibQueryOutputColumn>& schema, long top,
                                                    ibSubqueryOwner& owner)
{
	std::vector<ibSubqueryOutput> published;
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : first.GetQueryColumns()) {
		if (c == nullptr) continue;
		ibSubqueryOutput out;
		out.m_name  = c->GetName();
		out.m_alias = c->GetName();   // the stack selects each column under its own name
		out.m_type  = c->GetTypeValueDesc();
		if (published.size() < schema.size())
			out.m_type = schema[published.size()].m_type;   // what holds every branch's values (StackUnion)
		out.m_available = c->IsAvailable();
		out.m_balanceRole = c->GetBalanceRole();
		out.m_periodRank  = c->GetPeriodRank();
		published.push_back(out);
	}
	std::shared_ptr<ibSubqueryQueryable> wrapped = std::make_shared<ibSubqueryQueryable>(stack, top, published);
	owner.push_back(wrapped);
	return wrapped;
}

// ⭐⭐ A NESTED QUERY THE STATEMENT ROAD ANSWERS — when it DISTINCTs or groups by an output answered over its finished
// rows (a CAST that re-types a value, a VALUETYPE). Those steps come after the read, where a statement's own result
// takes them (DedupeOverRow, RefoldOverRow); a nested query read through a door has no such place. So its rows are the statement's: run as a query of its own when they are first READ — never while the
// query around it is only described — and drained as a temp table is (DrainIntoSnapshot, columns numbered 1 on).
class ibStatementRowsQueryable : public ibBackendQueryable
{
public:
	ibStatementRowsQueryable(const ibQuerySelect& sel, const std::map<ibString, ibValue>& params,
	                         const std::vector<ibQueryOutputColumn>& schema, const ibMetaData* metaData)
		: m_sel(std::make_shared<ibQuerySelect>(sel)), m_params(params), m_metaData(metaData)
	{
		for (size_t i = 0; i < schema.size(); ++i)
			m_columns.push_back(std::make_shared<ibTempColumn>(schema[i].m_name, schema[i].GetTypeDesc(),
			                                                   static_cast<ibQueryId>(i + 1), metaData));
	}

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override
	{
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
		for (const std::shared_ptr<ibTempColumn>& c : m_columns)
			out.push_back(c);
		return out;
	}
	bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const override
	{
		for (const std::shared_ptr<ibTempColumn>& c : m_columns)
			if (c == col)
				return true;
		return false;
	}

	ibBackendQueryProvider& GetProvider() const override { return ibComputedProviderInstance(); }
	const ibMetaData* GetMetaData() const override { return m_metaData; }   // the query's, as a temp table's
	ibString GetQueryTableName() const override { return ibEmptyString; }
	ibQueryId GetQueryTableId()    const override { return 0; }

	ibQueryRamTable ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const override
	{
		const ibSourceMetaDataScope application(m_metaData);
		std::vector<ibQueryOutputColumn> schema;
		ibDataQueryResult read = ibQueryLowering::Execute(*m_sel, m_params, schema);
		return DrainIntoSnapshot(read, schema);
	}

private:
	std::shared_ptr<const ibQuerySelect>        m_sel;
	std::map<ibString, ibValue>                 m_params;
	const ibMetaData*                           m_metaData = nullptr;
	std::vector<std::shared_ptr<ibTempColumn>>  m_columns;
};

std::shared_ptr<ibSubqueryQueryable> WrapSelectAsQueryable(const ibQuerySelect& sel,
                                                const std::map<ibString, ibValue>& params,
                                                ibSubqueryOwner& owner, ibSubqueryReader reader)
{
	// ⭐⭐ A JOIN IS NO LONGER REFUSED HERE EITHER, and the CTE road's own note says why it never
	// should have been: the refusal was about the DOOR and not about the query. This road opened its
	// inner door on ONE source by hand, so a joined select had nowhere to put the second table — and
	// the blanket "a subquery may not use JOIN" was that gap wearing a rule's clothes.
	//
	// 🛑 THE TWIN ROAD WAS FIXED AND THIS ONE WAS NOT. DeclareNamedResultAsCte moved to
	// BuildSourceTree and lost the same refusal; the rows road kept it, and every reader that lands
	// here — a UNION branch, `FROM (SELECT …) AS x`, and the COMPOSER, which wraps its author's query
	// as a nested source — went on being told that a perfectly ordinary query was not allowed.
	//
	// What that cost, in the words of the person it happened to: a report whose query joined two
	// virtual tables saved, applied, and then refused at RUN time with a message about a subquery
	// and a UNION they had never written (2026-09-09). The query was legitimate. The door was not.
	//
	// TOTALS STAYS REFUSED, deliberately: BuildSourceTree builds FROM and JOINs, and hierarchical
	// subtotals are a different mechanism that this wrapper still has no place for. Lifting both
	// because one was proved would be trading a measured fix for a guess.
	if (sel.m_hasTotals)
		ThrowQueryException(0, 0, _("a subquery / UNION branch may not use TOTALS yet"));

	// A UNION IS WRAPPED WHOLE — every branch stacked by the one builder of a union (BuildUnionStack),
	// its columns published by name as the statement road reads them. It used to fall through to the
	// single-source road below, which read the first branch only.
	if (!sel.m_unions.empty()) {
		ibDataQueryBuilder stack;
		std::vector<ibQueryOutputColumn> stackSchema;
		const std::shared_ptr<const ibBackendQueryable> first = BuildUnionStack(sel, params, stack, stackSchema, owner);
		return WrapUnionStack(stack, *first, stackSchema, sel.m_top, owner);   // TOP = the whole union's limit
	}

	ibDataQueryBuilder inner;
	// SELECT ALLOWED travels DOWN, as a declared query's does (DeclareNamedResultAsCte): this door reads the restricted
	// source, and a branch the reader may not read is then a branch of no row rather than a refusal of the whole union.
	inner.Allowed(sel.m_allowed);

	std::vector<ibQueryOutputColumn> innerSchema;
	// ⭐ THE WHOLE SOURCE TREE, BY THE ONE BUILDER THAT BUILDS ONE — FROM plus every JOIN, the
	// ref-path joins, the cross joins, the ON key rules, the duplicate-alias check and the
	// self-join wrapping. It is the statement road's own BuildSourceTree, so a subquery now reads
	// its sources exactly as an ordinary query does, and a rule added there arrives here without
	// being written twice.
	//
	// It also carries the binding rule this road used to spell out by hand: a source is bound by
	// ibQuerySourceName — the alias if written, the last segment of the name if not — so an
	// unaliased source's own qualified fields resolve instead of landing against the empty string.
	std::vector<ibSourceBinding> innerSources;
	std::vector<ibQueryAstExprPtr> innerSourceConditions;   // conditions written INSIDE a virtual table call
	BuildSourceTree(sel, params, owner, innerSources, inner, &innerSourceConditions);

	// A FOLDING inner (GROUP BY, with or without aggregate projections) is fine: the wrapper reads the
	// fold off the builder and ComputeRows runs SelectAggregate — the unpaged, full-spread read a
	// grouped query needs. The outer's pushed-down conditions post-filter the materialised rows.
	//
	// ⭐ AN OUTPUT ANSWERED OVER THE FINISHED ROW — `CAST(V.Item AS Catalog.Goods)` over a value table, a
	// PRESENTATION — is answered by the wrapper as the statement's result answers it: the inner read is told
	// the list (ibSubqueryQueryable::SetComputedOverRow) and the column is read back by its name. It was
	// refused here ("cannot be read back"), so the outer query could not filter by a column it had typed.
	std::vector<ibQueryColumnSelect> overRow;
	const ibQuerySelectPtr spelled = WithStarsSpelled(sel, innerSources);
	const ibQuerySelect& listed = spelled ? *spelled : sel;
	const ibQuerySelectPtr carried = reader == ibSubqueryReader::ByName ? WithBalanceFieldsCarried(listed, innerSources) : nullptr;
	const ibQuerySelect& read = carried ? *carried : listed;
	PopulateBuilder(read, params, innerSources, inner, innerSchema, /*asSubquery*/true, innerSourceConditions, &overRow);
	StampRowKey(sel, innerSchema, inner);
	// …and where it also DISTINCTs or groups by one, the statement road reads it whole (ibStatementRowsQueryable)
	// and the wrapper stands over those rows, published as the statement names them. (No ORDER BY reaches here:
	// the parser keeps it to a statement.)
	if (!overRow.empty() && (sel.m_distinct || GroupsOverRow(sel, overRow))) {
		const auto rows = std::make_shared<ibStatementRowsQueryable>(read, params, innerSchema, ibSourceMetaDataScope::Get());   // with the moments carried, as the schema has them
		ibDataQueryBuilder over;
		over.From(rows);
		std::vector<ibSubqueryOutput> published;
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns = rows->GetQueryColumns();
		for (size_t i = 0; i < columns.size(); ++i) {
			ibSubqueryOutput out;
			out.m_name      = columns[i]->GetName();
			out.m_col       = columns[i];
			out.m_type      = columns[i]->GetTypeDesc();
			out.m_available = innerSchema[i].m_available;
			out.m_balanceRole = innerSchema[i].GetBalanceRole();
			out.m_periodRank  = innerSchema[i].GetPeriodRank();
			published.push_back(out);
		}
		std::shared_ptr<ibSubqueryQueryable> wrapped =
			std::make_shared<ibSubqueryQueryable>(over, /*TOP is the statement's own*/ 0, published);
		owner.push_back(wrapped);
		return wrapped;
	}

	// ibSubqueryQueryable copies the inner door (shares its owned raw columns via shared_ptr), so the
	// local 'inner' may die here — the copy is self-sufficient. The wrapper itself lives in 'owner'.
	// sel.m_top (SELECT TOP n in the branch / subquery) limits the materialised rows.
	// ⭐ THE WRAPPER IS TOLD ITS OUTPUT. `innerSchema` is exactly what this select produces — the name
	// of each field and how it is read — and it was being thrown away, leaving the wrapper to work the
	// same thing out from the door's internals. It could not: a dot-walk has no column of its own, a
	// GROUP BY key never enters the select list, a computed expression has neither. Each of those came
	// back as "unknown attribute" about a field the inner query plainly names.
	std::vector<ibSubqueryOutput> published;
	published.reserve(innerSchema.size());
	for (const ibQueryOutputColumn& oc : innerSchema) {
		ibSubqueryOutput out;
		out.m_name         = oc.m_name;
		out.m_col          = oc.m_col;
		out.m_alias        = oc.m_byAlias ? oc.m_alias : ibString();
		out.m_objectPrefix = oc.m_objectPrefix;
		out.m_type         = oc.m_type;
		out.m_available    = oc.m_available;  // …and whether what it reads may be shown — not its leaf's word alone
		out.m_balanceRole  = oc.GetBalanceRole();   // …and what it is in a balance — its ROLE, else its column's
		out.m_periodRank   = oc.GetPeriodRank();
		published.push_back(out);
	}

	// SHARED FROM BIRTH — the wrapper owns the columns it publishes, and everything downstream that
	// names one of them (the builder, the result it stamps, the output schema) takes a share rather
	// than a bare pointer. `owner` is simply the run's own share.
	std::shared_ptr<ibSubqueryQueryable> wrapped =
		std::make_shared<ibSubqueryQueryable>(inner, sel.m_top, published);
	wrapped->SetComputedOverRow(std::move(overRow));
	owner.push_back(wrapped);
	return wrapped;
}

// THE SOURCES OF A SELECT NOT BOUND YET (RewriteAsks), for a question about its fields: a table as it stands, a nested query as a
// source of the columns it gives — described, nothing read. A check leaves such a query opaque (BuildCheckSources) and says no of
// a select that reads nothing else: a window over `(SELECT D.Ref AS R …)` alone walked the documents by their keys (2026-12-31).
std::vector<ibSourceBinding> DescribedSources(const ibQuerySelect& sel, const std::map<ibString, ibValue>& params)
{
	std::vector<ibSourceBinding> sources;
	BuildCheckSources(sel, params, sources, /*reportMissing*/false, /*tolerateOpaque*/true);
	const auto describe = [&params](const ibQuerySource& source, ibSourceBinding& binding) {
		if (!source.m_subquery)
			return;
		std::vector<ibQueryOutputColumn> schema;
		ibQueryLowering::DescribeOutput(*source.m_subquery, params, schema);
		binding.m_q = std::make_shared<ibStatementRowsQueryable>(*source.m_subquery, params, schema, ibSourceMetaDataScope::Get());
	};
	describe(sel.m_from, sources.front());
	for (size_t i = 0; i < sel.m_joins.size(); ++i)
		describe(sel.m_joins[i].m_source, sources[i + 1]);
	return sources;
}

// Whether what an expression of a select not bound yet answers with takes several fields: a reference, a value of one
// of several types.
bool IsComposite(const ibQuerySelect& sel, const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	const std::vector<ibSourceBinding> sources = DescribedSources(sel, params);
	const ibTypeDescription type = TypeOfExpr(sources, e, params);
	return type.GetClsidCount() > 0 && !ibIsPlainScalarType(type);
}

namespace {

// THE FIELDS A REFERENCE'S ORDER LIES IN (ResolveReferenceOrderPath), each by the name of the column it is a field of and kept by what
// it holds, a date beside a date; of a reference of several kinds, each kind's.
struct ibReferenceOrder {
	std::vector<std::pair<ibColumnRole, std::vector<ibString>>> m_keys;
	bool m_isHere = false;   // beside the reference, its source's own — else through a dot from it
};

ibReferenceOrder OrderOf(const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& e)
{
	ibReferenceOrder said;
	if (e.m_kind != ibQueryAstExprKind::Column || e.m_path.empty())
		return said;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, e);
	const std::shared_ptr<const ibBackendQueryable> owner = cols.empty() ? nullptr : OwnerOfPathLeaf(sources, e, cols);
	if (owner == nullptr)
		return said;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> order = owner->GetProvider().ResolveReferenceOrderPath(owner, cols.back());
	if (order.empty())
		return said;

	std::vector<std::pair<ibColumnRole, std::vector<ibString>>>& keys = said.m_keys;
	const auto orderOf = [&keys](const std::shared_ptr<const ibBackendQueryable>& kind) {
		const std::shared_ptr<const ibBackendQueryColumn> by = kind != nullptr ? kind->GetSortColumn() : nullptr;
		if (by == nullptr)
			return;
		for (const ibColumnSlot& slot : DescribeColumnLayout(*by)) {
			if (slot.m_role == ibColumnRole::ReferenceType || slot.m_role == ibColumnRole::ReferenceId)
				continue;   // …and then itself
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : kind->GetQueryColumns()) {
				const std::vector<ibColumnSlot> layout = column != nullptr && !column->IsSyntheticColumn()
					? DescribeColumnLayout(*column) : std::vector<ibColumnSlot>();
				if (std::none_of(layout.begin(), layout.end(), [&slot](const ibColumnSlot& one) { return one.m_name == slot.m_name; }))
					continue;
				auto alike = std::find_if(keys.begin(), keys.end(), [&slot](const auto& one) { return one.first == slot.m_role; });
				if (alike == keys.end())
					alike = keys.emplace(keys.end(), slot.m_role, std::vector<ibString>());
				const ibString name = column->GetName();
				if (std::none_of(alike->second.begin(), alike->second.end(), [&name](const ibString& one) { return one.IsSameAs(name, false); }))
					alike->second.push_back(name);
				break;
			}
		}
	};
	if (order.size() == 1)
		orderOf(owner);   // its own source's: the field lies beside it
	// …OR IS NOT PUBLISHED THERE — a nested query of the reference alone — and is walked to, as a foreign one's.
	said.m_isHere = !keys.empty();
	if (!said.m_isHere) {
		if (const std::shared_ptr<const ibBackendQueryable> one = owner->GetProvider().ResolveReferenceTarget(owner, cols.back()))
			orderOf(one);
		else
			for (const std::shared_ptr<const ibBackendQueryable>& kind : owner->GetProvider().ResolveReferenceTargets(owner, cols.back()))
				orderOf(kind);
	}

	return said;
}

// …one of them as the author would write it: fields of one sort are one key, the first that is filled — and `least`, where there is
// one, for a reference that is there and leads nowhere: an empty one, an object that is gone. A sort puts it before every other.
ibQueryAstExprPtr OrderKey(const ibQueryAstExpr& e, const ibReferenceOrder& order, size_t at, const ibQueryAstExprPtr& least = nullptr)
{
	const auto field = [&e, &order](const ibString& name) {
		ibQueryAstExprPtr column = ibQueryColumnCopy(e);
		if (order.m_isHere)
			column->m_path.back() = name;
		else
			column->m_path.push_back(name);
		return column;
	};
	const auto isFilled = [](const ibQueryAstExprPtr& what) {
		const ibQueryAstExprPtr filled = ibQueryAstExpr::Make(ibQueryAstExprKind::IsNull);
		filled->m_lhs = what;
		filled->m_negated = true;
		return filled;
	};
	const std::vector<ibString>& names = order.m_keys[at].second;
	if (names.size() == 1 && least == nullptr)
		return field(names.front());
	const ibQueryAstExprPtr first = ibQueryAstExpr::Make(ibQueryAstExprKind::Case);
	for (const ibString& name : names)
		first->m_cases.emplace_back(isFilled(field(name)), field(name));
	if (least != nullptr)
		first->m_cases.emplace_back(isFilled(ibQueryColumnCopy(e)), least);
	return first;
}

} // namespace

// WHAT A REFERENCE OF A SELECT NOT BOUND YET (RewriteAsks) IS SORTED BY before it is sorted by itself, as the author would write it:
// beside the reference, where it is its source's own; through a dot from it, where it points elsewhere. None for what is no
// reference, and for a kind with no order of its own.
std::vector<ibQueryAstExprPtr> SortedBy(const ibQuerySelect& sel, const ibQueryAstExpr& e, const std::map<ibString, ibValue>& params)
{
	const ibReferenceOrder order = OrderOf(DescribedSources(sel, params), e);
	std::vector<ibQueryAstExprPtr> out;
	for (size_t at = 0; at < order.m_keys.size(); ++at)
		out.push_back(OrderKey(e, order, at));
	return out;
}

// …AND TWO REFERENCES PUT IN ORDER BY IT, a pair after a pair. None where they are sorted by different things — an item is called
// something, a document is dated: such two are told apart by their kinds, as they are stored.
std::vector<std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>> ComparedBy(const ibQuerySelect& sel, const ibQueryAstExpr& lhs,
	const ibQueryAstExpr& rhs, const std::map<ibString, ibValue>& params)
{
	const std::vector<ibSourceBinding> sources = DescribedSources(sel, params);
	const ibReferenceOrder left = OrderOf(sources, lhs), right = left.m_keys.empty() ? ibReferenceOrder() : OrderOf(sources, rhs);
	const auto sameRole = [](const auto& one, const auto& other) { return one.first == other.first; };
	if (!std::equal(left.m_keys.begin(), left.m_keys.end(), right.m_keys.begin(), right.m_keys.end(), sameRole))
		return {};
	std::vector<std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>> out;
	for (size_t at = 0; at < left.m_keys.size(); ++at) {
		ibQueryAstExprPtr least = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
		switch (left.m_keys[at].first) {
		case ibColumnRole::Date:   least->m_literal = ibVariant(ibDateTime()); break;
		case ibColumnRole::String: least->m_literal = ibVariant(ibString()); break;
		case ibColumnRole::Number: least->m_literal = ibVariant(ibNumber(0)); break;
		default:                   least = nullptr; break;
		}
		out.emplace_back(OrderKey(lhs, left, at, left.m_isHere ? nullptr : least), OrderKey(rhs, right, at, right.m_isHere ? nullptr : least));
	}
	return out;
}

// ⭐ THE STARS OF A SELECT NOT BOUND YET (RewriteAsks), `*` as every source's fields: its sources are built as a run builds
// them, and nothing is read. What links them is no field of theirs, so each link stands as TRUE.
ibQuerySelectPtr WithStarsSpelled(const ibQuerySelect& sel, const std::map<ibString, ibValue>& params)
{
	ibQuerySelect bound = sel;
	bound.m_where = nullptr;
	for (ibQueryAstJoin& join : bound.m_joins)
		if (join.m_on) {
			join.m_on = ibQueryAstExpr::Make(ibQueryAstExprKind::Literal);
			join.m_on->m_literal = ibVariant(true);
		}
	ibSubqueryOwner owner;
	std::vector<ibSourceBinding> sources;
	ibDataQueryBuilder described;
	std::vector<ibQueryAstExprPtr> conditions;
	BuildSourceTree(bound, params, owner, sources, described, &conditions);
	const ibQuerySelectPtr spelled = std::make_shared<ibQuerySelect>(sel);
	if (!sel.m_selectAll) {
		if (const ibQuerySelectPtr named = WithStarsSpelled(bound, sources))
			spelled->m_projections = named->m_projections;
		return spelled;
	}
	spelled->m_selectAll = false;
	spelled->m_projections.clear();
	for (const ibSourceBinding& source : sources)
		if (source.m_q != nullptr)
			AppendFieldsOf(source.m_alias, source.m_q->GetQueryColumns(), 0, 0, spelled->m_projections);
	return spelled;
}

// ⭐⭐ TOTALS FOLD THE ROWS OF THE STATEMENT — THEY DO NOT READ THE STATEMENT A SECOND WAY.
//
// The totals road projected, filtered and joined by copies of its own: a detail projection that knew a column, a walk
// and a computed expression and not an output answered over the finished row (`PRESENTATION(x)` / `VALUETYPE(x)` went
// into the SQL as an empty expression, a CAST over a value table came back empty in every row while the grand total
// was right), a WHERE that refused a walk the statement allows, a union put together by a mirror of LowerUnion, and
// no word at all for DISTINCT, GROUP BY, HAVING or SELECT *. Every change to the statement had to be made twice, and
// mostly was not (2026-09-29).
//
// So every totals query reads its SELECT ONE LEVEL DOWN: the statement without its totals becomes a nested query —
// declared to the server as `WITH` where it can be (ResolveFrom), read as rows where it cannot, the road a
// composition's own query has always taken — and the totals fold its rows under the names the SELECT gave them.
// What the totals and the order name travels with them: an output's name as it is, a source path the SELECT chose
// onto that output, anything else carried down as an output of its own that the reader never sees.
//
// ⭐ …AND A UNION'S ORDER BY GOES THE SAME WAY (#836): the union is the one source it sorts. Its outputs were sorted by a road of
// the union's own, which knew their bare names alone — `… UNION ALL … ORDER BY T.Recorder.Counterparty`, the field written as the
// first branch writes it, and a walk on from an output were refused.
ibQuerySelectPtr WithSelectOneLevelDown(const ibQuerySelectPtr& ast, const std::map<ibString, ibValue>& params)
{
	if (ast->m_from.m_name.empty() && !ast->m_from.m_subquery && ast->m_joins.empty() && ast->m_unions.empty())
		return ast;

	// The detail the totals are taken over — the statement without them, a star written out: every field is then named one
	// level up, and the totals have no second way of reading a star — the one they were given summed a total of 0.
	const ibQuerySelectPtr spelled = ast->m_selectAll || std::any_of(ast->m_projections.begin(), ast->m_projections.end(),
		[](const ibQueryProjection& p) { return p.m_star; }) ? WithStarsSpelled(*ast, params) : ast;
	auto inner = std::make_shared<ibQuerySelect>(*spelled);
	DropClausesOfTheWhole(*inner);

	// Each output published under the name the totals take, and read by it one level up.
	const ibString rows = ibT("q_rows");
	auto outer = std::make_shared<ibQuerySelect>();
	outer->m_from.m_subquery = inner;
	outer->m_from.m_alias    = rows;
	std::vector<std::pair<ibString, ibString>> written;   // (the output's expression as written, its name)
	int idx = 0;
	for (size_t i = 0; i < inner->m_projections.size(); ++i) {
		ibQueryProjection& p = inner->m_projections[i];
		if (!p.m_expr)
			continue;
		const ibString name = OutputNameFor(*spelled, spelled->m_projections[i], idx++);   // the name the totals take
		written.emplace_back(ibRenderQueryExpr(*p.m_expr), name);
		p.m_alias = name;
	}
	for (const auto& w : written) {
		ibQueryProjection read;
		read.m_expr = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		read.m_expr->m_path = { rows, w.second };
		read.m_alias = w.second;
		outer->m_projections.push_back(read);
	}

	// Named one level up by the field's own name — the name the totals take, and the only source there is.
	const auto readUp = [](const ibQueryAstExprPtr& at, const std::vector<ibString>& path) {
		ibQueryAstExprPtr onto = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		onto->m_path = path;
		onto->m_line = at->m_line;   // the diagnostics point at what was WRITTEN
		onto->m_col  = at->m_col;
		return onto;
	};

	// A field the totals or the order name: an output's name stays as written (the totals take the result's names);
	// a source path the SELECT chose, or one walking on from it, becomes that output; anything else is CARRIED DOWN
	// as an output of its own — a report may group and sort by a field it does not show, and it still may.
	int carried = 0;
	const auto ontoOutput = [&](const ibQueryAstExprPtr& e) -> ibQueryAstExprPtr {
		if (!e || e->m_kind == ibQueryAstExprKind::Param || e->m_kind == ibQueryAstExprKind::Literal
		    || e->m_kind == ibQueryAstExprKind::Value)
			return e;
		if (e->m_kind == ibQueryAstExprKind::Column && !e->m_path.empty()) {
			for (const auto& w : written)
				if (w.second.CmpNoCase(e->m_path.front()) == 0)
					return e;
			for (size_t take = e->m_path.size(); take > 0; --take) {
				ibQueryAstExpr prefix = *e;
				prefix.m_path.assign(e->m_path.begin(), e->m_path.begin() + static_cast<long>(take));
				const ibString spelled = ibRenderQueryExpr(prefix);
				for (const auto& w : written)
					if (w.first == spelled) {
						std::vector<ibString> path{ w.second };
						path.insert(path.end(), e->m_path.begin() + static_cast<long>(take), e->m_path.end());
						return readUp(e, path);
					}
			}
		}
		else {
			const ibString spelled = ibRenderQueryExpr(*e);
			for (const auto& w : written)
				if (w.first == spelled)
					return readUp(e, { w.second });
		}
		if (inner->m_distinct || !inner->m_unions.empty())
			ThrowQueryException(e->m_line, e->m_col, _("TOTALS and ORDER BY over SELECT DISTINCT or a UNION may name only the "
			                                           "fields the query selects"));
		ibQueryProjection hidden;
		hidden.m_expr  = e;
		hidden.m_alias = ibString::Format(ibT("q_carried%d"), carried++);
		inner->m_projections.push_back(hidden);
		// …ONCE. A field a sort and a level both name (`ORDER BY Account … BY Account HIERARCHY`) was carried twice,
		// and the declaration published the second copy of a reference under a spelling its body never wrote —
		// `-206 Column unknown Q_CARRIED2_RRREF`, every accounting report with such a level (2026-09-29).
		written.emplace_back(ibRenderQueryExpr(*e), hidden.m_alias);
		return readUp(e, { hidden.m_alias });
	};

	outer->m_hasTotals     = ast->m_hasTotals;
	outer->m_totalsOverall = ast->m_totalsOverall;
	outer->m_totalsBy      = ast->m_totalsBy;
	outer->m_totalsSplits  = ast->m_totalsSplits;
	// ⭐ A LEVEL WITH NO NAME OF ITS OWN IS CALLED BY ITS FIRST FIELD (ibQueryTotalDim::m_alias), and a field carried down is renamed: the
	// name it was written by stays the level's. Without it `SUM(Amount) OVER Customer … BY Customer` was refused for want of such a
	// grouping wherever the customer was not selected beside it - every report, whose groupings need not be (2027-01-01).
	const auto levelOntoOutput = [&ontoOutput](ibQueryTotalDim& d) {
		const ibQueryAstExprPtr head = d.Head() != nullptr ? d.Head()->m_expr : nullptr;
		const ibString called = head && head->m_kind == ibQueryAstExprKind::Column && !head->m_path.empty() ? head->m_path.back() : ibString();
		for (ibQueryTotalField& f : d.m_fields)
			f.m_expr = ontoOutput(f.m_expr);
		if (d.m_alias.IsEmpty() && !called.IsEmpty() && !d.Head()->m_expr->m_path.back().IsSameAs(called, false))
			d.m_alias = called;
	};
	for (ibQueryTotalDim& d : outer->m_totalsBy)
		levelOntoOutput(d);
	for (ibQueryTotalSplit& s : outer->m_totalsSplits)
		for (ibQueryTotalDim& d : s.m_levels)
			levelOntoOutput(d);
	// ⭐ A CALL'S ARGUMENT THAT IS AN EXPRESSION IS WORKED OUT ONE LEVEL UP, over its fields read there. The fold reads
	// the row the totals stand on, and an expression carried down whole is a field that row does not have: a resource
	// written as `SUM(Charged - Paid)` folded `q_carried0`, refused as a field the selection does not carry (#486). So
	// an expression the SELECT wrote as it is still reads as that output; any other one keeps its shape and reads each
	// of its fields as the figure's field would be read — a scalar call's words (`Day`) are no fields and stay.
	const std::function<ibQueryAstExprPtr(const ibQueryAstExprPtr&)> argOntoOutput =
		[&](const ibQueryAstExprPtr& e) -> ibQueryAstExprPtr {
			if (!e || e->m_kind == ibQueryAstExprKind::Column || e->m_kind == ibQueryAstExprKind::Param
			    || e->m_kind == ibQueryAstExprKind::Literal || e->m_kind == ibQueryAstExprKind::Value)
				return ontoOutput(e);
			const ibString spelled = ibRenderQueryExpr(*e);
			for (const auto& w : written)
				if (w.first == spelled)
					return readUp(e, { w.second });
			ibQueryAstExprPtr onto = std::make_shared<ibQueryAstExpr>(*e);
			ibQueryForEachOperand(*onto, [&argOntoOutput](ibQueryAstExprPtr& child) { child = argOntoOutput(child); });
			return onto;
		};
	// A figure's calls read their arguments one level up — the figure's own call, or each one a figure made of figures
	// holds (`SUM(a) - SUM(b)`). The nodes on the way are copied, so the statement's own tree is left as written.
	const std::function<ibQueryAstExprPtr(const ibQueryAstExprPtr&)> callsOntoOutput =
		[&](const ibQueryAstExprPtr& e) -> ibQueryAstExprPtr {
			if (!e || (e->m_kind == ibQueryAstExprKind::Func && !e->m_arg))
				return e;
			ibQueryAstExprPtr onto = std::make_shared<ibQueryAstExpr>(*e);
			if (e->m_kind == ibQueryAstExprKind::Func)
				onto->m_arg = argOntoOutput(e->m_arg);
			else
				ibQueryForEachChild(*onto, [&callsOntoOutput](ibQueryAstExprPtr& child) { child = callsOntoOutput(child); });
			return onto;
		};
	for (const ibQueryTotalAggregate& a : ast->m_totalsAggregates) {
		ibQueryTotalAggregate onto = a;
		onto.m_expr = callsOntoOutput(a.m_expr);
		outer->m_totalsAggregates.push_back(onto);
	}
	for (const ibQueryOrderItem& o : ast->m_orderBy) {
		ibQueryOrderItem onto = o;
		// (Nothing is carried down into a union, whose branches hold the same fields: an expression is worked out above it.)
		onto.m_expr = inner->m_unions.empty() ? ontoOutput(o.m_expr) : argOntoOutput(o.m_expr);
		outer->m_orderBy.push_back(onto);
	}

	// (What a balance is kept apart by goes along with the rows by itself: WithBalanceFieldsCarried.)
	outer->m_top      = ast->m_top;
	outer->m_intoTemp = ast->m_intoTemp;
	outer->m_ontoName = ast->m_ontoName;
	outer->m_indexBy  = ast->m_indexBy;
	return outer;
}

// ⭐ WHY A QUERY WENT HOME INSTEAD OF TO THE SERVER — said where the decision is made, and named.
// Every exit below is "the rows road takes it", which is correct and invisible: the report is right
// and the whole source came into memory to make it so. In Debug the reason is one line in the
// journal beside the RAM read it causes; in Release the macro is the bare `return nullptr` it was.
// Format AND arguments, and the prefix GLUED to the format rather than printed through it: adjacent
// literals are one literal, so there is one format string and one pass. `name` is the declaration's
// own subject, so it is filled in here and the callsite writes only its reason.
#define CteDecline(fmt, ...) \
	do { ibJournalInfo(ibT("query.road"), ibT("nested source '%s' not declared to the server: ") fmt, \
	                   name, ##__VA_ARGS__); return nullptr; } while (false)

// A NAMED RESULT, DECLARED ON THE READER'S DOOR (the decision is in ResolveFrom — see there).
std::shared_ptr<const ibBackendQueryable> DeclareNamedResultAsCte(ibDataQueryBuilder& outer,
	const ibString& given, const ibQuerySelect& sel,
	const std::map<ibString, ibValue>& params, ibSubqueryOwner& owner, ibSubqueryReader reader)
{
	if (!sel.m_unions.empty())
		return DeclareUnionAsCte(outer, given, sel, params, owner);

	// ⚠ AN ANONYMOUS SOURCE IS NUMBERED ONCE WHAT IT READS IS BUILT (below). Numbered before, a nested source
	// INSIDE it was numbered from the same count and took the same name — `WITH q_sub0 AS (…), q_sub0 AS (…
	// FROM q_sub0)`, refused by the engine ("alias Q_SUB0 conflicts"): every composition, once its totals read
	// its query one level down (2026-09-29).
	ibString name = given.IsEmpty() ? ibString(ibT("a nested query")) : given;

	// WHAT THE SERVER CANNOT READ FOR US goes back the other way rather than being half-translated:
	// a named query whose own source is computed in RAM (a register slice, a nested subquery, a temp
	// table we filled) has no SQL to declare, and its TOTALS is a tree, which no CTE can carry.
	//
	// ⚠ ASKED FIRST, BEFORE ANY WORK. A refusal costs nothing when it is the first thing said, and
	// the rows road resolves the same sources over again after one.
	if (sel.m_hasTotals)          CteDecline(ibT("it has TOTALS, which is a tree and not a table"));

	// ⭐ A FOLD IS DECLARED AS THE FOLD IT IS (AttachNamedQueries writes it by the statement of an aggregate), where the provider
	// can say it so (CanDeclareAsNamedQuery): a list whose query joins the sum of its lines, or a balance by item, was read whole
	// into memory at every page - two thousand goods opened in ten seconds (2026-12-27). Declared as a flat read it published
	// names nobody wrote (`Column unknown OUT_TOTAL`, 2026-09-03).
	const bool folds = !sel.m_groupBy.empty() || sel.m_having != nullptr
		|| std::any_of(sel.m_projections.begin(), sel.m_projections.end(), [](const ibQueryProjection& p) { return ibQueryMentionsAggregate(p.m_expr); });
	if (folds && sel.m_top > 0)   CteDecline(ibT("it folds and has TOP - the limit is of the groups, in an order of its own"));

	// ⭐ A JOIN IS NO LONGER REFUSED HERE, because the refusal was about the door and not about the
	// query: this road built its inner door single-source, so a joined select had nowhere to put the
	// second table. It builds the whole source TREE now (BuildSourceTree, the one the statement road
	// uses), and whether that tree renders is a question for the tier that writes the SQL — asked
	// below, once the door exists, by CanDeclareAsNamedQuery.

	// …AND THE WORD A DECLARATION WOULD DROP ON THE FLOOR. It is carried by the rows road and by nothing
	// here, so taking this road with it written is the SILENT kind of wrong — the query still runs and
	// answers differently: INTO materialises a temp table, which is the opposite of declaring a query.
	// (The FROM-flattening rule refuses it for the same reason — queryRewrite.cpp.)
	//
	// ⭐ TOP USED TO STAND HERE and no longer does. The reasoning was sound and the premise was not:
	// "a CTE built without the limit publishes EVERY row" was true of the BUILDER, which rendered the
	// body from an empty page request and dropped `m_topCount` on the floor — not of `WITH`, which
	// takes a limited body in every engine that has it. The body now carries its own limit
	// (AttachNamedQueries, both roads), so the declaration says what the author wrote.
	if (!sel.m_intoTemp.IsEmpty()) CteDecline(ibT("it has INTO, which materialises rather than declares"));

	ibDataQueryBuilder inner;
	// SELECT ALLOWED travels DOWN, to the door that reads the restricted source. It is the quiet form
	// of a policy refusal — read what you may rather than raise — and the reader above cannot carry it
	// for this source: a declared query is a NAME to it, with no policy of its own left to soften.
	inner.Allowed(sel.m_allowed);

	std::vector<ibSourceBinding> innerSources;
	std::vector<ibQueryAstExprPtr> innerSourceConditions;   // conditions written INSIDE a virtual table call
	std::vector<ibQueryOutputColumn> innerSchema;
	std::vector<ibQueryColumnSelect> overRow;   // outputs answered over the finished row — asked, not thrown
	// ⭐ THE WHOLE SOURCE TREE, BY THE ONE BUILDER THAT BUILDS ONE. FROM plus every JOIN — a ref-path
	// join, a cross, an ON, the alias rules, the source-name binding — is the statement road's own
	// BuildSourceTree, so a declared query reads its sources exactly as an ordinary one does. This
	// road used to open the FROM by hand and had no place to put a second table, which is what the
	// blanket JOIN refusal above was really about.
	//
	// asSubquery — every output field is projected under an explicit alias, which is exactly what a
	// CTE publishes and what the reader then names (`Sales.Partner`).
	//
	// ⚠ AND ITS REFUSAL IS A FALLBACK, NOT A FAILURE. Anything this select does that the CTE road
	// cannot build has to leave by returning null so the rows road takes it — which is why BOTH the
	// source tree and PopulateBuilder run inside the catch: an unresolvable source is not an error
	// here, the rows road resolves it the same way and reports it there if it is one.
	try {
		BuildSourceTree(sel, params, owner, innerSources, inner, &innerSourceConditions);
		const ibQuerySelectPtr spelled = WithStarsSpelled(sel, innerSources);
		const ibQuerySelect& listed = spelled ? *spelled : sel;
		const ibQuerySelectPtr carried = reader == ibSubqueryReader::ByName ? WithBalanceFieldsCarried(listed, innerSources) : nullptr;
		const ibQuerySelect& read = carried ? *carried : listed;
		PopulateBuilder(read, params, innerSources, inner, innerSchema, /*asSubquery*/true, innerSourceConditions, &overRow);
		StampRowKey(sel, innerSchema, inner);
		// ⭐ AND THE AUTHOR'S LIMIT IS PUT ON THE DOOR, because a declaration has no terminal to put it
		// on. An ordinary read carries TOP in its PAGE REQUEST — the limit is asked for at the moment
		// the rows are fetched — and a declared query is never fetched: it is written into a `WITH` and
		// read by somebody else. Stated here, it reaches the declaration's body as a real limit
		// (AttachNamedQueries renders it); left off, the body would publish every row while the author
		// wrote ten, which is the silent wrong answer this used to be refused to avoid.
		if (sel.m_top > 0)
			inner.Top(sel.m_top);
	}
	catch (const ibCoreException& err) {
		// ⚠ THE DESCRIPTION IS DATA, never the format — a message carrying a stray `%` would be read
		// as a conversion and print whatever happened to be next (CLAUDE.md, the same rule wxLogError
		// follows).
		CteDecline(ibT("%s"), err.GetErrorDescription());
	}
	// ⭐ AN OUTPUT ANSWERED OVER THE FINISHED ROW (a CAST re-typing, PRESENTATION, VALUETYPE) is ASKED of the build
	// the way every other reader of the projection asks it, not thrown out of it: the throw was this road's alone,
	// caught one line up on every such nested query, and it stood in the journal as an exception each time.
	if (!overRow.empty())
		CteDecline(ibT("its output '%s' is answered over the finished row, which a declaration cannot write"),
		           overRow.front().m_alias);
	if (innerSources.empty() || innerSources.front().m_q == nullptr)
		CteDecline(ibT("its own source did not resolve"));
	if (given.IsEmpty())   // numbered now, after every source inside it took its number (see the top)
		name = ibString::Format(ibT("q_sub%d"), static_cast<int>(owner.size()));

	// ⭐ THE PROVIDER THAT WOULD WRITE IT — every source of it must go into the reader's statement, on the reader's
	// connection (CanJoinOn). A source another provider reads (one computed in RAM — a register slice, a nested
	// subquery, a temp table we filled — or a base on another connection) has no place in this statement's SQL, so the
	// declaration goes back to the rows road, which reads each source by its own provider and joins them here.
	for (const ibSourceBinding& src : innerSources)
		if (src.m_q != nullptr && !src.m_q->GetProvider().CanJoinOn(outer.GetHolder()))
			CteDecline(ibT("its source '%s' is read by another provider"), src.m_q->GetQueryName());
	ibBackendQueryProvider& provider = innerSources.front().m_q->GetProvider();

	// THE ENGINE MUST BE ABLE TO READ ONE — asked of that provider for the reader's connection. A provider that writes
	// no statement (computed in RAM) cannot, nor can an engine without `WITH`: either sends this back to the rows road.
	if (!provider.CanDeclareNamedQuery(outer.GetHolder()))
		CteDecline(ibT("the provider of '%s' declares no WITH here (computed in RAM, or an engine without one)"),
		           innerSources.front().m_q->GetQueryName());

	// …AND WOULD IT RENDER? Asked of the same provider, because that is where the answer
	// lives: one source always renders, a join when the base's statement joins every leaf of it. Asked HERE, while
	// there is still a road back — after `outer.With(...)` the statement would name a table nothing
	// wrote.
	if (!provider.CanDeclareAsNamedQuery(inner))
		CteDecline(ibT("its source tree has no single server-side form (a join of a source the base's statement does not read)"));

	// ⚠ A DOT-WALKED OUTPUT IS FINE HERE, and this is worth saying because it was refused outright
	// for one build. The declaration publishes it and AttachNamedQueries writes it — BuildPageIR
	// projects a walked field and the lift carries that item into the declaration's select list.
	// What was broken was one branch further in: the body took the CO-LOCATED JOIN road, which
	// builds no projection at all, so there was nothing to lift. That road now asks the same question
	// the READ asks and steps aside for a dot-walk (dbTableProvider.cpp).

	// ⭐ WHAT THE DECLARATION PUBLISHES IS WHAT ITS STATEMENT CAN WRITE. A column the layout gives no
	// fields for has nothing to project, so publishing it would name something the CTE's own SELECT
	// never wrote — which is precisely the `-206 Column unknown` this road first hit (2026-08-23).
	//
	// Dropped on BOTH sides by the same test (AttachNamedQueries drops it from the projection), because
	// a published set and a select list that disagree is the shape of that error.
	std::vector<ibCteQueryable::Field> fields;
	fields.reserve(innerSchema.size());
	// ⭐ WHICH OF ITS COLUMNS TELL ITS ROWS (ibDataQueryBuilder::GetPrimaryKeyColumns) — asked HERE, because this is the last
	// place that still has the source. Past this point the declaration is a table with no storage behind it,
	// and "which column is the row" is unanswerable from the outside. All of them, or, one of them not handed on, none;
	// a walk is no field of the row, though it may end at the key's own column.
	const auto isField = [&inner](const ibQueryOutputColumn& oc, const std::shared_ptr<const ibBackendQueryColumn>& col) {
		return oc.m_col == col && !inner.HasDotWalk(oc.m_alias);
	};
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> innerKeys = inner.GetPrimaryKeyColumns();
	if (!std::all_of(innerKeys.begin(), innerKeys.end(), [&](const std::shared_ptr<const ibBackendQueryColumn>& key) {
			return std::any_of(innerSchema.begin(), innerSchema.end(), [&](const ibQueryOutputColumn& oc) { return isField(oc, key); }); }))
		innerKeys.clear();
	// …and what its rows are ordered by, for the same reason.
	const std::shared_ptr<const ibBackendQueryColumn> innerSort = !folds && innerSources.size() == 1 && innerSources[0].m_q != nullptr
		? innerSources[0].m_q->GetSortColumn() : nullptr;
	// …AND THE TABLE THAT ROW IS OF, whose fields the outputs stand for (ibTempColumn::StandsFor): the one the query reads
	// from, as its rows read in memory say (ibSubqueryQueryable), or over a join the one whose key the reader named
	// (ibQuerySelect::m_rowKey). A walk is no field of that row, though it may end at a column the table has too —
	// `Parent.Code` beside `Code` — so the door is asked, which records it.
	std::shared_ptr<const ibBackendQueryable> rowTable;
	if (sel.m_rowKey.empty() && !folds)
		rowTable = innerSources[0].m_q;
	for (const ibQueryOutputColumn& oc : innerSchema)
		if (oc.m_col != nullptr && !inner.HasDotWalk(oc.m_alias)
		    && std::any_of(sel.m_rowKey.begin(), sel.m_rowKey.end(), [&oc](const ibString& key) { return key.IsSameAs(oc.m_name, false); }))
			for (const ibSourceBinding& src : innerSources) {
				if (src.m_q == nullptr)
					continue;
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = src.m_q->GetPrimaryKeyColumns();
				if (std::find(keys.begin(), keys.end(), oc.m_col) != keys.end())
					rowTable = src.m_q;
			}
	// Every physical field this declaration actually writes, so the synthetic columns below can be
	// asked the only question that decides them: are the fields you are made of in here?
	std::vector<ibString> writtenFields;
	std::vector<const ibQueryOutputColumn*> synthetic;
	// A join writes every output under its alias: read there, a column that says itself where it lies is its twin.
	const auto twinUnderAlias = [&inner, &name](const ibQueryOutputColumn& oc) {
		return std::make_shared<ibComposedQueryColumn>(oc.m_col, inner.GetPrimarySource(), ibSqlAliasOf(name, ibSqlAliasOf(oc.m_alias)),
			oc.m_col->GetColumnId());
	};
	for (const ibQueryOutputColumn& oc : innerSchema) {
		// Nothing to write into a SELECT means nothing to publish.
		if (oc.m_col != nullptr && !oc.m_col->IsSyntheticColumn() && ColumnFieldNames(*oc.m_col).empty())
			continue;
		// ⭐ A SYNTHETIC COLUMN IS NOT WRITTEN, BUT IT IS PUBLISHED — the two are different questions,
		// and answering the second with the first is what made the MOMENT disappear. It has no field
		// of its own (its layout names the date's and the reference's), so the projection leaves it
		// out — AttachNamedQueries does that, and must go on doing it. The declared TABLE, though, is
		// read by name, and the name is exactly what a report groups or sorts by. Held back to a
		// second pass, because "are its parts written" cannot be answered until they all are.
		if (oc.m_col != nullptr && oc.m_col->IsSyntheticColumn()) {
			synthetic.push_back(&oc);
			continue;
		}
		// ⚠ …AND ONE COLUMN IS PUBLISHED ONCE. Two outputs may stand over the SAME column — the same
		// field asked for twice, under two names — and both would publish its physical `fld<metaId>`
		// spread, which is one name twice in the statement (`-104 … specified multiple times`,
		// 2026-08-24). The projection drops the second by the same rule (AttachNamedQueries), so the
		// published set and the select list keep saying the same thing.
		// ⭐ …AND "ONCE" IS COUNTED BY THE NAME IT IS READ BY. Two outputs over one column under two
		// aliases are two things — the outer query may fold by either — and only the same NAME twice
		// is one thing said twice. Deduped by the column alone, the second alias vanished from the
		// published set while the outer went on naming it (`unknown attribute 'Attribute21'`).
		if (std::any_of(fields.begin(), fields.end(), [&](const ibCteQueryable::Field& f) {
				return f.m_name.IsSameAs(oc.m_name, false); }))
			continue;
		// A REPEATED COLUMN gets its spelling from the OUTPUT NAME: `fld<metaId>` is already taken by
		// the first projection of it, and one alias written twice is the `-104` this rule guards.
		// AttachNamedQueries writes it as `out_<name>` (ibSqlAliasOf), and the field below says the same.
		const bool repeated = oc.m_col != nullptr &&
			std::any_of(fields.begin(), fields.end(), [&](const ibCteQueryable::Field& f) {
				return f.m_physical.IsSameAs(oc.m_col->GetPhysicalName(), false); });
		if (repeated && folds)
			CteDecline(ibT("it folds and publishes '%s' beside the same key under another name"), oc.m_name);
		// …and the PHYSICAL name comes from the source column: `fld<metaId>`, unique per metatype, so
		// the fields two sources publish cannot collide even when both are called `Ref` or
		// `PointInTime`. Falls back to the output name where there is no column behind it (an
		// aggregate, a computed projection) — those are already unique by their own alias.
		// …AND THE KIND IS ASKED OF THE COLUMN, NOT INFERRED FROM HAVING ONE.
		//
		// 🛑 It read `m_col != nullptr ? Composite : Computed` — which was true only while a computed
		// output had no column at all. Every output is given one now (giveIdentity mints a synthetic
		// for the ones nothing backs), so the test answered "Composite" for all of them, and the
		// declared field spread into role fields the statement never wrote: `-206 Column unknown
		// YTFDS_N` the moment a person sorted by a computed field (Max, 2026-08-24).
		//
		// The column already answers it — `ibSyntheticOutputColumn` says Computed. And the question is
		// asked NARROWLY, as "does this output spread?": the declared field is an `ibTempColumn`, so
		// carrying a source column's kind across verbatim would have it claim to be a RAW DB column
		// (which a reader casts to one) or the MOMENT (whose fields are other columns'). Everything
		// that spreads is Composite here, exactly as before; only the computed output is not.
		//
		// A repeated alias is still the column it came from and spreads exactly as the first
		// projection does.
		//
		// ⭐ …AND AN OUTPUT THE BODY SELECTS AS A COLUMN IS THAT COLUMN'S FIELDS. A walk over a JOIN is selected as its
		// leaf under the output's name (the projection's multi-source walk) and given a synthetic identity besides
		// (giveIdentity), which says Computed: published as one field, it was read as `q_sub0.out_<name>` while the body
		// wrote the leaf's spread under that name — `-206 Column unknown Q_SUB0.OUT_822CA2C7`, a walk inside a CASE
		// carried down over a LEFT JOIN (#742).
		//
		// ⭐ …AND ONE THE BODY COMPUTES IS THE COLUMN IT IS WRITTEN AS (ExprSpreadColumn, the question the body asks as it
		// writes it): a CASE or an ISNULL answering with a reference is the reference's fields. Published as one, it was
		// read as the bytes of its key or as nothing, and an outer grouping by it had an empty group for every value
		// (2026-12-26).
		std::shared_ptr<const ibBackendQueryColumn> column = oc.m_col;
		if (column != nullptr && column->GetColumnKind() == ibBackendQueryColumn::Kind::Computed) {
			for (const auto& selected : inner.GetSelectColumns())
				if (selected.first != nullptr && selected.second.IsSameAs(oc.m_name, false)) {
					column = selected.first;
					break;
				}
			for (const ibQueryColumnSelect& selected : inner.GetSelectExprs())
				if (selected.m_alias.IsSameAs(oc.m_name, false)) {
					if (const std::shared_ptr<const ibBackendQueryColumn> spread = ExprSpreadColumn(selected.m_expr))
						column = spread;
					break;
				}
		}
		const bool computed = column == nullptr
			|| column->GetColumnKind() == ibBackendQueryColumn::Kind::Computed;

		// ⭐⭐ AN OUTPUT READ BY ALIAS IS SPELLED BY ITS ALIAS — physical name included.
		//
		// A DOT-WALK output (`Product.Parent AS ProductGroup`) has a column behind it, but that column
		// belongs to the JOINED table, not to this query's source: the statement writes it under the
		// alias (`ProductGroup_RRRef`), because that is the only name the walk has out here. Publishing
		// it as `fld<metaId>` said the leaf's own name instead, and then the two halves disagreed:
		// the declaration promised FLD1012_RRREF, the SELECT wrote ProductGroup_RRRef, and an outer
		// ORDER BY over it answered `-206 Column unknown FLD1012_RRREF` (2026-08-31).
		//
		// ⚠ AND THE ALIAS IS THE UNIQUE ONE. Two walks that end on the SAME leaf — `Ref.Date` and
		// `Recorder.Date` — carry one physical name between them and would be written twice
		// (`-104 … specified multiple times`); their aliases are different by construction, because an
		// author cannot name two outputs alike.
		const bool spelledByAlias = oc.m_byAlias && !oc.m_alias.IsEmpty();

		// 🛑 …AND A REPEATED COLUMN IN THE STATEMENT'S SPELLING TOO. The body writes it `out_<name>_…`
		// (dbTableProvider: `repeated` → ibSqlAliasOf), and this published the bare name: the second of two outputs
		// over one reference read `A2_TYPE` from a select list carrying `out_A2_TYPE` — blank in every row, a
		// swallowed "not found" per cell, and `-206 Column unknown Q_CARRIED2_RRREF` once an outer query sorted by
		// it (an accounting report whose level named a field twice, 2026-09-29).
		// 🛑 …AND THE TYPE ITS FIELDS WERE WRITTEN BY — the one the column HOLDS (GetTypeValueDesc), as a register's
		// view types its columns (ibRegAttributeColumn). An account dimension's value slot DECLARES a characteristic,
		// a class no value carries: published under it, the field laid itself out as a bare `_TYPE`, a level grouped
		// by it named the bare `fld1105` while the body wrote `fld1105_TYPE / _RTRef / _RRRef`, and a grouped list
		// of the accounting register answered `-206 Column unknown FLD1105` (Max, 2026-11-16).
		ibCteQueryable::Field field{ oc.m_name,
			spelledByAlias ? ibSqlAliasOf(oc.m_alias)   // …in the STATEMENT's spelling, which is what was written
			: repeated     ? ibSqlAliasOf(oc.m_name)
			: oc.m_col != nullptr ? oc.m_col->GetPhysicalName() : oc.m_name,
			column != nullptr ? column->GetTypeValueDesc() : oc.m_type,
			computed ? ibBackendQueryColumn::Kind::Computed
			         : ibBackendQueryColumn::Kind::Composite };
		// …and whether this output IS the row. A repeated projection of the key is the same column
		// under a second name, and only the first one published stands for it.
		field.m_isKey = !repeated && std::any_of(innerKeys.begin(), innerKeys.end(),
			[&](const std::shared_ptr<const ibBackendQueryColumn>& key) { return isField(oc, key); });
		field.m_isSort = !repeated && oc.m_col != nullptr && oc.m_col == innerSort;
		if (!inner.HasDotWalk(oc.m_alias))
			field.m_declared = ibDeclaredColumn(rowTable, oc.m_col);
		// …and what it is in a balance, so totals read over the declaration still find their period and keys.
		field.m_balanceRole = oc.GetBalanceRole();
		field.m_periodRank  = oc.GetPeriodRank();
		// …AND A RAW COLUMN IS PUBLISHED AS ITSELF — its one field and its own codec: a section's `Ref` is sixteen bytes
		// and a target. Declared as a column of its type, it spread into `_TYPE` / `_RTRef` / `_RRRef` the body never
		// wrote and came back empty (2026-12-21). Under its own name and field only, as a column read out of others is
		// (below); renamed, the rows road reads it.
		if (column != nullptr && column->IsRawColumn()) {
			if (spelledByAlias || repeated || !oc.m_name.IsSameAs(column->GetName(), false))
				CteDecline(ibT("it renames '%s', a raw column - a declaration publishes one under its own name or not at all"),
					oc.m_name);
			field.m_borrowed = column;
		}
		// …AND SO IS A MOMENT READ OUT OF A JOIN BELOW: a date and a reference under one name, with no tag a read by its type
		// would ask for.
		else if (!computed && !ibIsTaggedColumn(*column)) {
			if (repeated || !oc.m_name.IsSameAs(column->GetName(), false))
				CteDecline(ibT("it renames '%s', a column read out of others — a declaration publishes such a column under its own name or not at all"),
					oc.m_name);
			field.m_borrowed = spelledByAlias ? twinUnderAlias(oc) : column;
		}
		fields.push_back(field);
		// What this output really puts in the statement — the spread of the column behind it. A
		// repeated alias writes the SAME fields under its own name, so it adds nothing here.
		if (oc.m_col != nullptr && !repeated && !spelledByAlias)
			for (const ibString& f : ColumnFieldNames(*oc.m_col))
				writtenFields.push_back(f);
	}

	// …AND NOW THE SYNTHETIC ONES, each published only if every field it reads itself out of is in
	// the statement. A moment over a declaration that projected the date but not the reference would
	// resolve by name and then read half of itself — the silent kind of wrong this road has already
	// paid for once.
	for (const ibQueryOutputColumn* oc : synthetic) {
		// 🛑⭐⭐ AND WHAT CANNOT BE PUBLISHED SENDS THIS ROAD BACK — it is not skipped.
		//
		// Every line below is a case where the declaration cannot carry this output, and each one
		// used to `continue`: the field vanished from the published set while the SELECTED FIELDS the
		// reader was built from still named it, and the outer query then said *"unknown attribute
		// 'PointInTime' on source 'AuthorQuery'"* — about a column the author had selected and the
		// composition had offered them (measured 2026-09-18, a report over a sequence's border).
		//
		// A refusal is not a failure here: the rows road resolves the same query and reads the moment
		// out of the columns it is made of, which it does correctly (the same query answers over the
		// plain road). What is lost is only WHERE the folding happens — in RAM rather than on the
		// server — and that is the trade this whole road is written to make when it cannot write SQL
		// for something.
		//
		// ⚠ UNDER ITS OWN NAME ONLY. The column IS the published one, so what a reader may call it is
		// what the column calls itself; an output that renamed it (`PointInTime AS Moment`) would be
		// published under a name it does not answer to.
		if (oc->m_col == nullptr || !oc->m_name.IsSameAs(oc->m_col->GetName(), false))
			CteDecline(ibT("it renames '%s', a column read out of others — a declaration publishes such a column under its own name or not at all"),
				oc->m_name);
		// ⭐ IN A JOIN IT IS WRITTEN ITSELF, under its alias as every output there is, and published as the twin that reads it
		// there. A list of documents joined to the sum of their lines was read whole into memory for its moment, which the
		// list's own query names and nobody shows (2026-12-27). One walked to is no column of a source here.
		if (innerSources.size() > 1 && oc->m_byAlias && !oc->m_alias.IsEmpty() && !inner.HasDotWalk(oc->m_alias)) {
			ibCteQueryable::Field written;
			written.m_name     = oc->m_name;
			written.m_borrowed = twinUnderAlias(*oc);
			fields.push_back(written);
			continue;
		}
		const std::vector<ibString> parts = ColumnFieldNames(*oc->m_col);
		if (parts.empty())
			CteDecline(ibT("'%s' is read out of other columns and names none of them"), oc->m_name);
		// …AND ITS PARTS MUST BE IN THE STATEMENT, each under the name the read looks for. In a JOIN
		// every output is written under its ALIAS (two sources may carry one physical field), so the
		// parts are there under other names and this column cannot be read from outside.
		const bool allWritten = std::all_of(parts.begin(), parts.end(), [&](const ibString& p) {
			return std::any_of(writtenFields.begin(), writtenFields.end(),
				[&](const ibString& w) { return w.IsSameAs(p, false); });
		});
		if (!allWritten)
			CteDecline(ibT("'%s' is read out of columns this declaration writes under other names"), oc->m_name);
		if (std::any_of(fields.begin(), fields.end(), [&](const ibCteQueryable::Field& f) {
				return f.m_name.IsSameAs(oc->m_name, false); }))
			continue;
		ibCteQueryable::Field borrowed;
		borrowed.m_name     = oc->m_name;
		borrowed.m_borrowed = oc->m_col;
		fields.push_back(borrowed);
	}

	if (fields.empty())
		CteDecline(ibT("it publishes no fields to be read by name"));

	// ⚠ AND EVERY PUBLISHED NAME MUST BE ITS OWN. A declaration is read BY NAME, so two outputs called
	// the same thing are not a preference — the engine refuses the statement outright ("column X was
	// specified multiple times"), and a reader could not have told them apart anyway.
	//
	// Two sources are what makes this reachable: `SELECT A.Ref, B.Ref` publishes `Ref` twice, and a
	// column that spreads (a reference, a document's MOMENT) publishes several fields under each of
	// those names. Today a JOIN or a UNION already sends this road back, so it cannot happen; this
	// stands so that lifting THAT refusal cannot quietly produce an unparseable statement instead.
	for (size_t i = 0; i < fields.size(); ++i)
		for (size_t j = i + 1; j < fields.size(); ++j)
			if (fields[i].m_name.IsSameAs(fields[j].m_name, false))
				CteDecline(ibT("two outputs publish the same name '%s'"), fields[i].m_name);

	return PublishAsCte(outer, name, inner, fields, owner);
}

// THE DECLARATION MADE, ON THE READER'S STATEMENT — and the source it is read by.
static std::shared_ptr<const ibBackendQueryable> PublishAsCte(ibDataQueryBuilder& outer, const ibString& name,
	const ibDataQueryBuilder& inner, const std::vector<ibCteQueryable::Field>& fields, ibSubqueryOwner& owner)
{
	ibJournalInfo(ibT("query.road"), ibT("SERVER: nested source declared as WITH %s (%u fields)"),
	              name, static_cast<unsigned>(fields.size()));
	outer.With(name, inner);

	// ⚠ THE IDS ARE NUMBERED FROM THE RUN, not from a counter that keeps growing. `ibQueryId` is a
	// 32-bit signed int, so a thread_local that only ever climbs eventually overflows and, long
	// before that, walks into the range real metaIds live in. What these ids have to be is UNIQUE
	// AMONG THIS RUN'S SOURCES — and `owner` counts exactly those, resetting with every execution.
	// The KIND is what keeps these clear of every other minted id, so nothing has to be offset away
	// from anybody: the ordinal is simply this run's count of sources, times the block a named query
	// needs for its own columns. (The `+ 100000` that used to sit here was pure band-thinking — a
	// distance from ranges that no longer exist.)
	//
	// ⭐ WHAT GOES IN IS THE ORDINARY NUMBER — the declaration's place in this run. The KIND is
	// stamped on by the column that is made, one composition per column, because a composed id
	// cannot be counted from (queryColumn.h, SyntheticId).
	const ibQueryId firstOrdinal = static_cast<ibQueryId>(owner.size()) * kCteColumnStride;
	std::shared_ptr<ibCteQueryable> source =
		std::make_shared<ibCteQueryable>(name, fields, firstOrdinal, ibSourceMetaDataScope::Get());
	owner.push_back(source);
	return source;
}

// ⭐ A UNION DECLARED WHOLE — its branches declarations of their own, stacked by the one builder of a union (StackUnion)
// and written as the composite they are (AttachNamedQueries). What a warehouse holds and what is promised of it
// (`… Balance UNION ALL SELECT …, 0, … Balance`), read as a nested query by every report of stock, was copied into memory
// five times over and its goods read twice whole (2026-12-27).
static std::shared_ptr<const ibBackendQueryable> DeclareUnionAsCte(ibDataQueryBuilder& outer, const ibString& given,
	const ibQuerySelect& sel, const std::map<ibString, ibValue>& params, ibSubqueryOwner& owner)
{
	ibString name = given.IsEmpty() ? ibString(ibT("a nested union")) : given;
	if (sel.m_hasTotals)           CteDecline(ibT("it has TOTALS, which is a tree and not a table"));
	if (sel.m_top > 0)             CteDecline(ibT("it is a UNION with TOP - the limit is of the stack, in an order of its own"));
	if (!sel.m_intoTemp.IsEmpty()) CteDecline(ibT("it has INTO, which materialises rather than declares"));

	ibDataQueryBuilder inner;
	std::vector<ibQueryOutputColumn> schema;
	std::vector<std::shared_ptr<const ibBackendQueryable>> branches;
	try {
		if (DeclareUnionBranches(sel, params, inner, schema, owner) == nullptr)
			CteDecline(ibT("one of its branches is computed in memory, or keeps a column otherwise than another does"));
	}
	catch (const ibCoreException& err) {
		CteDecline(ibT("%s"), err.GetErrorDescription());   // the rows road says it, where it is one
	}
	inner.GetSources(branches);
	for (const std::shared_ptr<const ibBackendQueryable>& branch : branches)
		if (!branch->GetProvider().CanJoinOn(outer.GetHolder()))
			CteDecline(ibT("one of its branches is computed in memory"));
	ibBackendQueryProvider& provider = branches.front()->GetProvider();
	if (!provider.CanDeclareNamedQuery(outer.GetHolder()) || !provider.CanDeclareAsNamedQuery(inner))
		CteDecline(ibT("the provider of its first branch declares no WITH of it"));

	std::vector<ibCteQueryable::Field> fields;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns = branches.front()->GetQueryColumns();
	for (size_t i = 0; i < columns.size() && i < schema.size(); ++i) {
		if (std::any_of(fields.begin(), fields.end(), [&](const ibCteQueryable::Field& f) { return f.m_name.IsSameAs(schema[i].m_name, false); }))
			CteDecline(ibT("two outputs publish the same name '%s'"), schema[i].m_name);
		ibCteQueryable::Field field{ schema[i].m_name, ibSqlAliasOf(schema[i].m_alias), schema[i].m_type,
			ibIsTaggedColumn(*columns[i]) ? ibBackendQueryColumn::Kind::Composite : ibBackendQueryColumn::Kind::Computed };
		field.m_balanceRole = columns[i]->GetBalanceRole();
		field.m_periodRank  = columns[i]->GetPeriodRank();
		fields.push_back(field);
	}
	if (given.IsEmpty())   // numbered now, after its branches took their numbers
		name = ibString::Format(ibT("q_sub%d"), static_cast<int>(owner.size()));
	return PublishAsCte(outer, name, inner, fields, owner);
}

#undef CteDecline   // the declarations' word — it ends with them

// UNION — every branch (the first SELECT's core + each m_unions branch) is wrapped as a queryable and
// stacked vertically; one with a trailing ORDER BY is read as a source by it (WithSelectOneLevelDown). The composer reads the stack as one
// statement (the base's, or a base in memory's). Columns match BY NAME across branches.
ibDataQueryResult LowerUnion(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
                            std::vector<ibQueryOutputColumn>& outSchema, ibSubqueryOwner& owner)
{
	// First branch = ast's CORE (strip the whole-union ORDER / TOTALS / the union list itself).
	// Its TOP is stripped too: on the first core it means the WHOLE-union limit (like the trailing
	// ORDER BY) and applies at the final Execute; a later branch's TOP limits that branch only.
	ibDataQueryBuilder b;
	BuildUnionStack(ast, params, b, outSchema, owner);

	ibReadPageRequest page;
	page.m_count = ast.m_top;   // TOP on the first core = the whole-union row limit (0 = all)
	return b.Execute(page);
}

// ⭐ A LEFT JOIN NOTHING READS, BY THE JOINED TABLE'S KEY, IS NOT MADE (docs/private/query-builder.md § 4.1). Its ON
// names the table's whole row key, so each row before it meets at most one row of the table; nothing of that row is
// read, so the rows are the same with the join and without it. A composer reads its author's wide query for the few
// fields a reader picked (`SELECT Item, Code FROM (<the author's>) AS AuthorQuery`), and every catalog joined for a
// field nobody picked was joined all the same — measured on 12-22: three joins sent where one was read.
//
// Only a stored table (`Kind.Name`, no arguments): a virtual table is a row per its own dimensions, and an ON that names
// fewer of them multiplies. An INNER join filters, and is never left out. What the statement reads of the table is
// asked as for a virtual table (ReadColumnsOf), with this join's ON aside — the ON is how it is joined, not what is
// read of it; and any name read that the table has keeps it, since a bare `Number` may be its field (#734 refuses that
// as ambiguous, and must go on refusing it).
static bool CanLeaveOutJoin(const ibQuerySelect& statement, const ibQueryAstJoin& join, const ibBackendQueryable& joined)
{
	const ibQuerySource& source = join.m_source;
	if (MapJoinKind(join.m_kind) != ibQueryJoinKind::Left || !join.m_on || source.m_subquery || source.m_parameter
	    || !source.m_args.empty() || source.m_name.size() != 2 || statement.m_selectAll)
		return false;
	for (const ibQueryProjection& p : statement.m_projections)
		if (p.m_star)
			return false;
	const ibString alias = ibQuerySourceName(source);

	// Each column of the row key equated, in a term of the ON, with what does not read the table: `B.Ref = A.Kind`.
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = joined.GetPrimaryKeyColumns();
	if (key.empty())
		return false;
	std::vector<ibQueryAstExprPtr> terms;
	ibQueryFlattenAnd(join.m_on, terms);
	if (terms.empty())
		terms.push_back(join.m_on);
	const auto isKeyField = [&alias](const ibQueryAstExprPtr& side, const ibBackendQueryColumn& field) {
		return side && side->m_kind == ibQueryAstExprKind::Column && !side->m_arg && side->m_path.size() == 2
		    && side->m_path[0].IsSameAs(alias, false) && side->m_path[1].IsSameAs(field.GetName(), false);
	};
	const auto readsTable = [&alias](const ibQueryAstExprPtr& side) {
		ibQueryReadColumns of;
		of.m_all = false;
		CollectReadNames(side, alias, /*qualifiedOnly*/ true, of);
		return !side || !of.m_names.empty();
	};
	for (const std::shared_ptr<const ibBackendQueryColumn>& field : key) {
		if (field == nullptr)
			return false;
		const bool equated = std::any_of(terms.begin(), terms.end(), [&](const ibQueryAstExprPtr& term) {
			return term && term->m_kind == ibQueryAstExprKind::Compare && term->m_cmp == ibQueryCompareOp::Eq
			    && ((isKeyField(term->m_lhs, *field) && !readsTable(term->m_rhs))
			     || (isKeyField(term->m_rhs, *field) && !readsTable(term->m_lhs)));
		});
		if (!equated)
			return false;
	}

	// …and nothing of it read.
	ibQuerySelect read = statement;   // shallow: the expressions stay shared, only this join's ON is let go
	read.m_joins[static_cast<size_t>(&join - statement.m_joins.data())].m_on = nullptr;
	ibQueryReadColumns qualified;     // `B.x` anywhere, a nested select's `B.x`, `JOIN B.Product AS P`
	qualified.m_all = false;          // (a reading starts as "everything", and a walk adds nothing to everything)
	CollectReadNamesOfSelect(read, alias, /*qualifiedOnly*/ true, qualified);
	if (!qualified.m_names.empty())
		return false;
	for (const ibString& name : ReadColumnsOf(&read, alias).m_names)   // …and every other path's first word
		if (joined.ResolveColumnByName(name) != nullptr)
			return false;
	// A virtual table's arguments read the other sources too (`Balance(&Date, Item = B.Ref)`).
	const auto argumentsRead = [&alias](const ibQuerySource& other) {
		ibQueryReadColumns of;
		of.m_all = false;
		for (const ibQueryAstExprPtr& arg : other.m_args)
			CollectReadNames(arg, alias, /*qualifiedOnly*/ true, of);
		return !of.m_names.empty();
	};
	return !argumentsRead(statement.m_from)
	    && std::none_of(statement.m_joins.begin(), statement.m_joins.end(),
	                    [&argumentsRead](const ibQueryAstJoin& other) { return argumentsRead(other.m_source); });
}

// Build the FROM + JOIN source tree into `b` and the `sources` bindings: the primary source, then each JOIN —
// a named ref-join (`JOIN a.ref AS x`), a CROSS (`ON TRUE`), a comparison ON (`a.x <op> b.y` — plain columns
// or a computed side, any operator), or an auto-join by reference (no ON). Shared by the read
// (ExecuteImpl) and the totals (ExecuteTotals) single-/JOIN-source paths, so every JOIN feature lives in ONE
// place. The caller has already taken the UNION path (its own vertical stack) before calling this.
void BuildSourceTree(const ibQuerySelect& ast, const std::map<ibString, ibValue>& params,
                     ibSubqueryOwner& owner, std::vector<ibSourceBinding>& sources, ibDataQueryBuilder& b,
                     std::vector<ibQueryAstExprPtr>* sourceConditions)
{
	// ⭐ EVERY NESTED SOURCE IS OFFERED TO THE SERVER, whatever stands beside it: a source declared here and read apart, because
	// another of the query is computed in memory, is read with its declaration (MaterialiseLeafToRam, #908). It was guessed here
	// from the text which queries would be read apart, and a joined sum of a document's lines was one of them: the whole table of
	// documents came into memory for a page of forty, which the server reads by its index in two milliseconds (2026-12-27).

	// The door goes in as well: a source that turns out to be a NAMED RESULT is declared ON it
	// (`WITH …`) instead of being read into RAM — see ResolveFrom.
	const std::shared_ptr<const ibBackendQueryable> q0 = ResolveFrom(ast.m_from, params, owner, sourceConditions, b, ast);
	// ⭐⭐ ONE NAME FOR A SOURCE, HERE TOO. `ibQuerySourceName` — the alias if written, the last
	// segment of the name if not — is what the renderer writes and what the constructor matches on,
	// so it is the name the AUTHOR sees. Binding by `m_alias` alone made `BalanceAndTurnovers.Period`
	// resolvable only when somebody had written `AS`, and unresolvable in the very text this product
	// generates.
	if (q0 != nullptr)
		RequireDistinctColumnNumbers(*q0, ibQuerySourceName(ast.m_from), 0, 0);
	sources.push_back({ ibQuerySourceName(ast.m_from), q0 });
	b.From(q0, ast.m_from.m_alias);   // owning handle — see ResolveFrom

	int refJoinSeq = 0;   // synthetic aliases for the intermediate segments of a named ref-join
	for (const ibQueryAstJoin& j : ast.m_joins) {
		const ibQueryJoinKind kind = MapJoinKind(j.m_kind);

		// Named ref-join: `JOIN rootAlias.refA[.refB…] AS alias` — a reference PATH off an existing source
		// (not a metaobject), no ON. Auto-join the chain and bind the FINAL target to `alias`, so a later
		// `alias.field AS x` is a clean qualified column. The first segment must be a live source alias.
		std::shared_ptr<const ibBackendQueryable> refRoot;
		if (NamesReferencePath(j) && (refRoot = SourceForAlias(sources, j.m_source.m_name[0])) != nullptr) {
			if (j.m_source.m_alias.empty())
				ThrowQueryException(0, 0, _("a reference-path JOIN (alias.field) needs an explicit alias (AS)"));
			ExpandRefJoinAlias(b, sources, refRoot,
				std::vector<ibString>(j.m_source.m_name.begin() + 1, j.m_source.m_name.end()),
				j.m_source.m_alias, kind, refJoinSeq);
			continue;
		}

		const std::shared_ptr<const ibBackendQueryable> resolved = ResolveFrom(j.m_source, params, owner, sourceConditions, b, ast);
		const ibString alias = ibQuerySourceName(j.m_source);   // same one name — see the FROM above
		// ⚠ ASKED OF THE WRITTEN ALIAS, not of the name it falls back to. This rule is about an author
		// writing one `AS` twice; two unaliased reads of the same table are a different (and older)
		// shape, and refusing them here would be this change picking up a quarrel that is not its own.
		RequireAliasFree(sources, j.m_source.m_alias, 0, 0);   // duplicate alias -> Fail
		// A join that can add no row, drop none and hand on nothing read is not made — before its twin is minted, so
		// the next reading of the table is numbered and wrapped as if it had never been written.
		if (resolved != nullptr && CanLeaveOutJoin(ast, j, *resolved)) {
			ibJournalInfo(ibT("query.road"), ibT("LEFT JOIN '%s' is not made: nothing of it is read, and its ON names its row key"),
				alias);
			ibQueryProfiler::AddPlanStep(ibString::Format(_("The LEFT JOIN of %s is not made: nothing of it is read"), PlanNameOf(j.m_source)));
			continue;
		}
		// ⭐⭐ A TABLE JOINED TO ITSELF IS TWO SOURCES, and the second one is given its own columns.
		//
		// `FROM T AS A JOIN T AS B` resolves to the SAME queryable both times, and everything below
		// routes a column to its source by asking the sources which of them owns it — so with one set
		// of columns the answer is "A" for both sides and `B.x` reads `A.x`. The wrapper is minted
		// HERE, where the repetition is first visible, and nothing downstream needs to know why the
		// two sides differ: they simply do. (queryable.h, ibAliasQueryable)
		// ⭐⭐ AND EACH FURTHER READING WRAPS THE ONE BEFORE IT — the third takes the second, not the
		// original. Their ids are what has to differ, and an id is the origin's number with the kind
		// stamped on: stamping the SAME origin twice gives the same number twice. Chaining the wrap
		// stamps a number that already carries a kind, and the two twins land apart.
		// ⭐ …AND IN SQL UNDER A WORD OF ITS OWN, as a walk's twin is (wj, above). The author's alias names the source in
		// the statement and may be any word the language takes — a Cyrillic one, `Check` — which an engine refuses as a
		// bare identifier: a table joined to itself under one, a BalanceAndTurnovers joined to itself, read "Token
		// unknown" on Firebird (12-12). One per source, so no two in a FROM are alike; the author's word stays the binding's.
		const ibString sqlAlias = ibString::Format(ibT("tw%d"), static_cast<int>(sources.size()));
		const ibSourceBinding* const prior = LatestReadingOf(sources, resolved);
		std::shared_ptr<const ibBackendQueryable> qi = resolved;
		if (prior != nullptr) {
			const std::shared_ptr<const ibBackendQueryable> inner = prior->m_q;
			qi = std::make_shared<const ibAliasQueryable>(inner, sqlAlias);
		}
		// …and a different source whose numbers are already taken gets the same cure, as many times as it
		// takes: each wrap stamps the kind once more, so the numbers move until none is in use.
		while (SharesColumnNumbers(sources, *qi)) {
			qi = std::make_shared<const ibAliasQueryable>(qi, sqlAlias);
		}
		RequireDistinctColumnNumbers(*qi, alias, 0, 0);
		// 🛑⭐⭐ AND A TWIN IS A SOURCE THIS RUN OPENED — so the RUN owns it, not just the binding.
		//
		// The binding above holds it, and the binding dies with the lowering. What outlives the
		// lowering is the output SCHEMA, which names these very columns: a description hands them to
		// a composition, which walks them when the report is next arranged. So the twin's columns
		// were read after their owner was gone — `m_col` came back as the debug fill (`0xdddddddd`)
		// and the application died inside GetSourceExplorer (dumps of 2026-09-18).
		//
		// ⚠ WHY IT TOOK A SEQUENCE TO SHOW IT. A twin is minted only when two readings SHARE COLUMN
		// NUMBERS — a second reading of one source, or two sources whose columns are the same
		// metatype's. A sequence and its BORDERS are exactly that (the borders table publishes the
		// sequence's own columns), so the first report joining them met it at once; a document joined
		// to a catalog never does, which is why the same query shape over documents was fine.
		//
		// Kept in the RUN's owner, so the twin lives as long as the run reads through it; the schema holds the
		// twin's columns themselves, each by its share.
		if (qi != resolved)
			owner.push_back(qi);
		sources.push_back({ alias, qi });
		// ON TRUE -> cross join (cartesian): written so, or known so before a row is read — `ON (TRUE = TRUE)`,
		// `ON &All` — by the door a WHERE asks (KnownBeforeRows); it went on as a link condition comparing no two
		// sides, and an outer join refused it (#731).
		if (j.m_on && KnownBeforeRows(*j.m_on, params).value_or(false)) {
			b.CrossJoin(qi, kind, alias);
		}
		else if (j.m_on) {
			// AN ARBITRARY LINK CONDITION — `ON a.x = b.y AND a.z = b.w`, which is what the constructor's
			// "custom" link writes. The builder carries ONE join key, so the condition is split: the
			// first comparison IS the key, the rest are filters. They are equivalent for an INNER join
			// and NOT for an outer one, where a condition in ON pre-filters the null-padded side and the
			// same condition in WHERE removes the padded rows afterwards — so the extra terms are only
			// accepted on an INNER join, and an outer one is told to move them itself rather than being
			// quietly given a different result.
			std::vector<ibQueryAstExprPtr> onTerms;
			ibQueryFlattenAnd(j.m_on, onTerms);
			if (onTerms.empty())
				onTerms.push_back(j.m_on);

			// ⭐⭐ A KEY OF SEVERAL FIELDS IS ONE KEY. `ON T.Goods = B.Goods AND T.Warehouse =
			// B.Warehouse` is how two readings of one register meet — a stock statement matches on
			// the ITEM and the WAREHOUSE, and matching on one of them is not a weaker answer, it is
			// the wrong one. Every term that is a plain COLUMN = COLUMN equality joins the key
			// (ibJoinOn::m_alsoOn); the door then hashes the TUPLE.
			//
			// 🛑 An outer join used to be refused here and told to "write the other conditions in
			// WHERE" — advice that silently changes the answer: a condition on the null-producing
			// side, moved to WHERE, removes the padded rows and turns the outer join into an inner
			// one. What is refused now is only what still cannot be carried: a term that is not a
			// column-to-column equality (a constant filter, a computed side) on an OUTER join.
			// ⭐⭐ WHAT MAKES A TERM PART OF THE KEY IS THAT IT COMPARES THE TWO SIDES — not that it
			// compares them with `=`. `ON B.Currency = A.Currency AND B.Period > A.Period` is one
			// sentence: the equality says WHICH series, the inequality says WHERE IN IT. Refusing the
			// second on an outer join left that question unanswerable — a query language with no
			// windows and no scalar subquery has only the join to say it with.
			//
			// What still cannot ride is a term that filters ONE SIDE (a constant, a comparison within
			// one side): on an outer join that is not a key at all, and moving it to WHERE changes the answer.
			// ⭐⭐ …NOR THAT ITS SIDES ARE BARE COLUMNS. `B.Period = DATEADD(A.Period, MONTH, -1)` compares
			// the two sides as surely as `B.Item = A.Item` does: each operand reads one side, and they read
			// different ones. Asked of the columns an operand names, a computed operand answers as a bare one.
			//
			// 🛑 Asked of the operand's KIND ("both are Column"), a computed comparison was no key — and on
			// an INNER join a term that was no key was DROPPED: the rest of an ON was called "filters" and
			// nothing ever applied them. `ON B.Item = A.Item AND B.Period = DATEADD(A.Period, MONTH, -1)`
			// joined on the item alone, every month against every month of it: 36 thousand rows of a
			// turnover table took the x86 process past 3.4 GB and killed it (2026-11-14). An outer join
			// refused the same text as "a term that filters ONE side", which it is not.
			enum : int { kReadsJoined = 1, kReadsNew = 2 };   // which side an operand reads, as a mask; 0 = a constant
			const auto sidesRead = [&](const ibQueryAstExprPtr& operand) {
				std::vector<ibQueryAstExprPtr> columns;
				CollectColumns(operand, columns);
				int read = 0;
				for (const ibQueryAstExprPtr& column : columns) {
					std::shared_ptr<const ibBackendQueryColumn> col = ResolveColumnSingle(sources, *column);
					read |= (col != nullptr && qi->ContainColumn(col)) ? kReadsNew : kReadsJoined;
				}
				return read;
			};
			const auto comparesBothSides = [&](const ibQueryAstExprPtr& term) {
				if (!term || term->m_kind != ibQueryAstExprKind::Compare || !term->m_lhs || !term->m_rhs)
					return false;
				const int lhs = sidesRead(term->m_lhs);
				const int rhs = sidesRead(term->m_rhs);
				return (lhs == kReadsJoined && rhs == kReadsNew) || (lhs == kReadsNew && rhs == kReadsJoined);
			};
			std::vector<ibQueryAstExprPtr> keyTerms, otherTerms;
			for (const ibQueryAstExprPtr& term : onTerms)
				(comparesBothSides(term) ? keyTerms : otherTerms).push_back(term);
			if (!otherTerms.empty() && (keyTerms.size() + otherTerms.size()) > 1 && kind != ibQueryJoinKind::Inner)
				ThrowQueryException(j.m_on->m_line, j.m_on->m_col,
					// 🛑 THE SAME CORRECTION AS THE CONSTANT-ON REFUSAL BELOW: this used to end
					// "anything else belongs in WHERE", and the note four lines above says why that
					// is not true here — on an outer join, moving a one-sided term to WHERE removes
					// the null-padded rows and makes the join inner. The refusal stands; the remedy
					// it named did not.
					_("an outer JOIN ON takes a key of column comparisons (a.x = b.y AND a.z = b.w). "
					  "A term that filters ONE side cannot ride with it, and moving that term to WHERE "
					  "is NOT the same query - it drops the null-padded rows and makes the join inner. "
					  "Put it inside the joined source instead (a subquery, or a virtual table's own "
					  "parameters), or make the join inner if that is what was meant"));

			// The key terms lead, so the first of them becomes the join key proper and the rest ride
			// with it. ⭐ AN EQUALITY LEADS, and a pair of columns before a computed pair: the first pair
			// decides the road (an equality hashes, anything else is a nested loop over every pair), and
			// only a pair of columns can be written to the server. The written order decides nothing — an
			// ON is one condition, its parts ANDed.
			const auto leadRank = [](const ibQueryAstExprPtr& term) {
				return (term->m_cmp == ibQueryCompareOp::Eq ? 0 : 2)
				     + (IsComputedExprAst(*term->m_lhs) || IsComputedExprAst(*term->m_rhs) ? 1 : 0);
			};
			std::stable_sort(keyTerms.begin(), keyTerms.end(),
				[&leadRank](const ibQueryAstExprPtr& x, const ibQueryAstExprPtr& y) { return leadRank(x) < leadRank(y); });
			onTerms = keyTerms;
			onTerms.insert(onTerms.end(), otherTerms.begin(), otherTerms.end());

			// ⭐⭐ …AND WHAT IS NOT THE KEY IS A CONDITION, and goes where conditions go: to the WHERE, by the
			// road a condition written there takes (the source conditions, read with it). On an INNER join
			// the two say the same — a pair the ON rejects is gone, and so is a row the WHERE rejects.
			// ⚠ Unless a later RIGHT or FULL join pads this side with nulls: the ON keeps those rows, the
			// WHERE would drop them. That case is refused rather than answered differently.
			const size_t joinAt = static_cast<size_t>(&j - ast.m_joins.data());
			bool paddedLater = false;
			for (size_t later = joinAt + 1; later < ast.m_joins.size(); ++later) {
				const ibQueryJoinKind laterKind = MapJoinKind(ast.m_joins[later].m_kind);
				paddedLater = paddedLater || laterKind == ibQueryJoinKind::Right || laterKind == ibQueryJoinKind::Full;
			}
			const auto asCondition = [&](const ibQueryAstExprPtr& term) {
				if (paddedLater)
					ThrowQueryException(term->m_line, term->m_col,
						_("a JOIN ON term that does not compare the two sides cannot be carried when a later RIGHT "
						  "or FULL join pads this side with nulls: as a WHERE it would drop the padded rows. Put it "
						  "inside the joined source instead (a subquery)"));
				sourceConditions->push_back(term);
			};

			const ibQueryAstExprPtr on = onTerms.front();
			const bool compares = on->m_kind == ibQueryAstExprKind::Compare;
			// A CONSTANT side (&parameter / value(...) / literal) makes the ON a FILTER, not a join key —
			// `JOIN b ON b.x <op> &p` is, by SQL, a cross join filtered on b.x (Max: params/values usable in a JOIN
			// ON like anywhere a value goes). Emit it as cross-join + WHERE on the column side. Filter-in-ON differs
			// from filter-in-WHERE only for OUTER joins (it pre-filters the null-padded side), so gate to INNER —
			// an outer join wanting this writes the condition in WHERE.
			const auto isValueExpr = [](const ibQueryAstExpr& x) {
				return x.m_kind == ibQueryAstExprKind::Literal
					|| x.m_kind == ibQueryAstExprKind::Param
					|| x.m_kind == ibQueryAstExprKind::Value;
			};
			const bool lhsVal = compares && isValueExpr(*on->m_lhs);
			const bool rhsVal = compares && isValueExpr(*on->m_rhs);
			if (lhsVal != rhsVal && (rhsVal ? on->m_lhs : on->m_rhs)->m_kind == ibQueryAstExprKind::Column) {
				if (kind != ibQueryJoinKind::Inner)
					// 🛑 AND THE ADVICE MUST NOT BE THE THING THAT CHANGES THE ANSWER. This used to end
					// "put the condition in WHERE for an outer join" — which is precisely what the
					// note above says is NOT the same query: a condition on the null-producing side,
					// moved to WHERE, removes the padded rows and turns the outer join into an inner
					// one. An author who follows that gets a result, no warning, and fewer rows than
					// they asked for. A refusal may say what it cannot do; it may not hand out a
					// remedy that quietly means something else.
					ThrowQueryException(on->m_line, on->m_col,
						_("a constant JOIN ON (column <op> value/&param) can only be carried on an INNER join. "
						  "Moving it to WHERE is NOT the same query on an outer join - it drops the "
						  "null-padded rows and makes the join inner. Either the join is inner, or the "
						  "condition belongs inside the joined source itself (a subquery, or a virtual "
						  "table's own parameters)"));
				const ibQueryAstExpr& colE = rhsVal ? *on->m_lhs : *on->m_rhs;
				const ibQueryAstExpr& valE = rhsVal ? *on->m_rhs : *on->m_lhs;
				// When the value is on the LEFT the comparison direction flips for `col <op> value`.
				ibQueryCompareOp cmp = on->m_cmp;
				if (lhsVal) switch (cmp) {
					case ibQueryCompareOp::Lt: cmp = ibQueryCompareOp::Gt; break;
					case ibQueryCompareOp::Le: cmp = ibQueryCompareOp::Ge; break;
					case ibQueryCompareOp::Gt: cmp = ibQueryCompareOp::Lt; break;
					case ibQueryCompareOp::Ge: cmp = ibQueryCompareOp::Le; break;
					default: break;   // Eq / Ne are symmetric
				}
				const ibQueryFilterOp fop =
					cmp == ibQueryCompareOp::Eq ? ibQueryFilterOp::Equal
					: cmp == ibQueryCompareOp::Ne ? ibQueryFilterOp::NotEqual
					: cmp == ibQueryCompareOp::Lt ? ibQueryFilterOp::Less
					: cmp == ibQueryCompareOp::Le ? ibQueryFilterOp::LessEqual
					: cmp == ibQueryCompareOp::Gt ? ibQueryFilterOp::Greater
					                              : ibQueryFilterOp::GreaterEqual;
				std::shared_ptr<const ibBackendQueryColumn> col = ResolveColumnSingle(sources, colE);
				b.CrossJoin(qi, kind, alias);
				b.Where(col, fop, EvalValue(valE, params));
				for (size_t k = 1; k < onTerms.size(); ++k)
					asCondition(onTerms[k]);
			}
			else if (keyTerms.empty()) {
				// Not a comparison of the two sides (`A.x = A.y`, `A.x + B.y > 10`, `A.x = B.y OR A.x = B.z`): there is no key,
				// and what the ON says is a product narrowed by conditions — which an outer join cannot say.
				if (kind != ibQueryJoinKind::Inner)
					ThrowQueryException(on->m_line, on->m_col, _("a JOIN ON clause must compare two sides (a.x <op> b.y), or be TRUE for a cross join"));
				b.CrossJoin(qi, kind, alias);
				for (const ibQueryAstExprPtr& term : onTerms)
					asCondition(term);
			}
			else {
				// Each key term as a pair of sides, the sources joined so far on the LEFT — turned round,
				// its comparison mirrored, where the author named the joined source first. JoinNode turns
				// a pair of columns itself; which source an EXPRESSION reads it cannot see, so a computed
				// pair is turned here (read over the wrong table, every side was empty).
				const auto pairOf = [&](const ibQueryAstExpr& left, const ibQueryAstExpr& right, ibJoinCompareOp op) {
					ibJoinKeyPart part;
					part.m_op = op;
					if (IsComputedExprAst(left) || IsComputedExprAst(right)) {
						// No dot-walk inside the expression — BuildColumnExprFromAst refuses one.
						part.m_exprL = BuildColumnExprFromAst(sources, left, params);
						part.m_exprR = BuildColumnExprFromAst(sources, right, params);
					}
					else {
						part.m_colL = ResolveColumnSingle(sources, left);
						part.m_colR = ResolveColumnSingle(sources, right);
					}
					return part;
				};
				const auto keyPart = [&](const ibQueryAstExprPtr& term) {
					const bool turned = sidesRead(term->m_lhs) == kReadsNew;
					const ibQueryAstExpr& left  = turned ? *term->m_rhs : *term->m_lhs;
					const ibQueryAstExpr& right = turned ? *term->m_lhs : *term->m_rhs;
					const ibJoinCompareOp op = turned ? ibMirrorJoinOp(MapJoinOp(term->m_cmp)) : MapJoinOp(term->m_cmp);
					if (left.m_kind != ibQueryAstExprKind::Row || right.m_kind != ibQueryAstExprKind::Row)
						return pairOf(left, right, op);
					// Two references put in order (CompareInOrder, queryRewrite.cpp): what they are sorted by, and then themselves.
					ibJoinKeyPart part = pairOf(*left.m_args.back(), *right.m_args.back(), op);
					for (size_t at = 0; at + 1 < left.m_args.size() && at + 1 < right.m_args.size(); ++at)
						part.m_before.push_back(pairOf(*left.m_args[at], *right.m_args[at], ibJoinCompareOp::Eq));
					return part;
				};

				// …AND THE REST OF THE KEY, each part with the comparison the author wrote. The parts are
				// no longer required to be equalities: the door hashes the equal ones and checks the
				// rest per candidate pair, which is what lets one ON hold both halves of "the next
				// record of the same series".
				ibJoinOn whole;
				static_cast<ibJoinKeyPart&>(whole) = keyPart(keyTerms.front());   // = -> equi; <,<=,>,>=,<> -> theta
				for (size_t k = 1; k < keyTerms.size(); ++k)
					whole.m_alsoOn.push_back(keyPart(keyTerms[k]));
				b.Join(qi, whole, kind, alias);
				for (const ibQueryAstExprPtr& term : otherTerms)
					asCondition(term);   // an INNER join's — an outer one with such a term was refused above
			}
		}
		else {
			// ⭐⭐ NO LINK MEANS THE PRODUCT. A link either exists or it does not; where it does not,
			// every row of one table stands against every row of the other — add Products and Features
			// and you asked for count(Products) × count(Features). It is an ordinary thing to write,
			// and what narrows it is a condition.
			//
			// It used to auto-join by reference here — the engine looked for a reference between the
			// tables and quietly joined on it. That is a link nobody wrote: invisible in the text,
			// absent from the constructor's list of links, and impossible to remove because there was
			// nothing to remove. Worse, the same query meant different things depending on whether
			// some column happened to refer to the other table.
			//
			// (The reference walk is not lost. It is what a dot-walk IS — `Order.Client.Name` — and
			// the named ref-path join above, both of which SAY so. What is gone is the guess.)
			//
			b.CrossJoin(qi, kind, alias);
		}
	}
}

} // namespace ibLowering

//////////////////////////////////////////////////////////////////////
// L4-2 — recorded-lambda lowering (the Queryable fold reuses the same
// file-local builders the text language lowers through). Bail = empty,
// never a thrown user error: untranslatable folds fall back to RAM.
//////////////////////////////////////////////////////////////////////

ibQueryPredicatePtr ibQueryLowering::LowerLambdaPredicate(const std::shared_ptr<const ibBackendQueryable>& source,
                                                          const ibQueryAstExpr& expr,
                                                          const std::map<ibString, ibValue>& captured)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	if (source == nullptr)
		return nullptr;
	const std::vector<ibSourceBinding> sources{ { ibEmptyString, source } };
	try {
		// One source, so a walk is a filter's as the text's WHERE has it (allowWhereDotWalk): over a table the statement
		// joins it, over a source computed in memory its target is copied beside the rows (OverMemorySpace). Refused
		// there, a role narrowing by `x.Employee.Company` was a role that failed, and closed the calculation register's
		// tables whole to whom it only narrowed.
		return BuildWherePredicate(sources, expr, captured, /*allowDotWalk*/ true);
	}
	catch (...) {
		return nullptr;   // resolution / subset failure -> the fold bails to RAM
	}
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibQueryLowering::LowerLambdaColumnPath(
	const std::shared_ptr<const ibBackendQueryable>& source, const ibQueryAstExpr& expr)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	if (source == nullptr || expr.m_kind != ibQueryAstExprKind::Column)
		return {};
	const std::vector<ibSourceBinding> sources{ { ibEmptyString, source } };
	try {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, expr);
		if (cols.size() > 1 && !source->GetProvider().CanJoinOn(nullptr /* the base's statement */))
			return {};   // dot-walk needs a source the base's statement reads
		return cols;
	}
	catch (...) {
		return {};
	}
}

ibQueryColumnExprPtr ibQueryLowering::LowerLambdaColumnExpr(
	const std::shared_ptr<const ibBackendQueryable>& source, const ibQueryAstExpr& expr,
	const std::map<ibString, ibValue>& captured)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	if (source == nullptr || !IsComputedExprAst(expr))
		return nullptr;   // only arithmetic / CASE; a plain column / dot-walk / structure is handled elsewhere
	const std::vector<ibSourceBinding> sources{ { ibEmptyString, source } };
	try {
		GateComputedExpr(sources, expr);   // single physical source only (no JOIN, no computed / RAM source)
		return BuildColumnExprFromAst(sources, expr, captured);
	}
	catch (...) {
		return nullptr;   // resolution failure -> caller bails to RAM
	}
}

//////////////////////////////////////////////////////////////////////
// ibQueryLowering::Execute
//////////////////////////////////////////////////////////////////////

ibDataQueryResult ibQueryLowering::Execute(const ibQuerySelect& astIn,
                                           const std::map<ibString, ibValue>& params,
                                           std::vector<ibQueryOutputColumn>& outSchema)
{
	return ExecuteImpl(astIn, params, outSchema, ibReadPageRequest{}, nullptr, nullptr);
}

ibDataQueryResult ibQueryLowering::Execute(const ibQuerySelect& astIn,
                                           const std::map<ibString, ibValue>& params,
                                           std::vector<ibQueryOutputColumn>& outSchema,
                                           const ibReadPageRequest& page)
{
	return ExecuteImpl(astIn, params, outSchema, page, nullptr, nullptr);
}

ibDataQueryResult ibQueryLowering::Execute(const ibQuerySelect& astIn,
                                           const std::map<ibString, ibValue>& params,
                                           std::vector<ibQueryOutputColumn>& outSchema,
                                           const ibReadPageRequest& page,
                                           ibRenderedPageCache& cache, const ibPageSignature& signature)
{
	return ExecuteImpl(astIn, params, outSchema, page, &cache, &signature);
}

// A QUERY WITH NO TABLE. `SELECT 1` returns one row holding 1 — the way a constant, a parameter or
// a computed expression is asked for without reading anything. The row is built here, from the
// projections themselves; the door is never opened, because there is no source to open it on.
//
// The columns are SYNTHETIC (the same ibSyntheticScalarColumn the totals measures use), so the
// result is read back exactly like any other — by name, through the normal schema.
ibDataQueryResult ibQueryLowering::ExecuteSourceless(const ibQuerySelect& ast,
                                                    const std::map<ibString, ibValue>& params,
                                                    std::vector<ibQueryOutputColumn>& outSchema)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	if (ast.m_selectAll || ast.m_projections.empty())
		ThrowQueryException(0, 0, _("SELECT * needs a table to read: name one after FROM"));

	ibQueryRamTable table;
	std::vector<ibValue> values;
	ibQueryId nextId = 0;

	int index = 0;
	for (const ibQueryProjection& projection : ast.m_projections) {
		if (!projection.m_expr)
			continue;
		if (projection.m_expr->m_kind == ibQueryAstExprKind::Column)
			ThrowQueryException(projection.m_expr->m_line, projection.m_expr->m_col, ibString::Format(
				_("'%s' is a field, and this query reads no table: name one after FROM"),
				projection.m_expr->m_path.empty() ? ibString() : projection.m_expr->m_path.back()));

		// EvalValue answers a literal, a parameter and the arithmetic / CASE built out of them —
		// which is exactly the set a query with no rows behind it can mean.
		const ibValue value = EvalValue(*projection.m_expr, params);
		const ibString name = OutputNameFor(ast, projection, index++);

		auto column = std::make_shared<ibSyntheticScalarColumn>(name, nextId++, ibBackendColumnRawDB::RawType::String);
		table.AddColumn(column->GetColumnId(), name, ibTypeDescription());
		values.push_back(value);

		ibQueryOutputColumn oc;
		oc.m_name = name;
		oc.m_col  = std::move(column);
		outSchema.push_back(std::move(oc));
	}

	const long row = table.AppendRow();
	for (size_t i = 0; i < outSchema.size() && i < values.size(); ++i)
		table.SetCell(row, outSchema[i].m_col->GetColumnId(), values[i]);

	return ibDataQueryResult(std::move(table), nullptr);
}

//////////////////////////////////////////////////////////////////////
// ibQueryLowering::DescribeOutput — the schema WITHOUT the read
//////////////////////////////////////////////////////////////////////

void ibQueryLowering::DescribeOutput(const ibQuerySelect& astIn,
                                     const std::map<ibString, ibValue>& set,
                                     std::vector<ibQueryOutputColumn>& outSchema)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	outSchema.clear();
	const std::map<ibString, ibValue> params = WithEveryParameter(astIn, set);   // describing — see WithEveryParameter

	// TOTALS describes its DETAIL. A totals query answers with a TREE, and the levels of that tree are
	// made at the fold — but what a host asks this question for is "which fields does this query put
	// in front of me", and those are the detail columns: they are what a filter, a sort and a grouping
	// can name. So the clause is set aside and the select underneath is described.
	const ibQuerySelectPtr every = WithEveryColumn(astIn);   // which columns there are, a parameter may still decide
	ibQuerySelectPtr detail = every;
	if (astIn.m_hasTotals) {
		detail = std::make_shared<ibQuerySelect>(every ? *every : astIn);
		detail->m_totalsBy.clear();
		detail->m_totalsAggregates.clear();
		detail->m_totalsOverall = false;
		detail->m_hasTotals = false;
	}

	const ibQuerySelectPtr grains = WithGrainsSpelled(detail ? *detail : astIn);
	const ibQuerySelectPtr astOpt = ibQueryRewrite::Rewrite(grains ? *grains : detail ? *detail : astIn);
	DecideAuto(*astOpt);
	const ibQuerySelect& ast = *astOpt;

	// NO SOURCE — `SELECT 1`. The columns are synthetic and named by the projections alone, so the
	// answer is built here rather than through a door there is nothing to open.
	if (ast.m_from.m_name.empty() && !ast.m_from.m_subquery && ast.m_joins.empty()) {
		if (ast.m_selectAll || ast.m_projections.empty())
			ThrowQueryException(0, 0, _("SELECT * needs a table to read: name one after FROM"));

		ibQueryId nextId = 0;
		int index = 0;
		for (const ibQueryProjection& projection : ast.m_projections) {
			if (!projection.m_expr)
				continue;
			if (projection.m_expr->m_kind == ibQueryAstExprKind::Column)
				ThrowQueryException(projection.m_expr->m_line, projection.m_expr->m_col, ibString::Format(
					_("'%s' is a field, and this query reads no table: name one after FROM"),
					projection.m_expr->m_path.empty() ? ibString() : projection.m_expr->m_path.back()));

			const ibString name = OutputNameFor(ast, projection, index++);

			ibQueryOutputColumn oc;
			oc.m_name = name;
			oc.m_col  = std::make_shared<ibSyntheticScalarColumn>(name, nextId++, ibBackendColumnRawDB::RawType::String);
			outSchema.push_back(std::move(oc));
		}
		return;
	}

	// The sources this description opened. They must outlive PopulateBuilder (which resolves columns
	// through them) and no longer — nothing is read, so they are released the moment we return.
	ibSubqueryOwner subOwners;

	std::vector<ibSourceBinding> sources;
	ibDataQueryBuilder b;
	std::vector<ibQueryAstExprPtr> sourceConditions;   // conditions written INSIDE a virtual table call
	BuildSourceTree(ast, params, subOwners, sources, b, &sourceConditions);
	// The rewritten clone is this description's own: its stars are written out in it, for every reading below.
	if (const ibQuerySelectPtr spelled = WithStarsSpelled(ast, sources))
		*astOpt = *spelled;

	// AND HERE IT STOPS. PopulateBuilder is where names become columns and the output schema is
	// decided; the terminal below it (Execute / SelectAggregate) is where rows are read. Describing
	// is the first half without the second.
	//
	// ⚠ AN OUTPUT ANSWERED OVER THE ROW IS DESCRIBED TOO — `CAST(T.Qty AS Number(15, 2))`, `PRESENTATION(x)`. With
	// nowhere to put it the projection refused it as unreadable, and a composition or a dynamic list over such a
	// query had no columns at all. Collected here and dropped: nothing is read, so nothing asks it anything.
	std::vector<ibQueryColumnSelect> answeredOverRow;
	PopulateBuilder(ast, params, sources, b, outSchema, /*asSubquery*/false, sourceConditions, &answeredOverRow);

	// ⭐ A FIELD READ FROM THE STATEMENT'S OWN ROWS IS THE FIELD, NOT A COLUMN OF A NESTED QUERY (#936). A statement that
	// computes over a join what only its rows can compute — `CASE WHEN S.Paid > S.Amount …` — is read one level down, and
	// each field it names came back as a column of that query, with an id of that query's: a dynamic list took none of
	// its outputs for the main table's attributes and read every row's key by an id no row held, so a click made no row
	// current. Those rows are described the same way, however deep they were taken, and what is named above is theirs.
	if (ast.m_from.m_ownRows) {
		std::vector<ibQueryOutputColumn> rows;
		DescribeOutput(*ast.m_from.m_subquery, params, rows);
		for (size_t at = 0; at < outSchema.size() && at < ast.m_projections.size(); ++at) {
			const ibQueryAstExprPtr& read = ast.m_projections[at].m_expr;
			if (!read || read->m_kind != ibQueryAstExprKind::Column)
				continue;   // computed up here
			const auto field = std::find_if(rows.begin(), rows.end(),
				[&read](const ibQueryOutputColumn& row) { return row.m_name.IsSameAs(read->m_path.back(), false); });
			if (field != rows.end())
				outSchema[at].m_col = field->m_col;
		}
	}
}

// ⭐ THE STATEMENT AS IT RUNS — one pass, for the rows and for the totals over them: its grouping sets spelled, the reader's filter placed, what the
// periodicity given leaves out empty, the optimizer's rules (queryRewrite.h: negations, conditions down, nested FROMs
// flattened), and Auto the word of what is still read. A deep clone: the Query value's cached parse is never changed.
static ibQuerySelectPtr RewriteToRun(const ibQuerySelect& sel, const std::map<ibString, ibValue>& params)
{
	const ibQuerySelectPtr sets    = WithSetsSpelled(sel);
	const ibQuerySelectPtr placed  = WithFilterPlaced(sets ? *sets : sel);
	const ibQuerySelect& whole     = placed ? *placed : sets ? *sets : sel;
	const ibQuerySelectPtr present = WithAbsentColumnsEmpty(whole, params);
	const ibQuerySelect& settled   = present ? *present : whole;
	const ibQuerySelectPtr grains  = WithGrainsSpelled(settled);
	const ibQuerySelectPtr run     = ibQueryRewrite::Rewrite(grains ? *grains : settled, RewriteAsks(params));
	DecideAuto(*run);
	return run;
}

ibDataQueryResult ibQueryLowering::ExecuteImpl(const ibQuerySelect& astIn,
                                               const std::map<ibString, ibValue>& params,
                                               std::vector<ibQueryOutputColumn>& outSchema,
                                               const ibReadPageRequest& pageIn,
                                               ibRenderedPageCache* cache, const ibPageSignature* signature)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	const ibQueryProfiler::ibPlanScope plan;   // …and what is decided about it, for whoever measures
	RefuseIfQueryStackLow(0, 0);
	ibQuerySelectPtr astOpt = RewriteToRun(astIn, params);
	if (!astOpt->m_unions.empty() && !astOpt->m_orderBy.empty())
		astOpt = WithSelectOneLevelDown(astOpt, params);   // a union is sorted as the one source it is
	const ibQuerySelect& ast = *astOpt;

	if (ast.m_hasTotals)
		ThrowQueryException(0, 0, _("hierarchical TOTALS execution goes through ExecuteTotals, not Execute"));

	// NO SOURCE — `SELECT 1`, `SELECT &Param`, `SELECT CASE WHEN … END`. A legitimate query that
	// touches no table: it yields ONE row carrying the projected values. There is no door to open
	// and nothing to read, so it is answered right here, from a one-row RAM table.
	//
	// A COLUMN in such a query is refused, and the message says why rather than "unknown attribute":
	// the name is not unknown, there is simply nowhere to read it FROM.
	if (ast.m_from.m_name.empty() && !ast.m_from.m_subquery && ast.m_joins.empty()
	    && ast.m_unions.empty())
		return ExecuteSourceless(ast, params, outSchema);

	// Sources built for this run (subqueries / UNION branches) — must live until the door's terminal call.
	ibSubqueryOwner subOwners;

	// UNION — stack the branches vertically (the composer realizes it). The branch queryables live in
	// subOwners through the materialising terminal inside LowerUnion.
	if (!ast.m_unions.empty())
		return LowerUnion(ast, params, outSchema, subOwners);

	std::vector<ibSourceBinding> sources;
	ibDataQueryBuilder b;
	std::vector<ibQueryAstExprPtr> sourceConditions;
	BuildSourceTree(ast, params, subOwners, sources, b, &sourceConditions);
	// The rewritten clone is this run's own: its stars are written out in it, for every reading below.
	if (const ibQuerySelectPtr spelled = WithStarsSpelled(ast, sources))
		*astOpt = *spelled;

	// SELECT ALLOWED — carried to the door, which owns what a refusal turns into.
	b.Allowed(ast.m_allowed);

	// …and the outputs no engine can be asked for — an expression standing OVER a fold. They are
	// collected while the projections are read and handed to the RESULT, which is what evaluates them.
	std::vector<ibQueryColumnSelect> computedOverRow;
	const bool aggregate = PopulateBuilder(ast, params, sources, b, outSchema, /*asSubquery*/false,
	                                       sourceConditions, &computedOverRow);

	// DISTINCT over an output answered over the finished row — see PopulateBuilder: the door was not told,
	// so the rows are read whole, each output asked, and the duplicates of what the author SEES dropped;
	// TOP then counts the rows that remain.
	const bool dedupeOverRow = ast.m_distinct && !computedOverRow.empty();

	// …and a GROUP BY key answered over the finished row (GroupsOverRow).
	const bool refoldOverRow = aggregate && GroupsOverRow(ast, computedOverRow);

	// …and an ORDER BY naming such an output: PopulateBuilder left the order out, so the rows are sorted once the
	// outputs are known (SortOverRow) — and TOP waits for the sort, as it waits for the dedupe.
	const bool sortOverRow = !computedOverRow.empty() && SortsOverRow(ast, computedOverRow);
	const long topBeforeSort = sortOverRow ? 0 : ast.m_top;

	if (aggregate) {
		// SELECT TOP n + GROUP BY — the door's aggregate-terminal row limit: the statement renders the
		// dialect LIMIT.
		if (ast.m_top > 0 && !dedupeOverRow && !refoldOverRow && !sortOverRow)
			b.Top(ast.m_top);
		ibDataQueryResult aggregated = b.SelectAggregate();
		if (!computedOverRow.empty())
			aggregated.SetComputedOverRow(std::move(computedOverRow));
		if (refoldOverRow)
			aggregated = RefoldOverRow(std::move(aggregated), outSchema, ast, topBeforeSort);
		else if (dedupeOverRow)
			aggregated = DedupeOverRow(std::move(aggregated), outSchema, topBeforeSort);
		if (sortOverRow)
			aggregated = SortOverRow(std::move(aggregated), outSchema, ast, ast.m_top);
		return aggregated;
	}

	// The external envelope drives the cursor; a `TOP n` in the text still caps the
	// page — the smaller positive count wins (0 = unbounded on either side). With a
	// caller-owned page cache the door reuses the rendered SQL, rebinding the anchor.
	ibReadPageRequest page = pageIn;
	if (ast.m_top > 0 && !dedupeOverRow && !sortOverRow && (page.m_count <= 0 || ast.m_top < page.m_count))
		page.m_count = ast.m_top;
	ibDataQueryResult rows = cache != nullptr && !dedupeOverRow && !sortOverRow ? b.Execute(page, *cache, *signature) : b.Execute(page);
	if (!computedOverRow.empty())
		rows.SetComputedOverRow(std::move(computedOverRow));
	if (dedupeOverRow)
		rows = DedupeOverRow(std::move(rows), outSchema, topBeforeSort);
	if (sortOverRow)
		rows = SortOverRow(std::move(rows), outSchema, ast, ast.m_top);
	return rows;
}

//////////////////////////////////////////////////////////////////////
// ibQueryLowering::ExecuteTotals — hierarchical subtotals (TOTALS … BY …)
//////////////////////////////////////////////////////////////////////

// Does an expression of the totals read the output `name` of the statement one level down — `S`, `q_rows.S`?
static bool ReadsOutput(const ibQueryAstExpr& e, const ibString& name)
{
	if (e.m_kind == ibQueryAstExprKind::Column && !e.m_arg && !e.m_path.empty() && e.m_path.size() <= 2
	    && e.m_path.back().IsSameAs(name, false))
		return true;
	bool reads = false;
	ibQueryForEachOperand(e, [&reads, &name](const ibQueryAstExprPtr& child) {
		if (!reads && child && ReadsOutput(*child, name)) reads = true;
	});
	return reads;
}

// ⭐ WHAT A TOTALS LEVEL'S FIELD FIXES BESIDE IT — the outputs of the statement one level down (WithSelectOneLevelDown)
// whose expression walks on from the field's own, or names it again: `Д.Recorder.Date AS DocDate` beside `Д.Recorder AS
// Recorder`. A walk is fixed by what it walks from (the GROUP BY completion's rule), so every record of the field's group
// holds the same, and its heading holds it too (ibTotalLevel::m_carried, #903). A figure the totals fold is the
// heading's own, and is not carried. `field` is the level's field as the totals read it — `q_rows.Recorder`.
static std::vector<std::shared_ptr<const ibBackendQueryColumn>> CarriedBy(const ibQuerySelect& ast,
	const std::vector<ibSourceBinding>& sources, const ibQueryAstExpr& field)
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> carried;
	// (A union's other branches put what they like under the first one's names: a walk in the first fixes nothing there.)
	const std::shared_ptr<ibQuerySelect>& inner = ast.m_from.m_subquery;
	if (inner == nullptr || !inner->m_unions.empty() || field.m_kind != ibQueryAstExprKind::Column || field.m_arg
	    || field.m_path.size() != 2)
		return carried;
	const auto readsAPath = [](const ibQueryProjection& p) {
		return !p.m_star && p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Column && !p.m_expr->m_arg;
	};
	const auto key = std::find_if(inner->m_projections.begin(), inner->m_projections.end(),
		[&](const ibQueryProjection& p) { return readsAPath(p) && p.m_alias.IsSameAs(field.m_path.back(), false); });
	if (key == inner->m_projections.end())
		return carried;
	const std::vector<ibString>& from = key->m_expr->m_path;
	for (const ibQueryProjection& p : inner->m_projections) {
		if (&p == &*key || !readsAPath(p) || p.m_expr->m_path.size() < from.size()
		    || !std::equal(from.begin(), from.end(), p.m_expr->m_path.begin(),
		                   [](const ibString& a, const ibString& b) { return a.IsSameAs(b, false); }))
			continue;
		if (std::any_of(ast.m_totalsAggregates.begin(), ast.m_totalsAggregates.end(),
		        [&p](const ibQueryTotalAggregate& a) { return a.m_expr && ReadsOutput(*a.m_expr, p.m_alias); }))
			continue;
		const ibQueryAstExprPtr read = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		read->m_path = { field.m_path.front(), p.m_alias };
		if (const std::vector<std::shared_ptr<const ibBackendQueryColumn>> path = ResolvePath(sources, *read); path.size() == 1)
			carried.push_back(path.front());
	}
	return carried;
}

ibDataQueryResult ibQueryLowering::ExecuteTotals(const ibQuerySelect& astIn,
                                                 const std::map<ibString, ibValue>& params,
                                                 std::vector<ibQueryOutputColumn>& outSchema,
                                                 const ibReadPageRequest& page,
                                                 ibTotalsRead* outRead,
                                                 bool withDetails,
                                                 const ibTotalsLayout& layout)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	const ibQueryProfiler::ibPlanScope plan;   // …and what is decided about it, for whoever measures
	// The same pass as Execute's, and the SELECT is then read one level down, by the statement's own road, so the
	// totals fold its rows and read it no second way (WithSelectOneLevelDown).
	const ibQuerySelectPtr astOpt = WithSelectOneLevelDown(RewriteToRun(astIn, params), params);
	const ibQuerySelect& ast = *astOpt;

	// OVERALL ON ITS OWN IS A WHOLE TOTALS QUERY — one row folding everything, no dimensions. So
	// what is refused is a TOTALS asking for no level at all, not a TOTALS with no dimension.
	// ⚠ AND THE NODES COUNT. A query may put every level on `SPLIT` nodes and leave the common ladder
	// empty (`TOTALS SUM(x) BY SPLIT A BY …`), which is a perfectly ordinary report with two tables —
	// asked only of `m_totalsBy` this refused it outright, because the levels were somewhere the
	// question did not look (live, 2026-08-27).
	bool anyNodeLevels = false;
	for (const ibQueryTotalSplit& node : ast.m_totalsSplits)
		if (!node.m_levels.empty()) { anyNodeLevels = true; break; }

	if (ast.m_totalsBy.empty() && !anyNodeLevels && !ast.m_totalsOverall)
		ThrowQueryException(0, 0, _("TOTALS needs at least one BY dimension, or BY OVERALL"));
	// TOP + TOTALS — the limit caps the DETAIL rows the fold runs over (the first n by ORDER BY), NOT the
	// subtotal tree. Applied as the page count on the detail read at the terminal below.

	ibSubqueryOwner owner;

	// FROM — the statement one level down (WithSelectOneLevelDown): its sources, joins, unions, WHERE and grouping
	// were read by the statement's own road, and what stands here is ONE source of plain fields. The flat read
	// (b.Execute -> ExecuteRead) realizes it (declared to the server, or rows), the TotalBy config is stamped on the
	// result, and the runtime folds the ONE snapshot — no separate totals terminal. (query-language-arc.md §22.1b, §36)
	std::vector<ibSourceBinding> sources;
	ibDataQueryBuilder b;
	std::vector<ibQueryAstExprPtr> totalsSourceConditions;   // none: a nested source takes no call arguments
	BuildSourceTree(ast, params, owner, sources, b, &totalsSourceConditions);

	// SELECT ALLOWED reaches the totals read the same way — a report over a composite type is
	// exactly where the quiet form is the honest one.
	b.Allowed(ast.m_allowed);

	// What the levels come back as: the tree folded whole — unless the fold below is handed a page of the one level a
	// list drills and its provider's GROUP BY reads just that page (docs: group-level paging).
	if (outRead != nullptr)
		*outRead = ibTotalsRead::Fold;

	outSchema.clear();
	// Plain ordinals: the column class stamps its own kind on them (ibSyntheticOutputColumn), and the
	// names below read the same ordinal.
	ibQueryId nextSynthId = 0;

	// ⭐⭐ THE OUTPUT NAMES — WHAT THE RESULT CALLS ITS FIELDS, built BEFORE anything in TOTALS is
	// resolved, because TOTALS are taken OVER THE RESULT and name its fields, not the tables'.
	//
	// This is the alias table the Unions tab shows: with a union it is the COMMON name every branch
	// lines up under, and with a single source it is still the name `SELECT` gave the field. A total
	// says `BY PredefinedName`, not `BY Catalog1.PredefinedName` — the second is a path into a table
	// that a two-branch union may not even have (Max, 2026-08-22, pointing at the Unions tab: "these
	// names are what the totals take").
	//
	// It used to be built AFTER the dimension loop and served the aggregates alone, so a dimension
	// could only ever be a source path — and the constructor compensated by writing source paths into
	// the Totals tab, which is a shim standing in for a missing resolution.
	std::map<ibString, const ibQueryProjection*, ibNoCaseLess> selectByName;
	{
		int idx = 0;
		for (const ibQueryProjection& p : ast.m_projections) {
			if (p.m_star || !p.m_expr) continue;
			selectByName[OutputNameFor(ast, p, idx++)] = &p;
		}
	}

	// A NAME IS THE RESULT'S FIELD FIRST. The LEADING segment — `BY Posted`, `BY Parent.Description` —
	// is looked up among the output names and replaced by the path that field was SELECTed by, so the
	// walk continues from there: `Parent` standing for `Catalog1.Parent` makes the second one
	// `Catalog1.Parent.Description`, which is what the sources can answer.
	//
	// Left alone: a name no projection claims (it is a source field, resolved as always), and a field
	// SELECTed as anything but a plain column — an expression has no path to walk INTO, so
	// `BY <computed>` stays exactly the expression it was and a dot after it is a real error rather
	// than a silently different reading.
	// The aggregates must name fields the SELECT declared — the same rule the constructor's verdict
	// asks, asked once, in the name check (CheckTotalsNameSelectedFields, queryNameCheck.cpp). Here it runs
	// before anything is built, so a query that will not hold up says so before it reads a row.
	CheckTotalsNameSelectedFields(ast);

	auto throughAlias = [&selectByName](const ibQueryAstExprPtr& expr) -> ibQueryAstExprPtr {
		if (!expr || expr->m_kind != ibQueryAstExprKind::Column || expr->m_path.empty())
			return expr;
		const auto it = selectByName.find(expr->m_path.front());
		if (it == selectByName.end() || !it->second->m_expr)
			return expr;
		const ibQueryAstExprPtr& stands = it->second->m_expr;
		if (expr->m_path.size() == 1)
			return stands;                                          // the field itself
		if (stands->m_kind != ibQueryAstExprKind::Column)
			return expr;                                            // nothing to walk into
		ibQueryAstExprPtr walked = ibQueryAstExpr::Make(ibQueryAstExprKind::Column);
		walked->m_path = stands->m_path;
		walked->m_path.insert(walked->m_path.end(), expr->m_path.begin() + 1, expr->m_path.end());
		walked->m_line = expr->m_line; walked->m_col = expr->m_col;   // the diagnostics point at what was WRITTEN
		return walked;
	};

	// BY OVERALL — the level above them all. Nothing to resolve and nothing to group by: the fold's
	// root already holds the whole-result aggregates, so this only says to walk it as a row.
	b.TotalsOverall(ast.m_totalsOverall);

	// The columns the levels group by, IN LEVEL ORDER — the sort the detail read is given below, so
	// that the rows of one group arrive together and the groups arrive in a repeatable order.
	// ⚠ THE PATH, NOT ONLY THE LEAF. A dot-walked level's column is a SYNTHETIC one — it exists as a
	// projection alias off a joined table (`… AS dim0`) and belongs to no table by that name. Sorting
	// by the column POINTER renders `MainTable."dim0"`, a field the main table does not have, and the
	// whole query dies. The path form routes the sort through the same join the projection uses.
	struct LevelSort {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;   // dot-walk — sort through the join
		std::shared_ptr<const ibBackendQueryColumn>              m_col;    // plain column

		// ⭐⭐ …OR THE OUTPUT'S NAME, when the level groups by something READ BY ALIAS.
		//
		// A dot-walk output (`Product.Parent AS ProductGroup`) resolves to the walk's LEAF, and that
		// column belongs to the joined table — sorting by the pointer names it as `fld<metaId>` on a
		// source that has no such field (`-206 Column unknown FLD1012_RRREF`, 2026-08-31). Out here
		// the value exists under the OUTPUT's own name, so the name is what to sort by; it is
		// resolved against the query's source at the moment the sort is spent, which is the first
		// point where that source is known.
		ibString                                 m_name;
	};
	std::vector<LevelSort> levelOrder;
	// The columns the LEVELS group by — collected as they resolve, spent where the aggregates are
	// built (a level's key and an aggregate cannot share one slot).
	std::set<std::shared_ptr<const ibBackendQueryColumn>> levelCols;

	// The dimension levels, IN ORDER (each yields a subtotal node; the root is the grand total). They
	// are the leading output columns (their group key at each node — read by GetValue(col)).
	size_t levelIndex = 0;
	// ⭐ WHERE A LEVEL CAN BE ADDRESSED FROM — filled as the levels are lowered, read by the
	// aggregates below (`OVER <level>`). See the note at the registration site.
	struct ibScopeAddress {
		ibString                       m_name;
		std::shared_ptr<ibTotalBranch> m_branch;
		int                            m_depth = 0;
	};
	std::vector<ibScopeAddress> scopeByName = { { ibQueryKeywordText(ibQueryKeyword::Overall), nullptr, 0 } };   // a handful — matched case-insensitively
	// ⭐⭐ …AND A BRANCH CONTINUES THE COMMON LADDER RATHER THAN THE LIST. A level's number is its
	// DEPTH — which is what the fold builds (a fork spends no level, so two branches stand at the
	// same depth however many of them there are) and what every reader asks by: the composer names a
	// column's title by looking up `LevelAt(output, m_level + 1)` IN ITS OWN OUTPUT.
	//
	// 🛑 Counted straight through all the nodes, the second branch is off by however many levels the
	// first one had: its first grouping asked for level 2 and got the second one's field, and its
	// last asked for a level that is not there (Max, live, 2026-08-27, on a report whose second table
	// printed `Posted` twice and lost `Ref`: the first part overwrites the second).
	size_t commonLevels = 0;
	// ⭐⭐ WHERE THE TEXT SAYS "STARTS A BRANCH", THE FOLD NEEDS "BELONGS TO ONE" — and this is where
	// the one becomes the other. A query is written forwards, so `SPLIT` marks the level that opens
	// a branch; a fold asks each level which ladder it is on. One object per branch, shared by its
	// levels, so belonging is IDENTITY and no index has to be kept in step with the list.
	// ⭐⭐ EVERY NODE'S LEVELS, IN ORDER — the hidden node first (`m_totalsBy`, which is what a report
	// without SPLIT has), then each visible one. Flattened into ONE list here because that is what a
	// fold reads: each level says which node it belongs to, and levels of one node stand together.
	std::vector<std::pair<const ibQueryTotalDim*, std::shared_ptr<ibTotalBranch>>> ordered;
	for (const ibQueryTotalDim& d : ast.m_totalsBy)
		ordered.emplace_back(&d, nullptr);   // null = the hidden node
	for (const ibQueryTotalSplit& split : ast.m_totalsSplits) {
		if (split.m_levels.empty())
			continue;   // added, nothing hung on it yet — it says nothing and folds nothing
		auto branch = std::make_shared<ibTotalBranch>();
		branch->m_name = split.m_name;
		for (const ibQueryTotalDim& d : split.m_levels)
			ordered.emplace_back(&d, branch);
	}

	std::shared_ptr<ibTotalBranch> branch;   // the node whose levels are being lowered
	for (const auto& entry : ordered) {
		const ibQueryTotalDim& d = *entry.first;
		if (entry.second != branch) {
			// ⭐ THE LADDER THAT ENDS HERE TAKES ITS OWN RECORDS FIRST — while it is still the last one
			// declared, because the fold cuts the level list into ladders by neighbourhood.
			//
			// ⚠ THE HIDDEN NODE IS EXEMPT, and that is the whole of the rule: records close a ladder
			// that ENDS, and the hidden one does not end where a SPLIT begins — it continues, as every
			// visible node. Given records there they would hang beside the nodes, under no heading a
			// reader asked for.
			if (withDetails && branch != nullptr)
				b.TotalsDetails(layout.m_detailsAxis, branch);
			// THE COMMON LADDER ENDED HERE — its length is what every branch starts from (see above).
			if (branch == nullptr)
				commonLevels = levelIndex;
			branch     = entry.second;
			levelIndex = commonLevels;
		}

		// ONE LEVEL, ONE OR MORE FIELDS — grouped by the TUPLE of them. Each field resolves exactly as
		// a lone dimension always did (plain column or dot-walk); what changed is that they are
		// collected into one level instead of each becoming a level of its own.
		ibTotalLevel level;
		level.m_branch = branch;

		// ⭐⭐ THE LEVEL'S ADDRESS, REGISTERED UNDER ITS NAME — so `TOTALS SUM(x) OVER Item` can be
		// resolved below, where the aggregates are built. An ADDRESS (branch + depth) rather than the
		// fields themselves, deliberately: the fields are a PROJECTION of it and can be derived at any
		// moment, while the address cannot be recovered from a list of fields. That is what keeps the
		// push-down road open — the same address spells `PARTITION BY <the prefix's fields>`, which
		// every one of our engines runs (windows are on in Firebird, PostgreSQL and SQLite alike,
		// unlike ROLLUP).
		//
		// Registered under BOTH spellings — see where it happens, below, once this level's columns are
		// resolved: the address and the prefix are written together or not at all.

		// …AND WHICH WAY IT READS. `rowLevels` is the caller's own layout — a cross-table's row axis
		// — and everything past it stands across the page. Stamped ON the level, so the fold and
		// anything else downstream ask the level rather than re-deriving a seam from a count that
		// travelled separately (see ibTotalsAxis).
		// ⚠ ASKED OF THE LAYOUT, NOT OF A COUNT. `rowLevels == 0` is a legitimate table — one whose
		// rows axis is empty, so every level reads across — and it is also every ordinary report.
		// `m_hasColumns` is what tells them apart; deriving it from the count folded the first case
		// as the second and produced a table with no columns and no records at all.
		if (layout.m_hasColumns && levelIndex >= layout.m_rowLevels) {
			level.m_axis = ibTotalsAxis::Columns;

			// ⚠ AND A COLUMN AXIS DOES NOT UNFOLD A HIERARCHY. A hierarchy nests values INSIDE one
			// level — folders standing over items — and a table's columns are a flat run of keys,
			// one block of cells each: there is nowhere for a folder to nest ACROSS the page. Said
			// here, where the shape is decided, rather than folded into something plausible and
			// printed as a table whose columns do not line up.
			for (const ibQueryTotalField& field : d.m_fields)
				if (field.m_unfold != ibQueryDimUnfold::Elements)
					ThrowQueryException(0, 0,
						_("a level that reads ACROSS the page cannot unfold a hierarchy: a table's columns are a flat run of keys"));
		}
		++levelIndex;

		// A HIERARCHY UNFOLD walks one parent chain, and a key made of several fields has no single
		// chain to walk. Refused HERE, where the query says it, rather than folded into something
		// plausible downstream — the reading it would silently become (plain grouping) is not what
		// the word asks for.
		if (d.m_fields.size() > 1)
			for (const ibQueryTotalField& field : d.m_fields)
				if (field.m_unfold != ibQueryDimUnfold::Elements)
					ThrowQueryException(0, 0, _("a TOTALS level of several fields cannot unfold one of them through a hierarchy: give the hierarchy a level of its own"));

		// …AND NEITHER CAN IT BE READ BY PERIODS. A period is a SCALE, and the padding that makes the
		// word worth having fills the gaps ALONG it; a key made of several fields has no scale, and
		// "every month of every warehouse" is a different report — one the author writes as two
		// levels. Refused where it is written rather than quietly dropping the word later.
		if (d.m_fields.size() > 1)
			for (const ibQueryTotalField& field : d.m_fields)
				if (field.m_periods)
					ThrowQueryException(0, 0, _("a TOTALS level of several fields cannot be read BY PERIODS: give the period a level of its own"));

		for (const ibQueryTotalField& dimField : d.m_fields) {
			// The word that was WRITTEN — kept for the level's name — and the expression it stands
			// for, which is the SELECTed one when the word is an output field's alias.
			const ibString                 dimWritten = (dimField.m_expr && dimField.m_expr->m_kind == ibQueryAstExprKind::Column
			                                            && dimField.m_expr->m_path.size() == 1)
			                                            ? dimField.m_expr->m_path.back() : ibString();
			// ⭐ A LEVEL MAY GROUP BY A FIELD NOBODY SELECTED, and that is not a loophole — it is what
			// levels are for. The skeleton is INVISIBLE: an unselected dimension adds DEPTH and no
			// column, so the tree gains a tier that shows the first column again and looks, to a
			// reader, like the same row repeated (Max, 2026-08-22, on a three-level TOTALS whose
			// SELECT named only the first of the three fields: "physically I am not selecting all of
			// it, and it still shapes the totals").
			//
			// I had a refusal here for a while. It was wrong: the selection says what is READ BACK,
			// the levels say how it is CUT, and a cut may follow a line the reader never sees.
			const ibQueryAstExprPtr        dimExpr    = throughAlias(dimField.m_expr);
			const bool                     viaAlias   = dimExpr != dimField.m_expr;
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> pathCols = ResolvePath(sources, *dimExpr);   // plain col OR dot-walk path
			std::shared_ptr<const ibBackendQueryColumn> leaf = pathCols.back();
			const ibDimensionKind dim =
				dimField.m_unfold == ibQueryDimUnfold::Hierarchy       ? ibDimensionKind::Hierarchy
				: dimField.m_unfold == ibQueryDimUnfold::HierarchyOnly ? ibDimensionKind::HierarchyOnly
				                                                       : ibDimensionKind::Elements;
	
			// THE LEVEL'S NAME. Its own when it was given one — that is what makes two levels over the
			// same column (Date by month, Date by day) two readable columns instead of one name answered
			// by whichever came last. With several fields the given name belongs to the HEAD; the rest
			// answer to their own column names, since one name cannot stand for a tuple.
			// …and when the level was written as an OUTPUT FIELD'S name, that name wins over the
			// leaf's: `SELECT Posted AS Done … BY Done` reads back as `Done`, which is the word the
			// query used — the leaf is called something else and nobody asked for it.
			const bool headField = (&dimField == &d.m_fields.front());
			ibQueryOutputColumn oc; oc.m_name = (headField && !d.m_alias.IsEmpty()) ? d.m_alias
			                           : (viaAlias && !dimWritten.IsEmpty()) ? dimWritten
			                                                                 : leaf->GetName();
			oc.m_role = ibQueryLowering::ibColumnRole::Dimension;   // a TOTALS BY level
			oc.m_available = ibIsWalkAvailable(pathCols);           // every hop of its path answers for it
			// WHICH level it belongs to — several fields of one level all carry the same number, so
			// a printer can put them side by side instead of counting columns as if they were levels.
			// 🛑 IT USED TO BE POINTER ARITHMETIC — `&d - &ast.m_totalsBy.front()`. That held only while
			// every level lived in that one vector: with `SPLIT` the levels are walked from a list
			// built out of the common ladder AND the nodes, so subtracting inside a different vector
			// is meaningless, and an empty common ladder (a report whose groupings all sit on nodes)
			// asserts outright — `front() called on empty vector`, live 2026-08-27.
			//
			// The counter this loop already keeps says the same thing without asking where the level
			// is stored, which is the point: a level's NUMBER is its position in the walk.
			//
			// ⚠ MINUS ONE, because `levelIndex` has already been advanced past this level by the axis
			// decision above — the number wanted here is the one this level was given, not the one
			// the next will get.
			oc.m_level = static_cast<int>(levelIndex) - 1;
			// ⭐ PERIODS(<unit>[, <from>, <to>]) — read HERE, because this tier owns the vocabulary
			// (ibReadPeriodUnit, the same one a register's Turnovers argument is read by) and the
			// bounds are ordinary expressions that have to be evaluated to values before the fold
			// can pad anything with them. A hierarchy unfold and a period are two different readings
			// of one field, so asking for both is refused where it is written.
			std::shared_ptr<ibTotalPeriods> periods;
			if (dimField.m_periods) {
				if (dim != ibDimensionKind::Elements)
					ThrowQueryException(0, 0, _("a TOTALS level field cannot be read both through a hierarchy and by periods"));
				periods = std::make_shared<ibTotalPeriods>();
				if (!ibReadPeriodUnit(dimField.m_periods->m_unit, periods->m_unit))
					ThrowQueryException(0, 0,
						_("'%s' is not a period unit: Second, Minute, Hour, Day, Week, TenDays, Month, Quarter, HalfYear, Year"),
						dimField.m_periods->m_unit);
				// A bound left out stays EMPTY, and empty is its own answer: pad between the first
				// and the last period the data holds. Written, it is an ordinary expression —
				// a literal or a parameter — read by the same evaluator every other bound uses.
				if (dimField.m_periods->m_from) periods->m_from = EvalValue(*dimField.m_periods->m_from, params);
				if (dimField.m_periods->m_to)   periods->m_to   = EvalValue(*dimField.m_periods->m_to,   params);
			}

			if (pathCols.size() == 1) {
				level.m_fields.push_back(ibTotalField{ leaf, dim, {}, periods });   // plain dimension — group by the column's own metaId
				oc.m_col = leaf;
			}
			else {
				// DOT-WALK dimension — over the ONE source the statement is read as (WithSelectOneLevelDown):
				//  - a SCALAR leaf (Parent.Code): SQL ROLLUP via a synthetic scalar projection (TotalByDotWalk) —
				//    the DBMS folds, efficient. The synthetic's DISTINCT id avoids a self-reference metaId clash
				//    with the main table's same-named field.
				// ⭐ A REFERENCE LEAF TAKES THE SAME ROAD AS A SCALAR ONE: the path is
				// joined once and the leaf projected under the dimension's own alias — as a SPREAD, since a
				// reference is not one field — and the fold groups by a synthetic column with an id of its
				// own. Without that id the level was indistinguishable from the row's own attribute (a
				// self-reference walks back to the SAME metaId), so two levels folded as one and the value
				// came back empty (2026-08-20: three groupings produced one blank row).
				ibBackendColumnRawDB::RawType rt;
				const bool scalarLeaf = ScalarRawType(leaf, rt);
				if (!scalarLeaf) {
					const ibString alias = ibString::Format(ibT("dim%u"), static_cast<unsigned>(nextSynthId));
					// Every hop of the walk answers for the dimension — one the options take away, and it goes.
					oc.m_col = std::make_shared<ibSyntheticOutputColumn>(alias, leaf->GetTypeDesc(), nextSynthId++,
						leaf->GetMetaData(), ibIsWalkAvailable(pathCols));
					level.m_fields.push_back(b.DeclareDimDotWalk(pathCols, oc.m_col, alias, dim));
				}
				else {
					const ibString alias = ibString::Format(ibT("dim%u"), static_cast<unsigned>(nextSynthId));
					oc.m_col = std::make_shared<ibSyntheticScalarColumn>(alias, nextSynthId++, rt);
					// provider joins path, projects leaf scalar AS alias
					level.m_fields.push_back(b.DeclareDimDotWalk(pathCols, oc.m_col, alias, dim));
				}
			}
			// This level's key joins the detail read's sort — by its PATH when it was reached through
			// one, so the sort goes down the same join the projection did.
			// …AND WHAT IT FIXES BESIDE IT, carried into its heading (CarriedBy). A folder or a period stands for many
			// values and fixes none of what a walk from one reaches.
			if (pathCols.size() == 1 && dim == ibDimensionKind::Elements && periods == nullptr)
				for (const std::shared_ptr<const ibBackendQueryColumn>& carried : CarriedBy(ast, sources, *dimExpr))
					if (std::find(level.m_carried.begin(), level.m_carried.end(), carried) == level.m_carried.end())
						level.m_carried.push_back(carried);
			if (pathCols.size() > 1)
				levelOrder.push_back(LevelSort{ pathCols, nullptr, ibString() });
			else if (oc.m_byAlias && !oc.m_name.IsEmpty())
				levelOrder.push_back(LevelSort{ {}, nullptr, oc.m_name });   // read by alias — sort by the NAME
			else if (oc.m_col != nullptr)
				levelOrder.push_back(LevelSort{ {}, oc.m_col, ibString() });
			outSchema.push_back(oc);
		}

		// (A field of the level itself is its key, not something it carries.)
		level.m_carried.erase(std::remove_if(level.m_carried.begin(), level.m_carried.end(),
			[&level](const std::shared_ptr<const ibBackendQueryColumn>& carried) {
				return std::any_of(level.m_fields.begin(), level.m_fields.end(),
					[&carried](const ibTotalField& field) { return field.m_col == carried; });
			}), level.m_carried.end());

		// ⭐ WHICH SLOTS THE LEVELS HAVE CLAIMED. The fold writes a level's KEY into the slot of the
		// column it groups by, so that slot is answered for before any aggregate runs — see where
		// this set is used, a few lines down, together with the columns already aggregated.
		for (const ibTotalField& field : level.m_fields)
			if (field.m_col != nullptr)
				levelCols.insert(field.m_col);

		// ⭐⭐ THE LEVEL CAN NOW BE ADDRESSED, under BOTH spellings: the bare name, and qualified
		// by the branch, so a level stays addressable when two branches carry one of the same name.
		{
			ibString levelName = d.m_alias;
			if (levelName.IsEmpty() && d.Head() != nullptr && d.Head()->m_expr != nullptr
			    && !d.Head()->m_expr->m_path.empty())
				levelName = d.Head()->m_expr->m_path.back();
			if (!levelName.IsEmpty()) {
				const int depth = static_cast<int>(levelIndex);   // already advanced past this level
				bool taken = false;
				for (const ibScopeAddress& had : scopeByName)
					if (had.m_name.IsSameAs(levelName, false)) { taken = true; break; }
				if (!taken)                                       // first wins; a duplicate needs qualifying
					scopeByName.push_back(ibScopeAddress{ levelName, branch, depth });
				if (branch != nullptr && !branch->m_name.IsEmpty())
					scopeByName.push_back(ibScopeAddress{ branch->m_name + ibT(".") + levelName, branch, depth });
			}
		}

		b.TotalByLevel(std::move(level));   // the level goes in WHOLE, after all its fields resolved
	}

	// …AND THE ROWS UNDER THEM, when the reader asked for them: one more level, with no fields. The
	// fold reads that as "no group here — the rows themselves" and hangs a detail node per row under
	// the deepest heading. Nothing else in this function changes: the same read, the same schema,
	// one extra level in the config.
	// …AND THE LAST LADDER, which the loop above could not see the end of. Without branches `branch`
	// is null and this is the single call it has always been — the records of the one ladder there is.
	if (withDetails)
		b.TotalsDetails(layout.m_detailsAxis, branch);

	// (`selectByName` — the output-name map the aggregates read below — is built ABOVE, before the
	// dimensions, because both clauses name the RESULT'S fields: SELECT Price … TOTALS SUM(Price),
	// SELECT 1 AS test … TOTALS SUM(test). A real column aggregates by its metaId; a COMPUTED /
	// constant field is projected by the door and aggregated through a SYNTHETIC measure column
	// (below) — both readable by the metaId-keyed totals fold.)

	// The TOTALS aggregate set is COMMON across all dimension levels (each level rolls them IN-PLACE, so
	// the aggregate reads back off its own column — GetValue(col), same as a dimension).
	b.Totals();
	std::map<ibString, std::shared_ptr<const ibBackendQueryColumn>> measureCol;   // computed alias -> its synthetic measure (projected once)

	// ⭐⭐ A NAME STANDS FOR ONE COLUMN. A resource is named after its ARGUMENT — `SUM(Amount)` reads
	// back as `Amount` — so a report that GROUPS BY Amount and also sums it produced two columns
	// both answering to "Amount": two identical captions on the sheet, and `res["Amount"]` returning
	// whichever came first (seen live, 2026-08-22).
	//
	// The later one is qualified by its FUNCTION (`SUMAmount`), which is the name a person would
	// have written themselves, and a counter settles the rest. The FIRST claimant keeps the plain
	// name, so nothing that reads a report by its resource's name changes.
	// ⚠ A SELECTED FIELD AND A TOTAL OVER IT ARE ONE COLUMN, not two — deliberately. `SELECT Posted,
	// Number … TOTALS COUNT(Number)` gives `Number` ONE slot: the fold writes the figure into it at
	// every heading, and the detail row underneath holds the row's own value (Max, 2026-08-22: "they
	// have the same name — the aggregate field writes its node's result, right down to the detail
	// record"). That is what makes a total READ like the field it totals. So the SELECT names are NOT
	// counted as taken here; only what is already in outSchema is, which is the DIMENSIONS — and a
	// level and a measure over the same column genuinely are two different figures.
	auto uniqueOutputName = [&outSchema](const ibString& wanted, const ibString& funcName) {
		auto taken = [&outSchema](const ibString& name) {
			for (const ibQueryOutputColumn& used : outSchema)
				if (used.m_name.IsSameAs(name, false))
					return true;
			return false;
		};
		if (!taken(wanted))
			return wanted;
		// ⭐ THE QUALIFIER IS A WORD, NOT A KEYWORD. `ibQueryKeywordText` shouts — `COUNT` — because
		// that is how the LANGUAGE spells it, and gluing it on produced `COUNTDate`, which is what a
		// person then reads in the report header and writes in `res["COUNTDate"]` (Max, 2026-08-25:
		// "the name is stupid"). An output name is read by people, so the qualifier is written the
		// way a name is written: `CountDate`, `SumAmount`.
		const ibString qualified =
			funcName.Left(1).Upper() + funcName.Mid(1).Lower() + wanted;
		if (!taken(qualified))
			return qualified;
		for (int seq = 2; ; ++seq) {
			const ibString candidate = qualified + ibString::Format(ibT("%d"), seq);
			if (!taken(candidate))
				return candidate;
		}
	};

	// WHICH COLUMNS ARE ALREADY BEING AGGREGATED in this clause. The fold rolls an aggregate INTO
	// its own column, so a second aggregate over the SAME column would write into the slot the first
	// one wrote — `TOTALS SUM(Amount), COUNT(Amount)` printed one figure twice. A repeat is
	// projected a second time under a synthetic alias, which gives it a column, and therefore a
	// slot, of its own.
	std::set<std::shared_ptr<const ibBackendQueryColumn>> aggregatedCols;

	// ⭐ THE BALANCES — figures over a field that is an opening or a closing. Their period and KEYS are worked out
	// once every figure is known, below the loop: a key is what the rows carry BESIDES figures.
	struct PendingBalance { ibString m_alias; ibBalanceRole m_edge; };
	std::vector<PendingBalance>           balances;
	std::set<std::shared_ptr<const ibBackendQueryColumn>> figureCols;   // what the figures fold — never part of a key

	// ⭐⭐ …AND A COLUMN THE REPORT GROUPS BY IS SPOKEN FOR TOO — by the LEVEL, which wrote its key
	// into that slot before any aggregate ran. Same collision, same cure, and it is the same set
	// because it is the same question: "is this column's slot already somebody's answer?"
	//
	// 🛑 IT COST A WHOLE CROSS-TABLE TO FIND. `TOTALS COUNT(Number) BY Number` folded correctly and
	// then the count landed on top of every key, so all the column headings came back as "1" and the
	// table collapsed to one column (Max, 2026-08-25, in one word: nonsense). The key is the older answer — it says
	// what the group IS — so the aggregate is the one that moves, exactly as the second aggregate
	// over one column already moves.
	aggregatedCols.insert(levelCols.begin(), levelCols.end());

	// ⭐ ONE CALL, DECLARED — under `outName`, with everything a figure is: the column it folds, a second fold over one
	// column moved to a column of its own, a balance, the area its resource names. What comes back is the column the
	// report reads it by; publishing it is the caller's, because a call inside a figure made of figures is not
	// published — only the figure is (lowerDerived).
	// …and the level it is computed over: the call's own, else the figure's.
	const auto lowerCall = [&](const ibQueryAstExprPtr& agg, const ibString& scope,
	                           const ibString& outName) -> ibQueryOutputColumn {
		// A FIGURE FOLDS ROWS INTO A LEVEL, a window answers on every row: folded with its OVER dropped, it would be a
		// plain total under the name of a running one.
		if (agg->m_over || ibIsRankingKeyword(agg->m_func))
			ThrowQueryException(agg->m_line, agg->m_col,
				_("\"%s\" is computed over the rows and cannot be a TOTALS figure: write it in the SELECT list, or name the level a figure is computed over - SUM(Amount) OVER Level"),
				ibRenderQueryExpr(*agg));

		std::shared_ptr<const ibBackendQueryColumn> col;       // the column the fold aggregates by metaId
		ibTypeDescription                           argType;   // the type of what it folds — see TypeOfFold; empty = unknown
		ibBalanceRole                               argRole = ibBalanceRole::None;   // …and what that is in a balance
		if (!agg->m_star) {
			// A bare identifier may name a SELECTed field (alias) before a metadata attribute.
			const bool bareName = agg->m_arg->m_kind == ibQueryAstExprKind::Column && agg->m_arg->m_path.size() == 1;
			auto pit = bareName ? selectByName.find(agg->m_arg->m_path.back()) : selectByName.end();

			if (pit != selectByName.end() && pit->second->m_expr->m_kind != ibQueryAstExprKind::Column) {
				// COMPUTED / constant SELECT field — project the expression once, aggregate it through a
				// synthetic measure column that reads the projected field (unique id for the metaId fold).
				const ibString alias = pit->first;
				auto mit = measureCol.find(alias);
				if (mit != measureCol.end())
					col = mit->second;   // already projected for an earlier aggregate over the same field
				else {
					b.SelectExpr(BuildColumnExprFromAst(sources, *pit->second->m_expr, params), alias);
					col = ProjectionHandle(alias, nextSynthId++);   // RawType::Number measure
					measureCol[alias] = col;
				}
			}
			else if (pit != selectByName.end()) {
				col = ResolvePath(sources, *pit->second->m_expr).back();   // a SELECTed real column, named by alias
			}
			// ⭐ AN EXPRESSION WRITTEN IN PLACE — `SUM(CASE WHEN Balance > 0 THEN Balance ELSE 0 END)` — takes
			// the road a computed SELECT field takes just above: projected once under a synthetic name,
			// folded through a column of its own. It was handed to the column resolver, which has no
			// name to resolve in a CASE and refused with "'' walks through a reference" about the
			// composer's own text (a receivables report folding only what is owed, 2026-09-11).
			else if (IsComputedExprAst(*agg->m_arg)) {
				const ibString alias = ibString::Format(ibT("expr%u"), static_cast<unsigned>(nextSynthId));
				b.SelectExpr(BuildColumnExprFromAst(sources, *agg->m_arg, params), alias);
				col = ProjectionHandle(alias, nextSynthId++);   // RawType::Number measure
			}
			// A selected field spelled its SOURCE way (`Catalog1.Parent`) — resolved against the
			// sources. That it IS selected was settled above, before anything was built.
			else col = ResolveColumnSingle(sources, *agg->m_arg);
			// Taken before a repeat is moved to a column of its own below: that one is synthetic and says nothing.
			if (col != nullptr) {
				argType = col->GetTypeDesc();
				argRole = col->GetBalanceRole();   // …and what the field is in a balance, for the same reason
			}
			// …or what the query says it is, when the SELECT it names says so itself (`V.Open ROLE OPENING AS Open`
			// over a table that says nothing): the query's word over its source's.
			if (pit != selectByName.end() && pit->second->m_roleSaid)
				argRole = pit->second->m_role;

			// ⭐ A SECOND AGGREGATE OVER THE SAME COLUMN NEEDS A COLUMN OF ITS OWN. The fold rolls
			// each one IN PLACE — into the slot keyed by its input column — so `SUM(Amount)` and
			// `COUNT(Amount)` both wrote into Amount's slot and the report printed one figure under
			// two headings, the second having quietly overwritten the first.
			//
			// The repeat is PROJECTED AGAIN under a synthetic alias, through the same road a computed
			// resource already takes: a projection of its own gives it a column of its own, and a
			// column of its own is a slot of its own. The first claimant is untouched.
			// ⚠ AND ONLY A SCALAR CAN TAKE THIS ROAD. The second projection is ONE column, so a
			// reference — which is a spread of several fields — cannot be re-projected this way; such
			// an aggregate keeps rolling in place, exactly as it did before there was a second road
			// at all. (Better a shared slot than a column the reader cannot read.)
			// (A figure over one level has a slot of its own already — AggNeedsOwnSlot — and claims no column.)
			ibBackendColumnRawDB::RawType aggRaw = ibBackendColumnRawDB::RawType::Number;
			if (col != nullptr && scope.IsEmpty() && ScalarRawType(col, aggRaw) && !aggregatedCols.insert(col).second) {
				const ibString alias = ibString::Format(ibT("agg%u"),
					static_cast<unsigned>(nextSynthId));
				b.SelectExpr(BuildColumnExprFromAst(sources, *agg->m_arg, params), alias);
				// ⭐ CARRYING THE INPUT'S TYPE. The synthetic column defaults to Number, and a default
				// is not a reading: `COUNT(Date)` projected `fld1025_D` and then read it as a number,
				// which the driver answers with "Invalid field type" — the whole report, for a column
				// nobody looked at (Max, 2026-08-25, on `TOTALS COUNT(Number), COUNT(Date) BY (Ref, Date)`).
				col = ProjectionHandle(alias, nextSynthId++, aggRaw);
			}
		}
		b.Aggregate(AggFn(agg->m_func), col, outName, agg->m_distinctArg);   // in-place — rolls into its own column (named for read-back)
		if (col != nullptr)
			figureCols.insert(col);

		// ⭐⭐ …AND A BALANCE, when the field IS one — an opening or a closing, by its source's role or the query's
		// own `ROLE`. A plain SUM over it is then taken at each key's first or last period instead of added up;
		// the period and the keys are the fields the totals read whose roles say so, found once every figure is
		// known (below the loop). An OVER or a DISTINCT asks another question, and is left to ask it.
		if ((argRole == ibBalanceRole::Opening || argRole == ibBalanceRole::Closing)
		    && agg->m_func == ibQueryKeyword::Sum && !agg->m_distinctArg && scope.IsEmpty())
			balances.push_back({ outName, argRole });

		// ⭐⭐ …AND OVER WHAT, when the author said so. The name is resolved against the levels that
		// were just lowered, so it can only mean a grouping this very query declares.
		//
		// 🛑 AN UNKNOWN NAME IS REFUSED, LOUDLY. Folding by the ladder instead would answer a
		// different question in silence — a share against the wrong denominator reconciles to
		// nothing and reads as bad data, not as a missing feature. (The same reasoning as the
		// window refusal a few lines up.)
		if (!scope.IsEmpty()) {
			// ⭐ ONE NAME OR SEVERAL — the constructor ticks groupings, and several ticks are ONE area.
			// The DEEPEST of them decides where the figure stands (a node of that level carries it).
			const ibScopeAddress* found = nullptr;
			ibStringTokenizer names(scope, ibT(","));
			while (names.HasMoreTokens()) {
				ibString one = names.GetNextToken();
				one.Trim(true).Trim(false);
				if (one.IsEmpty())
					continue;
				const ibScopeAddress* at = nullptr;
				for (const ibScopeAddress& address : scopeByName)
					if (address.m_name.IsSameAs(one, false)) { at = &address; break; }
				if (at == nullptr)
					ThrowQueryException(0, 0,
						_("OVER \"%s\": this TOTALS declares no such grouping: name a level of its own BY, qualifying it with the branch (Branch.Level) where two branches carry one name"),
						one);
				if (found == nullptr || at->m_depth > found->m_depth)
					found = at;                     // the deepest ticked level is where the figure lives
			}
			if (found == nullptr)
				ThrowQueryException(0, 0, _("OVER: no grouping was named"));
			b.AggregateOver(outName, found->m_branch, found->m_depth);
			// ⭐ …FOLDED AS ANY OTHER FIGURE, by the server or here: what its level's rows come to IS the figure, and the finished tree
			// keeps it there and hands it down (ApplyScopedAggregates). It was a window beside every row, and the rows came here for it.
			col = nullptr;   // into a slot of its own (AggNeedsOwnSlot), so it is read by NAME, as COUNT(*) is
		}

		ibQueryOutputColumn oc; oc.m_name = outName;
		oc.m_role = ibQueryLowering::ibColumnRole::Measure;   // a TOTALS aggregate — the report's resource
		oc.m_available = IsExprAvailable(sources, agg);       // …available while what it folds is
		// ⭐ ITS OWN TYPE, not its column's: m_col is what it FOLDS, and a count of amounts is not an amount.
		oc.m_type = TypeOfFold(agg->m_func, argType);
		if (col != nullptr) oc.m_col = col;                   // real OR synthetic column — keyed by metaId
		else { oc.m_alias = outName; oc.m_byAlias = true; }   // COUNT(*), or a figure over one level — read by name
		return oc;
	};

	// ⭐⭐ A FIGURE MADE OF FIGURES — `SUM(Accrued) - SUM(Deducted) AS ToPay`. Each call is declared by the road above
	// under a name nobody reads but the expression, and is not published; the expression reads them by those names
	// and is worked out at every heading once the tree is folded (ApplyDerivedAggregates).
	//
	// ⭐ IT ANSWERS TO A FIELD BY ITS NAME, and that is the only name it has: two calls over two fields name nothing
	// between them, so the author says which column of the result this is. A SELECTED field of that name IS the
	// column — the headings carry the figure, a detail row the field's own value: one column, as `SUM(Number)` and
	// `Number` are one (Max, 2026-10-30: "in the groupings themselves, it is needed").
	const auto lowerDerived = [&](const ibQueryTotalAggregate& resource) -> ibQueryOutputColumn {
		const ibQueryAstExprPtr& figure = resource.m_expr;
		if (resource.m_alias.IsEmpty())
			ThrowQueryException(figure->m_line, figure->m_col,
				_("TOTALS computes \"%s\" from other figures: name the field it answers to (AS Name)"),
				ibRenderQueryExpr(*figure));
		// A field outside every call has no one value on a heading — the rule GROUP BY states for a selection.
		std::vector<ibQueryAstExprPtr> folded, free;
		ibQueryCollectFoldedAndFree(figure, false, folded, free);
		if (!free.empty())
			ThrowQueryException(free.front()->m_line, free.front()->m_col,
				_("TOTALS figure \"%s\" reads \"%s\" outside an aggregate: a heading holds no single value of it"),
				resource.m_alias, ibRenderQueryExpr(*free.front()));

		// THE FIELD IT ANSWERS TO, claimed BEFORE its calls: a call over that same field is then a second fold over
		// one column and moves to a column of its own, so the figure never overwrites what it is computed from.
		// Claimed already (an earlier figure rolls into it) or not a plain column — a slot of its own, read by name.
		std::shared_ptr<const ibBackendQueryColumn> field;
		const auto pit = selectByName.find(resource.m_alias);
		if (pit != selectByName.end() && pit->second->m_expr->m_kind == ibQueryAstExprKind::Column) {
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> path = ResolvePath(sources, *pit->second->m_expr);
			if (!path.empty() && path.back() != nullptr && aggregatedCols.insert(path.back()).second)
				field = path.back();
		}

		// EACH CALL, on the road a single figure takes — the figure's area is each call's. What is inside a call is
		// its argument, not another figure.
		std::map<const ibQueryAstExpr*, ibString> declared;
		const std::function<void(const ibQueryAstExprPtr&)> declare = [&](const ibQueryAstExprPtr& e) {
			if (!e)
				return;
			if (e->m_kind != ibQueryAstExprKind::Func || !ibIsAggregateKeyword(e->m_func) || e->m_over) {
				ibQueryForEachChild(*e, declare);
				return;
			}
			const ibString name = ibString::Format(ibT("fig%u"), static_cast<unsigned>(nextSynthId++));
			lowerCall(e, e->m_scope.IsEmpty() ? resource.m_scope : e->m_scope, name);
			declared[e.get()] = name;
		};
		declare(figure);

		const ibAggregateSink sink{ nullptr, nullptr, &declared };
		ibQueryColumnExprPtr expr;
		{
			const ibAggregateSinkScope armed(&sink);
			expr = BuildColumnExprFromAst(sources, *figure, params);
		}
		b.AggregateDerived(field, resource.m_alias, std::move(expr));
		// …and the rows carry the field, so a detail row has its own value to show: the selection's loop below finds
		// the name taken and projects nothing.
		if (field != nullptr)
			b.Select(field, resource.m_alias);

		ibQueryOutputColumn oc; oc.m_name = resource.m_alias;
		oc.m_role = ibQueryLowering::ibColumnRole::Measure;   // a TOTALS figure — the report's resource
		oc.m_available = IsExprAvailable(sources, figure);    // …available while everything it folds is
		// What the expression answers with, where that is certain (TypeOfExpr). A name it reads that resolves nowhere
		// claims nothing — empty is the honest "unknown".
		try { oc.m_type = TypeOfExpr(sources, *figure, params); }
		catch (const ibCoreException&) {}
		if (field != nullptr) oc.m_col = field;                         // the field's own column — keyed by metaId
		else { oc.m_alias = resource.m_alias; oc.m_byAlias = true; }   // a slot of its own — read by name
		return oc;
	};

	for (const ibQueryTotalAggregate& resource : ast.m_totalsAggregates) {
		const ibQueryAstExprPtr& agg = resource.m_expr;
		if (!agg || (agg->m_kind != ibQueryAstExprKind::Func && !ibQueryMentionsAggregate(agg)))
			ThrowQueryException(0, 0, _("TOTALS expects aggregate functions (SUM/COUNT/MIN/MAX/AVG)"));

		// ⭐⭐ A NAME THE AUTHOR WROTE IS NOT A CANDIDATE — IT IS THE ANSWER. The qualifier below
		// exists to settle a name the ENGINE derived; applying it to `AS Qty` would rename the very
		// thing the author named, and `res["Qty"]` would then find nothing (the report reads the
		// figure back by the name it was given).
		//
		// So a collision with an alias is REFUSED, out loud, instead of being papered over: two
		// columns answering to one name is a query that cannot be read back, and the author is the
		// only one who can decide which name to change.
		if (!resource.m_alias.IsEmpty())
			for (const ibQueryOutputColumn& used : outSchema)
				if (used.m_name.IsSameAs(resource.m_alias, false))
					ThrowQueryException(agg->m_line, agg->m_col,
						_("TOTALS names the resource \"%s\", and a grouping level or another resource already answers to that name: give one of them another alias"),
						resource.m_alias);

		if (agg->m_kind != ibQueryAstExprKind::Func) {
			outSchema.push_back(lowerDerived(resource));
			continue;
		}

		// Output name read back via res[name]: COUNT(*) -> the function name; a field -> its identifier.
		// Qualified when that name is already spoken for — see uniqueOutputName.
		const ibString wantedName = agg->m_star
			? ibQueryKeywordText(agg->m_func)
			: (agg->m_arg && !agg->m_arg->m_path.empty() ? agg->m_arg->m_path.back() : ibQueryKeywordText(agg->m_func));
		const ibString outName = !resource.m_alias.IsEmpty() ? resource.m_alias
			: uniqueOutputName(wantedName, ibQueryKeywordText(agg->m_func));
		outSchema.push_back(lowerCall(agg, resource.m_scope, outName));
	}

	// ⭐⭐ AND THE SELECTed FIELDS — ALWAYS, whether or not the rows were asked for.
	//
	// A column is DECLARED by the query and FILLED by the row that has one: a heading holds no single
	// value for a field the group does not fold by, so it reads empty there, and a detail row unfolds
	// it (Max, 2026-08-22: "the column is there; if the group has no value for it, it comes back
	// empty, and the detail records unfold it").
	//
	// It used to be added only under `withDetails`, and that made the RESULT'S SCHEMA depend on the
	// traversal — so a script walking `SELECT Posted … TOTALS COUNT(Number) BY Posted` could not name
	// a SELECTed field at all: `selection["…"]` has nothing to look up, and "how do I read the value
	// then" has no answer. A schema that appears and disappears is not a schema.
	//
	// Costs nothing extra to READ: the query already projects these fields — the door was told to
	// select them — only the schema omitted them.
	//
	// ⚠ On a SERVER-side fold there are no detail rows at all, so these columns stay empty at every
	// level. That is honest — empty because no row carries them, not because the column vanished —
	// and it is one more argument for the phantom level, which brings the rows back there too.
	{
		int projectionIndex = 0;
		for (const ibQueryProjection& p : ast.m_projections) {
			if (p.m_star || !p.m_expr)
				continue;
			const ibString name = OutputNameFor(ast, p, projectionIndex++);

			// Already in the schema — a dimension or a resource of that name prints it, and a
			// second column under one name would be the same field twice.
			bool already = false;
			for (const ibQueryOutputColumn& taken : outSchema)
				if (taken.m_name.IsSameAs(name, false)) { already = true; break; }
			if (already)
				continue;

			ibQueryOutputColumn oc;
			oc.m_name = name;
			oc.m_role = ibQueryLowering::ibColumnRole::Detail;
			oc.m_available = IsExprAvailable(sources, p.m_expr);

			// ONE LEVEL UP EVERY FIELD IS A PLAIN COLUMN of the one source (WithSelectOneLevelDown): a walk, a computed
			// expression, an output answered over the row were the statement's to read, and were. The copy that read
			// them here a second time is what fell behind it.
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> pathCols = p.m_expr->m_kind == ibQueryAstExprKind::Column
				? ResolvePath(sources, *p.m_expr) : std::vector<std::shared_ptr<const ibBackendQueryColumn>>{};
			if (pathCols.size() != 1)
				ThrowQueryException(p.m_expr->m_line, p.m_expr->m_col,
					_("a TOTALS query's field is read from the statement one level down, as a plain field"));
			ProjectPlainColumn(b, oc, pathCols.front(), name, sources.size() > 1);
			outSchema.push_back(oc);
		}
	}

	// ⭐⭐ THE PERIOD AND THE KEYS OF EVERY BALANCE, among the fields the totals read, by their roles.
	//
	// The PERIOD is every field that is one, THE SENIOR FIRST — by its rank (GetPeriodRank): what the query
	// numbered itself first, then what its source ordered (the period, a recorder, a line number), then the rest
	// in the order read (Max, 2026-09-29: "a number you write sets the priority on purpose; without it the number
	// comes from what there is"). Compared one after another, as a point in time is; a coarser grain of the same
	// period changes nothing in that order. With none read, a key has one row and adding the rows up IS its
	// balance — the figure stays a sum.
	// The KEYS are what tells one balance from another: the fields that are DIMENSIONS (an item, a warehouse,
	// an account and its analytics); a read whose fields say nothing is keyed by everything it reads beyond
	// the figures and the periods. A key left out would fold two balances into one; a figure let in would
	// split one balance per value it took.
	//
	// 🛑 AFTER THE SELECTED FIELDS, NOT BEFORE THEM. This stood above the block that projects them, so it saw only
	// the levels and the figures: a period or a dimension the report reads without grouping by it was not there
	// yet, no period was found, and every balance was ADDED UP — a month's opening the thirty days' openings
	// (2026-09-29, the first run on a base: a daily BalanceAndTurnovers folded to 33128 where the balance is 998).
	// …and a field's role is the query's own word where its SELECT says one (`V.Day ROLE PERIOD 2`), else its
	// column's — the same rule the figure above follows.
	//
	// 🛑 THE FIELDS AS THE SELECT READS THEM, not the columns the levels made of them. A field the totals also
	// group by is not projected a second time above ("already in the schema"), and its level's column is not the
	// field: `Period PERIODS(MONTH)` keys by the MONTH, so taken as the moment it made every day of a month one
	// moment and added their balances up (the same run). So each field is resolved to its own column — the full
	// period, the dimension — and read, if nothing reads it yet.
	if (!balances.empty()) {
		std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, int>> periods;   // …each with the rank it is compared by
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> dimensions;
		std::set<std::shared_ptr<const ibBackendQueryColumn>> decided;   // …by the SELECT, which the rows below do not overrule
		const auto read = [&b](const std::shared_ptr<const ibBackendQueryColumn>& c, const ibString& name) {
			for (const auto& selected : b.GetSelectColumns())
				if (selected.first == c)
					return;
			b.Select(c, name + ibT("_read"));   // …a field a balance reads its moment or its key from rides into the read
		};
		int projectionIndex = 0;
		for (const ibQueryProjection& p : ast.m_projections) {
			if (p.m_star || !p.m_expr)
				continue;
			const ibString name = OutputNameFor(ast, p, projectionIndex++);
			if (p.m_expr->m_kind != ibQueryAstExprKind::Column)
				continue;   // a computed field is neither a moment nor a key
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolvePath(sources, *p.m_expr);
			if (cols.size() != 1 || cols.front() == nullptr || figureCols.contains(cols.front()))
				continue;
			std::shared_ptr<const ibBackendQueryColumn> c = cols.front();
			decided.insert(c);
			switch (p.m_roleSaid ? p.m_role : c->GetBalanceRole()) {
			case ibBalanceRole::Moment:
				periods.emplace_back(c, p.m_roleSaid ? p.m_periodRank : c->GetPeriodRank());
				read(c, name);
				break;
			case ibBalanceRole::Dimension: dimensions.push_back(c); read(c, name); break;
			default: break;
			}
		}
		// 🛑 …AND THE ONES THE ROWS CARRY WITHOUT THE SELECT READING THEM. A level's field (a report groups by what
		// it does not show) and a key a nested source keeps its balances apart by come down with the rows as outputs
		// nobody reads (WithBalanceFieldsCarried) — and a composition names nothing BUT its figures: taken from the
		// SELECT alone, its every balance found no period and was added up over the documents (2026-09-29, the
		// first report over a register read by recorder: an item's opening the sum of its three documents'
		// openings). What the rows publish says what they are; the SELECT's own word, above, stands.
		for (const ibSourceBinding& s : sources) {
			if (s.m_q == nullptr)
				continue;
			for (const std::shared_ptr<const ibBackendQueryColumn>& c : s.m_q->GetQueryColumns()) {
				if (c == nullptr || figureCols.contains(c) || decided.contains(c))
					continue;
				switch (c->GetBalanceRole()) {
				case ibBalanceRole::Moment:    periods.emplace_back(c, c->GetPeriodRank()); read(c, c->GetName()); break;
				case ibBalanceRole::Dimension: dimensions.push_back(c);                     read(c, c->GetName()); break;
				default: break;
				}
			}
		}
		std::stable_sort(periods.begin(), periods.end(), [](const auto& a, const auto& b) {
			const int ra = a.second > 0 ? a.second : std::numeric_limits<int>::max();
			const int rb = b.second > 0 ? b.second : std::numeric_limits<int>::max();
			return ra < rb;
		});
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> moments;
		for (const auto& period : periods)
			moments.push_back(period.first);
		if (!moments.empty())
			for (const PendingBalance& balance : balances)
				b.AggregateAsBalance(balance.m_alias, balance.m_edge, moments, dimensions);
	}

	// No WHERE and no virtual table's own condition here: both belong to the statement, read one level down by its
	// road (WithSelectOneLevelDown) — the copy that stood here refused a walk the statement allows.

	// One read → one snapshot, with the TotalBy config STAMPED on the result; the runtime's
	// QueryResult.Select() folds it (ByGroupsHierarchy) — no second query, so detail and subtotal
	// cannot skew. The synthetic measure columns are held by whoever names them — the schema that travels
	// with the selection and the result they are stamped on alike — so Select() reads them. (docs §22.1b)
	//
	// TOP n caps the DETAIL rows the fold runs over — the first n (0 = all); the subtotals then roll over
	// exactly those rows. The tree itself is not row-limited (a subtotal is not a detail row). (`topPage`, not the
	// fetch `page` parameter — the fold reads its own detail slice; the fetch page only drives the group-level fast path above.)
	// ⭐ ORDER BY REACHES THE DETAIL READ, and through it the whole report. The fold keeps groups in
	// FIRST-SEEN order, and the rows inside a group in the order they arrived — so the order the
	// detail is read in IS the order the report comes out in, at every level. Without this a sort set
	// in the settings changed the query text and nothing else: the report came back in whatever order
	// the table happened to yield (Max, 2026-08-20: "I set a filter and a sort, compose the report,
	// and it does not react").
	//
	// ⭐⭐ AND THE LEVELS SORT IT FIRST. A grouping is not only something PRINTED above the rows — it
	// shapes the whole selection: rows of one group have to arrive together, and the groups have to
	// arrive in the same order twice (Max, 2026-08-22: "the totals may not even be output, but they
	// affect your whole selection"). The fold keeps groups in FIRST-SEEN order, so without this the
	// order of the headings was whatever order the table happened to yield the rows in — stable
	// enough to look right in a test and not stable at all.
	//
	// The levels go in BEFORE the query's own ORDER BY, which is what makes the two agree instead of
	// fight: the grouping decides the sequence of the groups, and `ORDER BY` decides the sequence
	// INSIDE the deepest one.
	//
	// ⚠ …UNLESS THE AUTHOR NAMED THE LEVEL THEMSELVES. `TOTALS … BY Period ORDER BY Period DESC` asks
	// for descending groups, and a forced ASC in front of it wins forever — the DESC key can never
	// fire, so the request is silently discarded. So a level whose column the query already sorts by
	// takes the AUTHOR'S direction, and that entry is struck from the list below rather than emitted
	// twice.
	std::vector<bool>   orderConsumed(ast.m_orderBy.size(), false);
	std::vector<size_t> levelNamed(ast.m_orderBy.size(), 0);   // …the level it names
	std::vector<bool>   levelAscending(levelOrder.size(), true);
	for (size_t li = 0; li < levelOrder.size(); ++li) {
		const LevelSort& ls = levelOrder[li];
		if (ls.m_col == nullptr)
			continue;
		for (size_t oi = 0; oi < ast.m_orderBy.size(); ++oi) {
			const ibQueryOrderItem& o = ast.m_orderBy[oi];
			const ibQueryAstExprPtr sortBy = ibQuerySortTarget(ast, o.m_expr);
			if (orderConsumed[oi] || !sortBy || IsComputedExprAst(*sortBy))
				continue;
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> oc;
			try { oc = ResolveWhereTarget(sources, *sortBy, /*allowDotWalk*/true); }
			catch (const ibCoreException&) { continue; }
			if (oc.size() == 1 && oc.front() == ls.m_col) {
				levelAscending[li] = o.m_ascending;
				orderConsumed[oi]  = true;
				levelNamed[oi]     = li;
				break;
			}
		}
	}

	// ONE LEVEL'S KEY, put to the read (below: where the author wrote it, or behind their keys).
	const auto orderByLevel = [&](size_t li) {
		const LevelSort& ls = levelOrder[li];

		if (!ls.m_path.empty()) {
			b.OrderBy(ls.m_path, levelAscending[li]);
			return;
		}

		// ⭐ BY NAME — resolved against the source this read actually has, which is the declared query
		// (`q_sub0`) and not the table the walk ended on. See the note on LevelSort::m_name.
		if (!ls.m_name.IsEmpty()) {
			std::shared_ptr<const ibBackendQueryable> src = b.GetPrimarySource();
			if (std::shared_ptr<const ibBackendQueryColumn> named = src != nullptr ? src->ResolveColumnByName(ls.m_name) : nullptr) {
				b.OrderBy(named, levelAscending[li]);
				return;
			}
			// Nothing of that name out here — say so rather than sort by something else. A level whose
			// key the source does not publish is a defect in the declaration, not a preference.
			ibJournalInfo(ibT("query.road"),
				ibT("level sort '%s' is not published by the source it reads - the level is left unsorted"),
				ls.m_name);
			return;
		}

		// 🛑⭐⭐ AND THE COLUMN ROAD ASKS THE SAME QUESTION THE NAME ROAD ABOVE ASKS. It did not, and
		// that is the whole defect: a level with no output name went straight to ordering by its
		// COLUMN OBJECT — which, for anything reached through a join, belongs to the JOINED table and
		// not to the source this read actually has. Out here the source is the declared query
		// (`q_sub0`), and it publishes no such field, so the statement ordered by a name nothing
		// wrote: `-206 Column unknown OUT_UNIT_RRREF`, on a report that had composed a moment earlier
		// (measured 2026-09-06, from the person's own screen).
		//
		// The guard for this was written once, for the name road, and stopped there — so a level that
		// arrived WITHOUT a name walked past it. One rule now, asked of the source in both branches:
		// order by what it owns, by the same name if it has one, and otherwise leave the level
		// unsorted and SAY SO. An order the source cannot satisfy is not a preference to honour.
		const std::shared_ptr<const ibBackendQueryable> primary = b.GetPrimarySource();
		if (primary != nullptr && ls.m_col != nullptr && primary->ContainColumn(ls.m_col)) {
			b.OrderBy(ls.m_col, levelAscending[li]);
			return;
		}

		// ⚠ NOT OURS — so resolve it by NAME against the source we actually have, exactly as the
		// branch above does, and leave the level unsorted when it is not there. Written this way
		// round on purpose: the first attempt guarded only the case where a source EXISTS and
		// disowns the column, and fell through to the raw column whenever there was no primary
		// source at all — which is the same hole in different clothes, and it still produced the
		// `-206` on the very next run.
		if (std::shared_ptr<const ibBackendQueryColumn> named = (primary != nullptr && ls.m_col != nullptr)
			? primary->ResolveColumnByName(ls.m_col->GetName()) : nullptr) {
			b.OrderBy(named, levelAscending[li]);
			return;
		}

		ibJournalInfo(ibT("query.road"),
			ibT("level sort '%s' is not owned by the source this read has - the level is left "
			    "unsorted rather than ordering by a name the statement never writes"),
			ls.m_col != nullptr ? ls.m_col->GetName() : ibString(ibT("(no column)")));
	};

	// ⭐⭐ THE AUTHOR'S SORT GOES FIRST, AND THAT IS WHAT DECIDES THE ORDER OF THE GROUPS.
	//
	// 🛑 The levels used to be emitted ahead of it, on the reasoning that "a grouping decides the
	// sequence of the groups and ORDER BY decides the sequence inside the deepest one". That is true
	// of a grouping's KEY and false of everything else a person may sort by — and the difference is
	// the whole feature. Grouped by Ref and sorted by the moment, the reading came back ordered by
	// the reference's GUID: the level's key stood in front, and the moment could only ever break ties
	// INSIDE a group of one row. The setting did nothing, at any grain (Max, 2026-08-25, watching a
	// report of documents come out in identifier order: *"it does not react to this"*).
	//
	// The fold keeps groups in FIRST-SEEN order, so ordering the DETAIL by what the author asked for
	// is exactly what orders the groups by it: the group appears where its first row does. Sorting by
	// a document's moment therefore lists the documents by moment, which is what the words mean.
	//
	// The level keys still follow, and they still matter: they are the tie-break that keeps a group's
	// rows together when the author's key does not tell them apart, and they keep the order
	// REPEATABLE — two runs of the same query hand the groups over in the same sequence. A level
	// whose column the author already named is not emitted twice; it takes their direction (above)
	// and rides in its own place — or in the author's, where they wrote it AHEAD of the rest: `ORDER BY Employee, Period`
	// is by employee first, and a period in front of it was not what the words say.
	std::vector<bool> levelOrdered(levelOrder.size(), false);
	size_t ahead = 0;
	while (ahead < orderConsumed.size() && orderConsumed[ahead])
		++ahead;
	if (ahead < orderConsumed.size())   // nothing but levels named — they stand as the ladder does
		for (size_t oi = 0; oi < ahead; ++oi) {
			orderByLevel(levelNamed[oi]);
			levelOrdered[levelNamed[oi]] = true;
		}
	for (size_t oi = 0; oi < ast.m_orderBy.size(); ++oi) {
		if (orderConsumed[oi])
			continue;                       // a level already sorts by it, in the direction asked for
		const ibQueryOrderItem& o = ast.m_orderBy[oi];
		if (!o.m_expr)
			continue;
		const ibQueryAstExprPtr target = ibQuerySortTarget(ast, o.m_expr);
		const ibQueryAstExpr& oe = *target;
		if (IsComputedExprAst(oe)
		    || oe.m_kind == ibQueryAstExprKind::Param
		    || oe.m_kind == ibQueryAstExprKind::Value
		    || oe.m_kind == ibQueryAstExprKind::Literal) {
			b.OrderByExpr(BuildColumnExprFromAst(sources, oe, params), o.m_ascending);
			continue;
		}
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = ResolveWhereTarget(sources, oe, /*allowDotWalk*/true);
		if (cols.empty())
			continue;

		if (cols.size() > 1) b.OrderBy(cols, o.m_ascending);
		else                 b.OrderBy(cols[0], o.m_ascending);
	}

	// …AND THEN THE LEVELS. Behind the author's keys, where they are the tie-break rather than the
	// verdict: rows the sort cannot tell apart still arrive grouped, and the sequence stays the same
	// from one run to the next. With no sort written at all these are the whole order, exactly as
	// they were.
	for (size_t li = 0; li < levelOrder.size(); ++li)
		if (!levelOrdered[li])
			orderByLevel(li);

	// ⭐ SAID IN THE JOURNAL, AS TWO NUMBERS — because "the sort does not react" is a complaint about
	// this line and nothing else, and the two roads it could have taken look identical from outside.
	// How many of the author's keys survived resolution, and how many level keys follow them: a sort
	// that resolved to nothing prints 0 and names itself, instead of leaving a person to compare
	// GUIDs by eye.
	{
		size_t authorKeys = 0;
		for (size_t oi = 0; oi < ast.m_orderBy.size(); ++oi)
			if (!orderConsumed[oi])
				++authorKeys;
		ibJournalInfo(ibT("query.order"),
			ibT("totals: %u author key(s) first, then %u level key(s)"),
			static_cast<unsigned>(authorKeys), static_cast<unsigned>(levelOrder.size()));
	}

	ibReadPageRequest topPage;
	if (ast.m_top > 0) topPage.m_count = ast.m_top;

	// ⭐⭐ LET THE DBMS FOLD IT. Until now every TOTALS came back as DETAIL ROWS that were folded
	// here, in memory — the composition's whole point (report over many rows) paying for exactly
	// what it should not. The push-down (GROUP BY ROLLUP) computes every subtotal level server-side
	// and returns only the aggregated rows; the tree arrives built, and the walk reads it.
	//
	// Refused where it would change the answer rather than the cost: TOP limits the DETAIL rows the
	// fold runs over, which does not survive being folded away, so it keeps the detail read.
	// Everything else asks the shape and the driver.
	// …and refused when the reader asked for the DETAIL ROWS: ROLLUP folds them away server-side, so
	// there would be nothing left to hang under the last heading. Details cost the rows by
	// definition — the choice is the reader's, and this is where it is paid.
	// ⭐⭐ WHICH ROAD, AND WHY — the one decision in this function nobody can see from outside, and the
	// one that decides whether a report answers in a second or in a minute. Three separate things can
	// send a fold into memory (rows were asked for, TOP, or the shape the DBMS refused),
	// and every one of them is silent by construction: the answer is identical either way, only the
	// cost differs. So the journal says which road was taken and what stood in the way of the other.
	const bool eligible = (ast.m_top == 0 && !withDetails);
	if (eligible) {
		// The result has no default state — an empty one is made the way every empty result is.
		ibDataQueryResult folded = ibMakeEmptyQueryResult(nullptr);
		// ⭐ …AND A LIST DRILLING ONE LEVEL HANDS ITS PAGE ON (`outRead` is its question): the provider's GROUP BY reads
		// that page of the level's groups, or the level whole where its shape is not one it pages — and says which.
		// A grand total asked for (BY OVERALL) is no figure of a page, so that level is read whole.
		const ibReadPageRequest levelPage = outRead != nullptr && !ast.m_totalsOverall ? page : ibReadPageRequest{};
		bool paged = false;
		if (b.TryTotalsPushdown(levelPage, folded, paged)) {
			ibJournalInfo(ibT("query.totals"), ibT("%u level(s), %u resource(s): folded by the DBMS%s"),
				static_cast<unsigned>(ast.m_totalsBy.size()),
				static_cast<unsigned>(ast.m_totalsAggregates.size()),
				paged ? ibT(", a page of the level") : ibT(""));
			if (outRead != nullptr && paged)
				*outRead = ibTotalsRead::GroupPage;
			return folded;
		}
		ibJournalInfo(ibT("query.totals"), ibT("%u level(s), %u resource(s): folded in memory ")
			ibT("- the engine or the driver refused the shape"),
			static_cast<unsigned>(ast.m_totalsBy.size()),
			static_cast<unsigned>(ast.m_totalsAggregates.size()));
	}
	else {
		ibJournalInfo(ibT("query.totals"), ibT("%u level(s), %u resource(s): folded in memory - %s"),
			static_cast<unsigned>(ast.m_totalsBy.size()),
			static_cast<unsigned>(ast.m_totalsAggregates.size()),
			withDetails ? ibT("the rows were asked for")
			            : ibT("TOP caps the detail rows the fold runs over"));
	}

	return b.Execute(topPage);
}
