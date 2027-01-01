////////////////////////////////////////////////////////////////////////////
//	ibQueryLowering::ExecutePackage — several statements as one trip: what prepares,
//	the links between named selections, and the run. Speaks to the translation
//	(queryLowering.cpp) through queryLoweringInternal.h.
////////////////////////////////////////////////////////////////////////////

#include "queryLoweringInternal.h"

#include "backend/query/queryException.h"           // ibBackendQuerySyntaxException::Raise — the engine's door for the core's refusal
#include "backend/query/queryProfiler.h"            // ibQueryProfiler::AddPlanStep — what was decided, for whoever measures
#include "backend/query/queryTempStore.h"           // ibQueryTempDataStore — WHO keeps the temp tables and the locks alive
#include "core/query/queryRender.h"                 // ibRenderQueryPackage — the package as the journal says it; ibQueryColumnFromPath
#include "core/query/queryRewrite.h"                // ibQueryFlattenAnd — a link's condition, one conjunct at a time

#include <algorithm>                      // std::any_of — a star among a selection's fields
#include <unordered_set>                  // the link step matches rows by a key tuple

using namespace ibLowering;

namespace ibLowering {

// A SNAPSHOT BEFORE ITS ROWS, one column per OUTPUT column — all a description needs of a statement (DescribeOutput).
//
// The ids are minted here, sequentially, rather than borrowed from the source columns: a
// projection may name the same source column twice (under two aliases), and an id that is not
// unique would make the second one overwrite the first. The NAME is what later statements
// select by, so it is the name that must survive — not the provenance of the id.
static ibQueryRamTable EmptySnapshot(const std::vector<ibQueryOutputColumn>& schema)
{
	ibQueryRamTable table;
	for (size_t i = 0; i < schema.size(); ++i)
		// …with whether what it was made from may be shown, which the table keeps: its rows outlive the select.
		table.AddColumn(static_cast<ibQueryId>(i + 1), schema[i].m_name, schema[i].GetTypeDesc(), ibString(), schema[i].m_available);
	return table;
}

// …and a finished selection drained into one.
ibQueryRamTable DrainIntoSnapshot(ibDataQueryResult& result,
                                  const std::vector<ibQueryOutputColumn>& schema)
{
	ibQueryRamTable table = EmptySnapshot(schema);
	std::vector<ibQueryId> ids;
	ids.reserve(schema.size());
	for (size_t i = 0; i < schema.size(); ++i)
		ids.push_back(static_cast<ibQueryId>(i + 1));

	while (result.Next()) {
		const long row = table.AppendRow();
		for (size_t i = 0; i < schema.size(); ++i) {
			const ibQueryOutputColumn& oc = schema[i];
			ibValue v;
			if (!oc.m_objectPrefix.empty() && oc.m_col != nullptr)
				v = result.GetColumn(oc.m_objectPrefix, oc.m_col);
			else if (oc.m_byAlias)
				v = result.GetColumn(oc.m_alias);
			else
				v = result.GetValue(oc.m_col);
			table.SetCell(row, ids[i], v);
		}
	}
	return table;
}

ibQueryRewrite::ibAsks RewriteAsks(const std::map<ibString, ibValue>& params)
{
	ibQueryRewrite::ibAsks asks;
	asks.m_hasValue = [&params](const ibQueryAstExpr& e) {
		try { return !EvalValue(e, params).IsEmpty(); }
		catch (const ibCoreException&) { return false; }   // no value yet: said where it is needed
	};
	asks.m_resolves = [&params](const ibQuerySelect& select) {
		ibQueryPackage alone;
		alone.m_statements.emplace_back().m_select = std::make_shared<ibQuerySelect>(select);
		try { ibQueryLowering::CheckNames(alone, params); }
		catch (const ibCoreException&) { return false; }
		return true;
	};
	asks.m_spelled = [&params](const ibQuerySelect& select) -> ibQuerySelectPtr {
		try { return WithStarsSpelled(select, params); }
		catch (const ibCoreException&) { return nullptr; }   // a source nobody can name: refused where it is read
	};
	asks.m_isComposite = [&params](const ibQuerySelect& select, const ibQueryAstExpr& e) {
		try { return IsComposite(select, e, params); }
		catch (const ibCoreException&) { return false; }   // no source, no value yet: said where it is needed
	};
	asks.m_sortedBy = [&params](const ibQuerySelect& select, const ibQueryAstExpr& e) -> std::vector<ibQueryAstExprPtr> {
		try { return SortedBy(select, e, params); }
		catch ([[maybe_unused]] const ibCoreException& error) {   // a name nobody knows: said where it is read
			ibJournalInfo(ibT("query.order"), ibT("what '%s' is ordered by is not known: %s"), ibRenderQueryExpr(e), error.GetErrorDescription());
			return {};
		}
	};
	asks.m_comparedBy = [&params](const ibQuerySelect& select, const ibQueryAstExpr& lhs, const ibQueryAstExpr& rhs)
		-> std::vector<std::pair<ibQueryAstExprPtr, ibQueryAstExprPtr>> {
		try { return ComparedBy(select, lhs, rhs, params); }
		catch ([[maybe_unused]] const ibCoreException& error) {
			ibJournalInfo(ibT("query.order"), ibT("what '%s' and '%s' are put in order by is not known: %s"), ibRenderQueryExpr(lhs),
				ibRenderQueryExpr(rhs), error.GetErrorDescription());
			return {};
		}
	};
	if (ibQueryProfiler::IsRunning())
		asks.m_tell = &ibQueryProfiler::AddPlanStep;
	return asks;
}

ibString PlanNameOf(const ibQuerySource& source)
{
	ibString name;
	for (size_t i = source.m_name.size() > 1 ? 1 : 0; i < source.m_name.size(); ++i)
		name << (name.IsEmpty() ? ibT("") : ibT(".")) << source.m_name[i];
	if (name.IsEmpty())
		return source.m_alias;
	return source.m_alias.IsEmpty() ? name : name + ibT(" AS ") + source.m_alias;
}

} // namespace ibLowering

namespace {

// A LOCK IS HELD WHILE ITS QUERY RUNS (ExecuteLock): from the run's end — returned or refused — only the open transaction
// holds it, and outside one nobody does. The store outlives the run (a package's own, with its results; a manager, reused
// for the next query), and a share left in it would outlive the query. (A composer's store keeps them until ITS run ends
// — PreparePackage, ibDataComposer::Run.)
struct ibRunLocks
{
	ibQueryTempDataStore& m_store;
	~ibRunLocks() { m_store.ForgetLocks(); }
};

} // namespace

namespace {

// One virtual table a field was followed to: its call, the field as the table knows it, the condition's place.
struct ibTableField
{
	ibQuerySource*        m_table = nullptr;
	std::vector<ibString> m_path;
	size_t                m_at = 0;
};

// A result of the package met on the way and read by others too: the source that reads it here, the statement that makes it.
struct ibSharedResult
{
	ibQuerySource* m_source = nullptr;
	size_t         m_maker  = 0;
};

// ⭐ WHERE A FIELD OF `s` COMES FROM, output by output — one table, or one a branch of a UNION. False where the way is not
// a field's all along: a computed output, a `*`, a TOP or a window that decides the rows first, a table's own figure
// its condition does not take. `padded` — a join on the way may leave the rows without it; `shared` — the first result
// on the way that others read as well. `at` — the statement `s` stands in: it reads what is made before it.
bool FollowToTables(ibQueryPackage& package, size_t at, ibQuerySelect& s, const std::vector<ibString>& path, bool& padded,
	ibSharedResult& shared, std::vector<ibTableField>& out)
{
	ibQuerySource* source = nullptr;
	std::vector<ibString> rest = path;
	bool pads = false;
	if (path.size() > 1) {
		if (ibQuerySourceName(s.m_from).IsSameAs(path[0], false))
			source = &s.m_from;
		for (ibQueryAstJoin& join : s.m_joins) {
			if (source != nullptr)   // …what stands before a RIGHT or a FULL join may be left empty by it
				pads = pads || join.m_kind == ibQueryJoinKindAst::Right || join.m_kind == ibQueryJoinKindAst::Full;
			else if (ibQuerySourceName(join.m_source).IsSameAs(path[0], false)) {
				source = &join.m_source;
				pads   = join.m_kind == ibQueryJoinKindAst::Left || join.m_kind == ibQueryJoinKindAst::Full;
			}
		}
		if (source != nullptr)
			rest.erase(rest.begin());
	}
	if (source == nullptr) {
		if (!s.m_joins.empty())
			return false;   // a bare name beside other tables
		source = &s.m_from;
	}
	padded = padded || pads;

	ibQuerySelect* made = source->m_subquery.get();
	if (made == nullptr && source->m_name.size() == 1) {
		if (source->m_parameter)
			return false;
		// a table or a named result of this package, made once
		unsigned int reads = 0;
		size_t maker = 0;
		for (size_t i = 0; i < package.m_statements.size(); ++i) {
			ibQueryAstStatement& statement = package.m_statements[i];
			if (statement.IsLock())
				return false;
			if (!statement.m_select)
				continue;
			const ibString& name = statement.m_select->m_intoTemp.IsEmpty() ? statement.m_select->m_ontoName : statement.m_select->m_intoTemp;
			if (name.IsSameAs(source->m_name[0], false)) {
				if (made != nullptr)
					return false;
				made  = statement.m_select.get();
				maker = i;
			}
			ibQueryForEachSelect(*statement.m_select, [&](ibQuerySelect& each) {
				const auto count = [&](const ibQuerySource& read) {
					if (!read.m_subquery && !read.m_parameter && read.m_name.size() == 1 && read.m_name[0].IsSameAs(source->m_name[0], false))
						++reads;
				};
				count(each.m_from);
				for (const ibQueryAstJoin& join : each.m_joins)
					count(join.m_source);
			});
		}
		if (made == nullptr || maker >= at)
			return false;
		if (reads > 1 && shared.m_source == nullptr)
			shared = { source, maker };
		at = maker;
	}

	if (made != nullptr) {
		if (made->m_hasTotals)
			return false;
		std::vector<ibQuerySelect*> branches{ made };
		for (const std::shared_ptr<ibQuerySelect>& branch : made->m_unions)
			branches.push_back(branch.get());
		size_t place = 0;
		while (place < made->m_projections.size() && !ibQueryOutputName(made->m_projections[place]).IsSameAs(rest[0], false))
			++place;
		for (ibQuerySelect* branch : branches) {
			if (branch->m_top > 0 || branch->m_selectAll || place >= branch->m_projections.size())
				return false;
			for (const ibQueryProjection& p : branch->m_projections)
				if (p.m_star || !p.m_expr || p.m_expr->m_over)
					return false;
			const ibQueryAstExpr& field = *branch->m_projections[place].m_expr;
			if (field.m_kind != ibQueryAstExprKind::Column || field.m_arg)
				return false;
			std::vector<ibString> on = field.m_path;
			on.insert(on.end(), rest.begin() + 1, rest.end());
			if (!FollowToTables(package, at, *branch, on, padded, shared, out))
				return false;
		}
		return true;
	}

	if (source->m_name.size() < 3)
		return false;   // a stored table: its rows are the WHERE's
	const ibQueryableSourceDescriptor* const descriptor = FindDescriptor(*source);
	if (descriptor == nullptr)
		return false;
	std::vector<ibQuerySourceParameter> declared;
	descriptor->DescribeParameters(declared);
	const size_t slot = FilterSlotOf(declared);
	if (slot == declared.size())
		return false;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : descriptor->GetConditionColumns(declared[slot].m_name))
		if (column != nullptr && column->GetName().IsSameAs(rest[0], false)) {
			out.push_back({ source, rest, slot });
			return true;
		}
	return false;
}

bool AsksForAValue(const ibQueryAstExprPtr& e)
{
	if (!e)
		return false;
	if (e->m_kind == ibQueryAstExprKind::IsNull)
		return true;
	bool asks = false;
	ibQueryForEachOperand(*e, [&asks](const ibQueryAstExprPtr& child) { asks = asks || AsksForAValue(child); });
	return asks;
}

// ⭐ A RESULT READ BY SEVERAL, MADE ONCE MORE FOR THE ONE THAT FILTERS IT — under a name of its own, beside the first. The
// filter stayed over the finished rows there, and the answer hung on how the query was written: a balance a LEFT join
// brings into a temporary table read twice lost the items that warehouse has none of (Max, 2026-12-23).
void MakeOwnResult(ibQueryPackage& package, const ibSharedResult& shared)
{
	const auto nameOf = [](ibQuerySelect& select) -> ibString& { return select.m_intoTemp.IsEmpty() ? select.m_ontoName : select.m_intoTemp; };
	ibQueryAstStatement own = package.m_statements[shared.m_maker];
	own.m_select = ibQueryRewrite::Clone(*own.m_select);
	const ibString was = nameOf(*own.m_select);
	ibString name;
	for (int n = 1; name.IsEmpty(); ++n) {
		name = ibString::Format(ibT("%s_f%d"), was, n);
		for (const ibQueryAstStatement& statement : package.m_statements)
			if (statement.m_select && nameOf(*statement.m_select).IsSameAs(name, false)) {
				name.Clear();
				break;
			}
	}
	nameOf(*own.m_select) = name;
	shared.m_source->m_alias = ibQuerySourceName(*shared.m_source);   // the reader goes on calling it as it did
	shared.m_source->m_name  = { name };
	package.m_statements.insert(package.m_statements.begin() + static_cast<std::ptrdiff_t>(shared.m_maker) + 1, std::move(own));
	ibJournalInfo(ibT("query.road"), ibT("'%s' is read by others too: made once more as '%s' for the reader's filter"), was, name);
	ibQueryProfiler::AddPlanStep(ibString::Format(_("'%s' is made once more as '%s', for the filter alone"), was, name));
}

// ⭐⭐ A READER'S FILTER, PUT WHERE ITS FIELDS COME FROM (Max, 2026-12-22: "it puts naive conditions at the very top, and the
// engine works out where the field leads"; docs/private/query-builder.md § 4.3). Over a virtual table a join may leave
// empty the filter is the table's own condition and stands nowhere else: "every item, and the stock of one warehouse",
// where a WHERE over the finished rows would drop the items that warehouse has none of. Not a test of whether there is a
// value at all ("filled", "not filled"): that asks whether the table has a row for this one, which only the finished
// rows can say. Every other term goes into the WHERE: the answer is the same, and the rewrite takes it down from there
// (PassConditionsDown). The package's selects are copied: a caller's are read again.
void PlaceFilter(ibQueryPackage& package)
{
	if (package.m_statements.empty() || !package.m_statements.back().m_select || !package.m_statements.back().m_select->m_filter)
		return;
	for (ibQueryAstStatement& statement : package.m_statements)
		if (statement.m_select)
			statement.m_select = ibQueryRewrite::Clone(*statement.m_select);
	ibQuerySelect& reader = *package.m_statements.back().m_select;
	std::vector<ibQueryAstExprPtr> terms, kept{ reader.m_where };
	ibQueryFlattenAnd(reader.m_filter, terms);
	reader.m_filter = nullptr;
	for (const ibQueryAstExprPtr& term : terms) {
		std::vector<ibQueryAstExprPtr> columns;
		CollectColumns(term, columns);
		// Every field of the term, followed: they have to come from the same tables, each for each — and the same way.
		bool padded = false, follows = false;
		std::vector<std::vector<ibTableField>> fields;
		for (bool again = true; again; ) {
			padded  = false;
			follows = !columns.empty() && !ibQueryMentionsAggregate(term) && !AsksForAValue(term);
			fields.assign(columns.size(), {});
			ibSharedResult shared;
			for (size_t c = 0; follows && c < columns.size(); ++c) {
				ibSharedResult met;
				follows = !columns[c]->m_arg && !columns[c]->m_path.empty()
				       && FollowToTables(package, package.m_statements.size() - 1, reader, columns[c]->m_path, padded, met, fields[c])
				       && fields[c].size() == fields[0].size();
				if (c == 0)
					shared = met;
				follows = follows && met.m_source == shared.m_source;
				for (size_t t = 0; follows && t < fields[c].size(); ++t)
					follows = fields[c][t].m_table == fields[0][t].m_table;
			}
			// …a result others read stays theirs, and this reader is given one of its own; followed again, one deeper.
			again = follows && padded && shared.m_source != nullptr;
			if (again)
				MakeOwnResult(package, shared);
		}
		if (!follows || !padded) {
			kept.push_back(term);
			continue;
		}
		for (size_t t = 0; t < fields[0].size(); ++t) {
			ibQuerySelect holder;
			holder.m_where = term;
			const ibQueryAstExprPtr said = ibQueryRewrite::Clone(holder)->m_where;
			std::vector<ibQueryAstExprPtr> own;
			CollectColumns(said, own);
			for (size_t c = 0; c < own.size(); ++c)
				own[c]->m_path = fields[c][t].m_path;
			std::vector<ibQueryAstExprPtr>& args = fields[0][t].m_table->m_args;
			if (args.size() <= fields[0][t].m_at)
				args.resize(fields[0][t].m_at + 1);
			ibQueryAstExprPtr& slot = args[fields[0][t].m_at];
			slot = slot ? ibQueryFoldAnd({ slot, said }) : said;
			ibJournalInfo(ibT("query.road"), ibT("a reader's filter goes into the condition of '%s': %s"),
				ibQuerySourceName(*fields[0][t].m_table), ibRenderQueryExpr(*said));
			ibQueryProfiler::AddPlanStep(ibString::Format(_("The filter by %s goes into %s"), ibQueryFieldsOf({ term }, reader), PlanNameOf(*fields[0][t].m_table)));
		}
	}
	reader.m_where = ibQueryFoldAnd(kept);
}

// A named result as its readers lower it: as a source, past the door a statement is run through — so what the
// periodicity given leaves out of it, and what its Auto comes to, is settled here.
ibQuerySelectPtr AsNamedResult(const ibQuerySelectPtr& select, const std::map<ibString, ibValue>& params)
{
	const ibQuerySelectPtr sets    = WithSetsSpelled(*select);
	const ibQuerySelectPtr& whole  = sets ? sets : select;
	const ibQuerySelectPtr present = WithAbsentColumnsEmpty(*whole, params);
	const ibQuerySelectPtr decided = WithAutoDecided(present ? *present : *whole);
	return decided ? decided : present ? present : whole;
}

} // namespace

// A statement run by itself, its reader's filter placed; null where it has none.
ibQuerySelectPtr ibLowering::WithFilterPlaced(const ibQuerySelect& sel)
{
	if (!sel.m_filter)
		return nullptr;
	ibQueryPackage alone;
	alone.m_statements.emplace_back().m_select = std::make_shared<ibQuerySelect>(sel);
	PlaceFilter(alone);
	return alone.m_statements.back().m_select;
}

// ⭐⭐ THE PACKAGE AS ITS READER READS IT — see the header. The rows first: a condition put into a statement may read a
// field none of its outputs shows. Then the outputs, from the last statement back, so a table made from another reads
// less of it: what is read of one is what the statements after it name once REWRITTEN — a nested query flattened away
// takes the outputs nobody read with it, and the run rewrites them the same way, so it can name no more.
ibQueryPackage ibQueryLowering::NarrowPackage(const ibQueryPackage& package, const std::map<ibString, ibValue>& params)
{
	const ibQueryRewrite::ibAsks asks = RewriteAsks(params);
	ibQueryPackage settled = package;
	for (ibQueryAstStatement& statement : settled.m_statements)
		if (statement.m_select)
			if (const ibQuerySelectPtr by = WithSetsSpelled(*statement.m_select))
				statement.m_select = by;
	PlaceFilter(settled);
	for (ibQueryAstStatement& statement : settled.m_statements)
		if (statement.m_select)
			if (const ibQuerySelectPtr by = WithAbsentColumnsEmpty(*statement.m_select, params))
				statement.m_select = by;

	ibQueryPackage narrowed = ibQueryRewrite::PassConditionsDown(settled, asks);
	std::vector<ibQuerySelectPtr> asRun(narrowed.m_statements.size());
	for (size_t at = narrowed.m_statements.size(); at-- > 0; ) {
		ibQuerySelectPtr& select = narrowed.m_statements[at].m_select;
		if (!select)
			continue;
		// A condition that names nothing where the rows are made stays the reader's alone: the statement is as written.
		if (select != settled.m_statements[at].m_select) {
			ibQueryPackage upTo;
			upTo.m_statements.assign(settled.m_statements.begin(), settled.m_statements.begin() + static_cast<std::ptrdiff_t>(at));
			upTo.m_statements.emplace_back().m_select = select;
			try { CheckNames(upTo, params); }
			catch (const ibCoreException& err) {
				ibJournalInfo(ibT("query.road"), ibT("a reader's condition stays out of statement %u: %s"),
					static_cast<unsigned>(at + 1), err.GetErrorDescription());
				select = settled.m_statements[at].m_select;
			}
		}
		// A named result is lowered as it stands, past the rewrite every statement run gets: given a condition, it gets it here.
		if (!select->m_ontoName.IsEmpty() && select != settled.m_statements[at].m_select)
			select = ibQueryRewrite::Rewrite(*select, asks);

		const ibString table = select->m_intoTemp.IsEmpty() ? select->m_ontoName : select->m_intoTemp;
		if (!table.IsEmpty()) {
			ibQueryReadColumns read;
			read.m_all = false;
			bool readYet = false;
			for (size_t later = at + 1; later < narrowed.m_statements.size() && !read.m_all; ++later) {
				read.m_all = narrowed.m_statements[later].IsLock();   // it holds the rows as they were made
				if (!asRun[later])
					continue;
				ibQueryForEachSelect(*asRun[later], [&](ibQuerySelect& s) {
					const auto take = [&](const ibQuerySource& source) {
						if (source.m_subquery || source.m_parameter || source.m_name.size() != 1
						    || !source.m_name[0].IsSameAs(table, false))
							return;
						const ibQueryReadColumns of = ReadColumnsOf(&s, ibQuerySourceName(source));
						read.m_all = read.m_all || of.m_all;
						read.m_names.insert(read.m_names.end(), of.m_names.begin(), of.m_names.end());
						readYet = true;
					};
					take(s.m_from);
					for (const ibQueryAstJoin& join : s.m_joins)
						take(join.m_source);
				});
			}
			for (const ibQueryAstExprPtr& index : select->m_indexBy)
				if (index && !index->m_path.empty())
					read.m_names.push_back(index->m_path.back());
			ibQuerySelect made = *select;
			made.m_intoTemp.Clear();
			if (readYet)
				if (const ibQuerySelectPtr less = WithUnreadLeftOut(made, read)) {
					less->m_intoTemp = select->m_intoTemp;
					select = less;
				}
		}
		if (!select->m_ontoName.IsEmpty())
			if (const ibQuerySelectPtr decided = WithAutoDecided(*select))
				select = decided;
		asRun[at] = select->m_ontoName.IsEmpty() ? ibQueryRewrite::Rewrite(*select, asks) : select;
	}
	return narrowed;
}

// ⭐⭐ WHAT PREPARES, RUN — see the header. The COMPOSER's road: it lowers ONE statement of its own
// and needs the tables the statements before it MAKE to be standing when it does.
//
// ⚠ `INTO` AND `ONTO` ARE NOT TWO SPELLINGS OF ONE THING (Max, 2026-08-27: *"INTO is not in the
// link, and it should not be"*). A named result is a QUERY — the lowering declares it to the server
// and nothing runs early; a temp table is ROWS, and rows exist only once somebody has drained them.
// That is why a link relates names and never tables, and why this function executes one of the two
// and passes the other by.
void ibQueryLowering::PreparePackage(const ibQueryPackage& package,
	const std::map<ibString, ibValue>& params,
	ibQueryTempDataStore& store,
	std::map<ibString, std::shared_ptr<const ibBackendQueryable>>& sources)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	// The names declared SO FAR — a preparing statement may read a selection named above it, which
	// is an ordinary thing to write and costs nothing here (the lowering resolves it).
	std::map<ibString, ibQuerySelectPtr> named;
	ibNamedResultScope namedScope(named);

	for (const ibQueryAstStatement& statement : package.m_statements) {

		if (statement.IsDrop()) {
			// Releasing EARLY — said out loud instead of left to scope, exactly as a package does.
			if (!store.Drop(statement.m_dropTemp))
				ThrowQueryException(0, 0, ibString::Format(
					_("temporary table '%s' does not exist"), statement.m_dropTemp));
			sources.erase(statement.m_dropTemp);   // …and out of the registry with it, not left dangling
			continue;
		}

		// A LOCK PREPARES TOO — what the composer's own statement reads after it is read under it. The
		// composer's store keeps it while the composer runs — its query: a report is read outside a transaction, and
		// its locks last until the report is built — and lets go when its run ends (ibDataComposer::Run, ForgetLocks;
		// docs/private/record-locks.md, stage 10).
		if (statement.IsLock()) {
			ExecuteLock(*statement.m_lock, params, store);
			continue;
		}

		if (!statement.m_select)
			continue;
		const ibQuerySelect& ast = *statement.m_select;

		if (ast.m_intoTemp.IsEmpty()) {
			// NOT RUN. A named result is read where it is used; an unnamed statement prepares
			// nothing and is nobody's source — running either here would be work for no reader.
			//
			// ⚠ Registered AFTER it is passed, for the reason ExecutePackage states at length: a
			// name visible while its own statement is lowered resolves to itself, without end.
			if (!ast.m_ontoName.IsEmpty() && !named.emplace(ast.m_ontoName.Lower(), AsNamedResult(statement.m_select, params)).second)
				ThrowQueryException(0, 0, ibString::Format(
					_("two statements of this package name their result '%s'"), ast.m_ontoName));
			continue;
		}

		if (store.Has(ast.m_intoTemp))
			ThrowQueryException(0, 0, _("'%s' already names a temporary table"), ast.m_intoTemp);
		CheckIndexNamesOutputs(ast);   // before a row is read

		std::vector<ibQueryOutputColumn> schema;
		ibDataQueryResult read = ast.m_hasTotals
			? ExecuteTotals(ast, params, schema, ibReadPageRequest{}, nullptr, /*withDetails*/true)
			: Execute(ast, params, schema);

		ibQueryRamTable snapshot = DrainIntoSnapshot(read, schema);
		const long rows = snapshot.RowCount();

		// INDEX BY — the columns the store builds a lookup over, named as the OUTPUT names, because
		// that is what the statements after it select by.
		std::vector<ibString> indexed;
		for (const ibQueryAstExprPtr& column : ast.m_indexBy)
			if (column && !column->m_path.empty())
				indexed.push_back(column->m_path.back());

		store.Put(ast.m_intoTemp, std::move(snapshot), indexed, ibSourceMetaDataScope::Get());   // its references are the query's application's

		// ⭐ AND INTO THE REGISTRY THE SCOPE IS OPEN OVER, so the next statement — and the query this
		// was all prepared for — resolve the name straight to the table.
		const auto made = store.Sources().find(ast.m_intoTemp);
		if (made != store.Sources().end())
			sources[made->first] = made->second;

		ibJournalInfo(ibT("query"), ibT("prepared '%s': %ld rows"), ast.m_intoTemp, rows);
	}
}

void ibQueryLowering::DescribeOutput(const ibQueryPackage& package, const std::map<ibString, ibValue>& params,
	std::vector<ibQueryOutputColumn>& outSchema)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	outSchema.clear();
	ibQueryTempDataStore made;
	ibTempSourceScope    tempScope(made.Sources());
	std::map<ibString, ibQuerySelectPtr> named;
	ibNamedResultScope   namedScope(named);

	for (const ibQueryAstStatement& statement : package.m_statements) {
		outSchema.clear();
		if (statement.IsDrop())
			made.Drop(statement.m_dropTemp);
		if (!statement.m_select)
			continue;
		const ibQuerySelect& ast = *statement.m_select;
		DescribeOutput(ast, params, outSchema);
		if (!ast.m_ontoName.IsEmpty())
			named.emplace(ast.m_ontoName.Lower(), AsNamedResult(statement.m_select, params));
		if (!ast.m_intoTemp.IsEmpty()) {
			made.Put(ast.m_intoTemp, EmptySnapshot(outSchema), {}, ibSourceMetaDataScope::Get());
			outSchema.clear();   // it answers with a number of rows
		}
	}
}

namespace {

// ⭐⭐ THE LINK, AS A STEP: RECONCILE TWO NAMED SELECTIONS THAT ALREADY RAN.
//
// Max, 2026-09-04: *"without a link the two selections are as they are; with a link even the TOTALS
// change, since we selected them by one another"* — and *"the LINK operator processes the named
// selection and itself returns the number of rows it changed"*.
//
// So it does not build a third table. It takes the rows each side already produced and drops those
// that found no partner on the other; what remains on both sides is the same set of facts, seen
// twice. The totals follow for free: a TOTALS result is folded from its DETAIL rows when it is
// walked, so removing details is all that "the totals change" needs.
//
// ⚠ WHICH SIDE LOSES ROWS is the join kind, read the way anyone reads a join: INNER reconciles BOTH
// sides, LEFT keeps every left row and cleans the right, RIGHT the mirror, FULL removes nothing (it
// asks for everything on both sides, which is what the selections already are).
struct LinkedSide
{
	ibQueryLowering::ibQueryPackageResult* m_result = nullptr;
	ibQueryRamTable                 m_rows;
	std::vector<ibString>           m_keyColumns;   // in step with the other side's list
};

// The columns each side is matched on, read off the ON condition: an AND-chain of `A.x = B.y`.
// Anything else is refused out loud — a link nobody can evaluate must not pass as a link that
// removed nothing.
bool ReadLinkKeys(const ibQueryPackageLink& link, std::vector<ibString>& leftCols,
                  std::vector<ibString>& rightCols, ibString& refusal)
{
	if (!link.m_on) {
		refusal = _("a link needs its ON condition before it can reconcile anything");
		return false;
	}
	std::vector<ibQueryAstExprPtr> terms;
	ibQueryFlattenAnd(link.m_on, terms);

	for (const ibQueryAstExprPtr& term : terms) {
		if (!term || term->m_kind != ibQueryAstExprKind::Compare || term->m_cmp != ibQueryCompareOp::Eq
		 || !term->m_lhs || !term->m_rhs
		 || term->m_lhs->m_kind != ibQueryAstExprKind::Column || term->m_rhs->m_kind != ibQueryAstExprKind::Column
		 || term->m_lhs->m_path.size() != 2 || term->m_rhs->m_path.size() != 2) {
			refusal = _("a link is matched on equalities between the two selections' fields "
			            "(Sales.Item = Plan.Item), joined by AND");
			return false;
		}
		const ibString& lq = term->m_lhs->m_path[0];
		const ibString& rq = term->m_rhs->m_path[0];
		if (lq.IsSameAs(link.m_left, false) && rq.IsSameAs(link.m_right, false)) {
			leftCols.push_back(term->m_lhs->m_path[1]);
			rightCols.push_back(term->m_rhs->m_path[1]);
		}
		else if (lq.IsSameAs(link.m_right, false) && rq.IsSameAs(link.m_left, false)) {
			leftCols.push_back(term->m_rhs->m_path[1]);
			rightCols.push_back(term->m_lhs->m_path[1]);
		}
		else {
			refusal = ibString::Format(
				_("this link relates '%s' and '%s', and its condition names something else"),
				link.m_left, link.m_right);
			return false;
		}
	}
	return !leftCols.empty();
}

// One side's cell, by the OUTPUT name the selection published.
ibValue LinkCell(const ibQueryRamTable& rows, long row, const ibString& column)
{
	for (const ibQueryRamColumn& c : rows.Columns())
		if (c.m_name.IsSameAs(column, false))
			return rows.GetCell(row, c.m_id);
	return ibValue();
}

// …and the whole key of a row: the tuple its side is matched by. Compared as VALUES (ibValueSeqHash),
// never as rendered text — two references that display alike are still two references.
std::vector<ibValue> LinkKey(const ibQueryRamTable& rows, long row, const std::vector<ibString>& columns)
{
	std::vector<ibValue> key;
	key.reserve(columns.size());
	for (const ibString& c : columns)
		key.push_back(LinkCell(rows, row, c));
	return key;
}

// Keep the rows whose key is in `wanted`; returns how many were dropped. The schema is rewritten to
// read BY NAME, because what is handed back is now this table and not the source the rows came from.
long KeepMatched(ibQueryLowering::ibQueryPackageResult& side, const ibQueryRamTable& rows,
                 const std::vector<ibString>& keyColumns,
                 const std::unordered_set<std::vector<ibValue>, ibValueSeqHash, ibValueSeqEqual>& wanted)
{
	ibQueryRamTable kept;
	for (const ibQueryRamColumn& c : rows.Columns())
		kept.AddColumn(c.m_id, c.m_name, c.m_type);

	long dropped = 0;
	for (long r = 0; r < rows.RowCount(); ++r) {
		if (wanted.find(LinkKey(rows, r, keyColumns)) == wanted.end()) { ++dropped; continue; }
		const long into = kept.AppendRow();
		for (const ibQueryRamColumn& c : rows.Columns())
			kept.SetCell(into, c.m_id, rows.GetCell(r, c.m_id));
	}

	side.m_result = std::make_unique<ibDataQueryResult>(std::move(kept), nullptr);
	for (ibQueryOutputColumn& oc : side.m_schema) {
		oc.m_alias   = oc.m_name;   // the snapshot is named by the OUTPUT names — read it by them
		oc.m_byAlias = true;
		oc.m_col     = nullptr;
		oc.m_objectPrefix.clear();
	}
	return dropped;
}

// ⭐ A STATEMENT THAT ANSWERS WITH A NUMBER — a link with the rows it removed, a lock with the keys it holds: a result
// of one row and one column, `Count`, so the array of results stays one kind of thing.
void AnswerCount(ibQueryLowering::ibQueryPackageResult& r, long count)
{
	ibQueryRamTable counted;
	counted.AddColumn(1, ibT("Count"), ibTypeDescription());
	counted.SetCell(counted.AppendRow(), 1, ibValue(static_cast<int>(count)));
	r.m_result = std::make_unique<ibDataQueryResult>(std::move(counted), nullptr);

	ibQueryOutputColumn oc;
	oc.m_name = ibT("Count"); oc.m_alias = ibT("Count"); oc.m_byAlias = true;
	r.m_schema.push_back(oc);
}

} // namespace

std::vector<ibQueryLowering::ibQueryPackageResult> ibQueryLowering::ExecutePackage(
	const ibQueryPackage& package, const std::map<ibString, ibValue>& params,
	ibQueryTempDataStore* store)
{
	const ibCastLeafScope castLeaves;   // one query's narrowed fields (ibCastLeafScope) — at every door
	std::vector<ibQueryPackageResult> results;

	// ⭐⭐ EVERY QUERY THE PLATFORM RUNS PASSES HERE, and this is where the technology journal sees
	// it. Not at the script's `Query.Execute()` — that door only knows the ones a person typed. A
	// report builds its query, a dynamic list rebuilds one per page, a LINQ block records one from
	// a lambda, a register reads its totals: none of those was ever a string, and all of them arrive
	// at this function.
	//
	// So the AST is RENDERED BACK to text rather than the source being echoed. What is journalled is
	// then what the engine is about to run — after rewriting, after the settings were folded in —
	// which is the query a person actually needs to see when the answer looks wrong.
	ibJournalInfo(ibT("query"), ibT("run:\n%s"), ibRenderQueryPackage(package));

	// WHO KEEPS THE TABLES ALIVE. Without a store the package owns one for its own run: a single
	// query's temp scope is RAII-bound to ONE execution, so statement 3 would never see what
	// statement 2 left. With a store handed in (a script's TempDataManager), the tables outlive
	// this call and several separate queries share them — the same mechanism, a different holder.
	// So do the locks: a manager holds them, and alone (ExecuteLock).
	//
	// The scope holds a POINTER to the map either way, so entries added mid-package are visible to
	// every statement after them, which IS the batch contract.
	// ⚠ SHARED, NOT A LOCAL. The tables die when the last READER lets go, not when this function
	// returns — the results handed back point at this store's columns and are read afterwards. See
	// ibQueryPackageResult::m_temps for what a stack local cost here.
	const std::shared_ptr<ibQueryTempDataStore> ownStore =
		store != nullptr ? nullptr : std::make_shared<ibQueryTempDataStore>();
	ibQueryTempDataStore& temps = store != nullptr ? *store : *ownStore;
	ibTempSourceScope packageScope(temps.Sources());
	const ibRunLocks runLocks{ temps };   // …but not its locks: the results share the tables only

	// THE RESULTS THIS PACKAGE HAS NAMED so far, by their ONTO name (lower-cased: names in this
	// language are matched without regard to case). A later statement may read one of them, and
	// reading it is what a RESULT LINK is.
	std::map<ibString, ibQuerySelectPtr> named;

	for (const ibQueryAstStatement& statement : package.m_statements) {

		if (statement.IsDrop()) {
			// Releasing EARLY — said out loud instead of left to scope. Dropping a name that was
			// never made is an error, not a shrug: it is either a typo or a statement that was
			// expected to run and did not.
			if (!temps.Drop(statement.m_dropTemp))
				ThrowQueryException(0, 0, ibString::Format(_("temporary table '%s' does not exist"), statement.m_dropTemp));
			ibQueryPackageResult r;
			r.m_dropTemp = statement.m_dropTemp;
			results.push_back(std::move(r));
			continue;
		}

		// ⭐⭐ A LOCK HOLDS WHERE IT STANDS: what is read after it is read under it. It answers with the number of
		// keys it holds, as a link answers with the rows it removed.
		if (statement.IsLock()) {
			ibQueryPackageResult r;
			AnswerCount(r, ExecuteLock(*statement.m_lock, params, temps));
			results.push_back(std::move(r));
			continue;
		}

		// ⭐⭐ A LINK RUNS WHERE IT STANDS. It reconciles two selections this package has already
		// named, in place — see ApplyPackageLink's note — and answers from its own position with the
		// number of rows it removed, exactly as an INTO answers with the number it wrote.
		if (statement.IsLink()) {
			ibQueryPackageResult r;

			// ⭐⭐ THE WHOLE SECTION RUNS HERE, not one relation of it. A chain is written with its
			// head said once (`LINK Sales LEFT JOIN Plan ON … JOIN Stock ON …`) and therefore stands
			// in ONE place in the package's sequence — so the statement covers every relation
			// sharing that head, and answers with the total it removed.
			//
			// 🛑 One statement per RELATION was the first shape, and it made the number of
			// statements depend on how many JOINs a section happened to carry — invisible in the
			// text, and it left the second relation of a chain with nobody to execute it once the
			// statement became the section's (2026-09-04).
			const std::size_t firstLink = static_cast<std::size_t>(statement.m_linkIndex);
			const ibString sectionHead = package.m_links[firstLink].m_left;

			long removedInSection = 0;

			for (std::size_t li = firstLink; li < package.m_links.size(); ++li) {

			const ibQueryPackageLink& link = package.m_links[li];
			if (!link.m_left.IsSameAs(sectionHead, false))
				break;

			auto findNamed = [&results](const ibString& name) -> ibQueryPackageResult* {
				for (ibQueryPackageResult& done : results)
					if (!done.m_name.IsEmpty() && done.m_name.IsSameAs(name, false) && done.m_result)
						return &done;
				return nullptr;
			};
			ibQueryPackageResult* left  = findNamed(link.m_left);
			ibQueryPackageResult* right = findNamed(link.m_right);

			// ⚠ SAID, NOT SHRUGGED: a link naming a selection that has not run (or was never named)
			// is a mistake in the text, and answering "removed nothing" would hide it.
			if (left == nullptr || right == nullptr)
				ThrowQueryException(0, 0, ibString::Format(
					_("the link names '%s' and '%s'; a link reconciles selections this package NAMED with "
					  "ONTO, and they must be written before it"), link.m_left, link.m_right));

			std::vector<ibString> leftCols, rightCols;
			ibString refusal;
			if (!ReadLinkKeys(link, leftCols, rightCols, refusal))
				ThrowQueryException(0, 0, refusal);

			ibQueryRamTable leftRows  = DrainIntoSnapshot(*left->m_result,  left->m_schema);
			ibQueryRamTable rightRows = DrainIntoSnapshot(*right->m_result, right->m_schema);

			std::unordered_set<std::vector<ibValue>, ibValueSeqHash, ibValueSeqEqual> leftKeys, rightKeys;
			for (long r0 = 0; r0 < leftRows.RowCount(); ++r0)
				leftKeys.insert(LinkKey(leftRows, r0, leftCols));
			for (long r0 = 0; r0 < rightRows.RowCount(); ++r0)
				rightKeys.insert(LinkKey(rightRows, r0, rightCols));

			// Which side the kind cleans — read as any join is read.
			const bool cleanLeft  = link.m_kind == ibQueryJoinKindAst::Inner || link.m_kind == ibQueryJoinKindAst::Right;
			const bool cleanRight = link.m_kind == ibQueryJoinKindAst::Inner || link.m_kind == ibQueryJoinKindAst::Left;

			long removed = 0;
			removed += cleanLeft  ? KeepMatched(*left,  leftRows,  leftCols,  rightKeys)
			                      : KeepMatched(*left,  leftRows,  leftCols,  leftKeys);
			removed += cleanRight ? KeepMatched(*right, rightRows, rightCols, leftKeys)
			                      : KeepMatched(*right, rightRows, rightCols, rightKeys);

			removedInSection += removed;

			ibJournalInfo(ibT("query"), ibT("link %s <-> %s: %ld row(s) removed"),
			              link.m_left, link.m_right, removed);
			}

			// ⭐ THE SECTION'S OWN ANSWER: how many rows this link removed, in total, from the
			// selections it reconciled (Max, 2026-09-04: *"a link returns either Undefined, or how
			// many rows it filtered out"*).
			AnswerCount(r, removedInSection);
			results.push_back(std::move(r));
			continue;
		}

		if (!statement.m_select)
			continue;

		// ⭐⭐ QUERY RESULT LINKS (Max, 2026-08-21).
		//
		// A statement may READ a result an earlier statement named with ONTO: `FROM Sales AS S INNER
		// JOIN Plan AS P ON …`. The name is resolved HERE, by putting that statement's own select in
		// as a SUBQUERY — so the link becomes an ordinary join and the whole thing goes to the DBMS
		// as ONE query. Nothing is materialised and nothing comes back to us in between.
		//
		// This is what replaces the "data sets + links between sets" machinery other composition
		// systems grow: there are statements, their results have names, and a link is a join.
		//
		// ⚠ NOT the same as INTO. INTO makes a table (and hands back a row count); a named result
		// stays a result.
		//
		// ⭐⭐ AND THE NAME IS RESOLVED BY THE LOWERING, NOT SUBSTITUTED HERE. It used to be
		// substituted here — the named statement's AST cloned into the reader's FROM as a nested
		// source — and that road has ONE execution model: a nested source is computed in RAM
		// (ibSubqueryQueryable vends the computed provider), so the rows came back to us and the join happened
		// here. Which road to take depends on what the ENGINE can do (`WITH`) and on what the named
		// query IS, and both are things only the lowering knows. So the names travel to it in a
		// scope, exactly as transient sources do, and it decides per source (ResolveFrom):
		// declare it to the server, or take its rows.
		ibNamedResultScope namedScope(named);

		// ⚠ A STATEMENT IS LEFT EXACTLY AS IT WAS WRITTEN. A package statement PREPARES a selection;
		// grafting another statement's source into it — which one build of this did — mixes two
		// prepared selections into one query nobody wrote (Max, 2026-08-21, on seeing it). What the
		// links mean is assembled AFTER the statements, as the package's FINAL query (below).
		const ibQuerySelect& ast = *statement.m_select;
		CheckIndexNamesOutputs(ast);   // before a row is read

		ibQueryPackageResult r;
		r.m_hasTotals = ast.m_hasTotals;
		// ONTO — the name this statement gave its result. Carried out with the result so a caller
		// asks by name; an INTO statement never has one (the parser refuses the pair).
		r.m_name = ast.m_ontoName;
		std::vector<ibQueryOutputColumn> schema;
		// ⭐⭐ WITH THE ROWS UNDER THE HEADINGS — always, on this road. A TOTALS result is levels ABOVE
		// data, and the data is the bottom of it: three `BY` levels over a catalogue give four rows
		// per item, the last one being the item itself (Max, 2026-08-22, on a measured result: 284
		// items x 4 = 1136 rows). Without this the deepest heading had nothing under it and a walk
		// that descended to the bottom found an empty selection.
		//
		// The COMPOSER asks per output (it knows whether that output prints rows); a hand-written
		// query has nobody to ask, and its author, having named the levels, means the rows they stand
		// over. Defaulting the other way made the same query text mean two different trees depending
		// on which door it came through.
		//
		// ⚠ THE PRICE, PAID KNOWINGLY: details and the server-side fold are exclusive — `GROUP BY
		// ROLLUP` returns aggregated rows and no detail to hang — so a scripted TOTALS folds in RAM.
		// That is the same road it takes today anyway (Firebird has no ROLLUP), and the big reports
		// go through the composer, which still chooses.
		ibDataQueryResult read = ast.m_hasTotals
			? ExecuteTotals(ast, params, schema, ibReadPageRequest{}, nullptr, /*withDetails*/true)
			: Execute(ast, params, schema);

		// ⚠⚠ REGISTERED AFTER ITS OWN READ, and that is not a detail. The name travels to the
		// lowering in a scope now (ibNamedResultScope), and the lowering RESOLVES a bare source
		// against it — so a name visible while its own statement is being lowered means
		// `SELECT … FROM Sales … ONTO Sales` resolves to itself, and the resolution recurses without
		// end. A statement cannot read the result it is producing; registering afterwards is what
		// says so, and the statements below still see it — they are lowered later.
		//
		// (The temp-table road has always carried the same guard, in its own words: a temp source is
		// resolved as of its MAKER, which is what stops one resolving through itself.)
		// ⚠⚠ AND A NAME IS DECLARED ONCE. Overwriting silently is not a tidier answer: with two
		// statements naming the same result, a reader gets whichever came last, and a package can
		// name a CYCLE (`… ONTO A; … FROM A ONTO B; … FROM B ONTO A`) whose resolution calls itself
		// until the stack ends — a crash, not an error message. The window checks uniqueness as a
		// name is typed; text written by hand and packages built by script come in through here.
		if (!ast.m_ontoName.IsEmpty() && !named.emplace(ast.m_ontoName.Lower(), AsNamedResult(statement.m_select, params)).second)
			ThrowQueryException(0, 0, ibString::Format(
				_("two statements of this package name their result '%s'"), ast.m_ontoName));

		if (ast.m_intoTemp.IsEmpty()) {
			r.m_result = std::make_unique<ibDataQueryResult>(std::move(read));
			r.m_schema = std::move(schema);
			results.push_back(std::move(r));
			continue;
		}

		// INTO — the rows go into the store under that name, and what comes back is their COUNT.
		// A name declared twice is a mistake worth naming: the second statement would otherwise
		// silently shadow the first and the reader could not tell which one was read afterwards.
		// (With a shared store the clash can also be against a table an EARLIER query left, which
		// is the same mistake seen from further away.)
		if (temps.Has(ast.m_intoTemp))
			ThrowQueryException(0, 0, _("'%s' already names a temporary table"), ast.m_intoTemp);

		ibQueryRamTable snapshot = DrainIntoSnapshot(read, schema);
		r.m_rowCount = snapshot.RowCount();
		r.m_intoTemp = ast.m_intoTemp;

		// INDEX BY — the columns the store builds a lookup over, named as the OUTPUT names, because
		// that is what the later statements select by. A name the projection did not produce was
		// refused before the read (CheckIndexNamesOutputs).
		std::vector<ibString> indexed;
		for (const ibQueryAstExprPtr& column : ast.m_indexBy)
			if (column && !column->m_path.empty())
				indexed.push_back(column->m_path.back());

		temps.Put(ast.m_intoTemp, std::move(snapshot), indexed, ibSourceMetaDataScope::Get());   // its references are the query's application's

		// WHAT A CREATE-TEMP STATEMENT HANDS BACK: a RESULT of one column and one row, holding the
		// number of records placed in the table — not a bare number.
		//
		// The difference is the caller's. A package's results come back as an array addressed by
		// position, and if one element were a number while the rest are results, every consumer
		// would need a branch to walk it: `Results[i].Select()` has to work for every i. So the
		// count is a one-by-one result, and the array is uniform in KIND. (A drop yields the
		// UNDEFINED value for the same reason seen from the other side: it is a position with no
		// result, and saying so with an empty value is what "no result" IS.)
		{
			ibQueryRamTable counted;
			auto column = std::make_shared<ibSyntheticScalarColumn>(
				ibT("Count"), 0, ibBackendColumnRawDB::RawType::Number);
			counted.AddColumn(column->GetColumnId(), ibT("Count"), ibTypeDescription());
			const long row = counted.AppendRow();
			counted.SetCell(row, column->GetColumnId(), ibValue(static_cast<signed int>(r.m_rowCount)));

			ibQueryOutputColumn oc;
			oc.m_name = ibT("Count");
			oc.m_col  = column;   // the schema travels with the selection — the column must outlive both

			r.m_schema.push_back(std::move(oc));
			r.m_result = std::make_unique<ibDataQueryResult>(std::move(counted), nullptr);
		}

		results.push_back(std::move(r));
	}

	// ⭐⭐ THE FINAL QUERY, ASSEMBLED FROM THE LINKS — and it is the ONLY place two selections meet.
	//
	// Max, 2026-08-21: the statements PREPARE the selections and know nothing about each other; at
	// the end you say how they join, two ready tables are related, and the value goes on. So nothing
	// is grafted into a statement and nothing is materialised: the package's last act is a query
	// whose sources ARE the named selections, joined exactly as the links say.
	//
	// The names resolve through the scope below — declared to the server as `WITH` where the engine
	// reads a named query, read as rows where it does not (ResolveFrom decides). Either way no
	// temporary table is made for a selection, named or otherwise.
	if (!package.m_links.empty() && !named.empty()) {
		ibNamedResultScope namedScope(named);

		// WHERE EACH SELECTION STANDS — worked out by the placer, which is also what the COMPOSER
		// asks when it writes its settings over a linked package. One answer to one question.
		std::vector<ibString> declared;
		for (const auto& entry : named)
			declared.push_back(entry.first);
		ibQueryRewrite::ibQueryFromTree tree;
		try { tree = ibQueryRewrite::PlacePackageLinks(package.m_links, declared); }
		catch (const ibQueryRefusal& refusal) { ibBackendQuerySyntaxException::Raise(refusal); }

		auto asSource = [](const ibString& name) {
			ibQuerySource source;
			source.m_name.push_back(name);
			// NAMED BY ITS OWN NAME, because that is what a link's condition qualifies its fields
			// with (`T1.Ref = T2.Ref`); any other alias would leave the condition naming a source
			// this query does not have.
			source.m_alias = name;
			return source;
		};

		ibQuerySelect final;
		std::vector<ibString> present;

		if (!tree.m_head.IsEmpty()) {
			final.m_from = asSource(tree.m_head);
			present.push_back(tree.m_head);
			for (const ibQueryRewrite::ibQueryJoinStep& step : tree.m_steps) {
				ibQueryAstJoin join;
				join.m_source = asSource(step.m_name);
				join.m_kind   = step.m_kind;
				// SHARED, not copied: the lowering rewrites a deep clone of whatever it is given, so
				// nothing downstream can reach back into the author's link.
				join.m_on     = step.m_on;
				final.m_joins.push_back(std::move(join));
				present.push_back(step.m_name);
			}
		}

		// ⭐ WHAT THE FINAL QUERY SELECTS — every selection's fields, each under ITS OWN NAME.
		//
		// `SELECT *` over two joined selections publishes both sides' columns under their bare names,
		// so two `Partner` columns answer to one name and a read by name lands on whichever came
		// first — the right-hand key silently reading the left-hand value. Qualifying by the
		// selection is what the author already writes in the link's condition (`Sales.Partner`), so
		// it is the same vocabulary and not a new one.
		// The names come from the SELECTS THEMSELVES — the statements that produced them are right
		// here, and what a select publishes is what its projections are called. No constructor model
		// is asked: that is the window's view of a query, and this is the engine running one.
		bool everyNameKnown = true;
		for (const ibString& name : present) {
			const auto found = named.find(name.Lower());
			const ibQuerySelectPtr source = found != named.end() ? found->second : nullptr;
			if (source == nullptr || source->m_selectAll || source->m_projections.empty()
			    || std::any_of(source->m_projections.begin(), source->m_projections.end(),
			                   [](const ibQueryProjection& p) { return p.m_star; })) {
				everyNameKnown = false;   // `SELECT *` or `T.*` inside — its fields are not named here
				break;
			}
			int index = 0;
			for (const ibQueryProjection& projection : source->m_projections) {
				if (projection.m_star || !projection.m_expr)
					continue;
				const ibString field = OutputNameFor(*source, projection, index++);
				if (field.IsEmpty())
					continue;
				ibQueryProjection qualified;
				qualified.m_expr  = ibQueryColumnFromPath(name + ibT(".") + field);
				qualified.m_alias = name + ibT("_") + field;
				final.m_projections.push_back(std::move(qualified));
			}
		}
		// ⚠ ALL OR NOTHING. A half-qualified list would publish one side by name and the other not at
		// all; the star is the honest fallback when a selection does not name its own fields, and the
		// duplicate-name hazard is then the author's own `SELECT *`, visible in their text.
		if (!everyNameKnown) {
			final.m_projections.clear();
			final.m_selectAll = true;
		}

		// ⛔ AND NO THIRD TABLE IS PRODUCED HERE ANY MORE.
		//
		// This road used to append a FINAL result — the query assembled from the links — and that was
		// the wrong shape twice over. It answered a position no statement was written at, in an array
		// whose whole contract is "one entry per statement"; and it left the named selections exactly
		// as they were, so the author saw their own two results unchanged beside a third they had not
		// asked for (Max, 2026-09-04: *"it is more logical to work with the ones that exist than to
		// pile on something new"* — and the link "returns the number of rows it changed").
		//
		// A LINK is a STEP now (see the statement branch above): it reconciles the two selections in
		// place and answers with what it removed. The tree built here is still worth building — the
		// composer and the constructor ask for exactly this placement (PlacePackageLinks) — so the
		// walk above stays and only the extra result is gone.
	}

	// ⭐ AND EVERY RESULT TAKES A SHARE OF THE TABLES IT READS FROM — stated ONCE, here, rather than
	// at each of the four places a result is built: a share that has to be remembered per branch is
	// a share the next branch forgets. Null store = a caller's TempDataManager owns them already.
	if (ownStore)
		for (ibQueryPackageResult& r : results)
			r.m_temps = ownStore;

	return results;
}
