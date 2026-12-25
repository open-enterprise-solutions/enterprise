////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : L2-2 — materialization renderer (derived-state triggers + view)
////////////////////////////////////////////////////////////////////////////

#include "databaseMaterializeBuilder.h"

#include "backend/databaseLayer/databaseLayerException.h"   // ibBackendDatabaseException — a period the engine cannot cut
#include "backend/query/queryException.h"   // ibBackendQueryException — a bundle that will not install is OURS
#include "databaseQueryBuilder.h"           // ibRenderOverClause — the OVER (…) spelling is L2-1's, shared, not copied here
#include "databaseErrorCodes.h"   // DATABASE_LAYER_QUERY_RESULT_ERROR — a failed CREATE is real
#include "databaseResultSet.h"    // the existence probe reads a row
#include "preparedStatement.h"    // the shard fold binds its slice's period

#include <algorithm>   // std::find — the columns both halves of a cut carry, each named once
#include <optional>    // a run of days open at either end (InStoredUnits)

namespace {

// ---------------------------------------------------------------------------
// Template filling. The dictionaries use NAMED placeholders rather than printf
// order — a name survives being reordered by a dialect, which is the whole
// reason Firebird can put {table} before {timing} without the renderer knowing.
// ---------------------------------------------------------------------------

ibString Fill(ibString tpl, const ibString& key, const ibString& value)
{
	tpl.Replace(ibT("{") + key + ibT("}"), value);
	return tpl;
}

// Every `{binary:<hex>}` in a guard, spelled as the engine writes a byte string (m_binaryLiteralTemplate).
ibString FillBinaryLiterals(ibString text, const ibDialectDictionary& dialect)
{
	static const ibString open = ibT("{binary:");
	for (size_t at = text.find(open); at != ibString::npos; at = text.find(open)) {
		const size_t close = text.find(ibT('}'), at);
		if (close == ibString::npos)
			break;
		const ibString hex = text.Mid(at + open.length(), close - at - open.length());
		text = text.Left(at) + Fill(dialect.m_binaryLiteralTemplate, ibT("hex"), hex) + text.Mid(close + 1);
	}
	return text;
}

ibString Join(const std::vector<ibString>& items, const ibString& sep)
{
	ibString out;
	for (size_t i = 0; i < items.size(); i++) {
		if (i != 0) out += sep;
		out += items[i];
	}
	return out;
}

// The suffix a period PROJECTION column carries. Fixed spellings: they become column names on a
// view that scripts and reports address by name, so they are API.
const ibChar* UnitSuffix(ibTotalsPeriod unit)
{
	switch (unit) {
		case ibTotalsPeriod::Second:   return ibT("Second");
		case ibTotalsPeriod::Minute:   return ibT("Minute");
		case ibTotalsPeriod::Hour:     return ibT("Hour");
		case ibTotalsPeriod::Day:      return ibT("Day");
		case ibTotalsPeriod::Week:     return ibT("Week");
		case ibTotalsPeriod::TenDays:  return ibT("TenDays");
		case ibTotalsPeriod::Month:    return ibT("Month");
		case ibTotalsPeriod::Quarter:  return ibT("Quarter");
		case ibTotalsPeriod::HalfYear: return ibT("HalfYear");
		case ibTotalsPeriod::Year:     return ibT("Year");
	}
	return ibT("");
}

// Every unit in COARSENING order — the enum's own contract, restated once so the projection walk
// and the derivability check read the same list.
const ibTotalsPeriod g_units[] = {
	ibTotalsPeriod::Second,  ibTotalsPeriod::Minute,  ibTotalsPeriod::Hour,
	ibTotalsPeriod::Day,     ibTotalsPeriod::Week,    ibTotalsPeriod::TenDays,
	ibTotalsPeriod::Month,   ibTotalsPeriod::Quarter, ibTotalsPeriod::HalfYear,
	ibTotalsPeriod::Year,
};

// Truncate through the QUERY dictionary's map — the same map L2-1 spells an
// ibQueryExprKind::PeriodTrunc node through. One definition of "start of the month" per engine,
// shared by the trigger that keys rows and the view that projects columns, so the two cannot
// drift apart by construction rather than by two authors agreeing.
//
// Throws when the engine has no form for the unit: falling back to a neighbouring unit, or
// leaving the value untruncated, yields a wrong grouping key that still runs, still commits, and
// reconciles to nothing months later.
ibString Truncate(const ibDialectDictionary& dialect, ibTotalsPeriod unit, const ibString& expr)
{
	const auto it = dialect.m_periodTrunc.find(unit);
	if (it == dialect.m_periodTrunc.end())
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
			_("The database engine cannot truncate a period to '%s'"), UnitSuffix(unit)));
	return Fill(it->second, ibT("expr"), expr);
}

// ⭐⭐ WHAT IDENTIFIES A DERIVED ROW — the column and the value it is filled from, as ONE list.
//
// Two currencies for one list. `rowAlias` non-empty reads the values off the MOVEMENT row: that is the
// trigger, where the period is a truncation of the movement's own instant and the shard is an
// expression over the connection. Empty reads them off the derived TABLE, where both are already
// stored — which is what the digest fill after a rebuild needs.
//
// They walk one function because the digest below is an identity only while both walk the same parts
// in the same order. Two copies of this list would compile, run, and hash the same row two ways.
//
// `unit` is the row's unit: the period is truncated by it, and a table that keeps several says it in its
// unit column — a day and the month it opens share a period, and only that column tells their rows apart.
std::vector<std::pair<ibString, ibString>> KeyColumnValues(const ibMaterializeSpec& spec,
                                                           const ibMaterializationDialect& mat,
                                                           const ibDialectDictionary& dialect,
                                                           const ibString& rowAlias,
                                                           ibTotalsPeriod unit,
                                                           unsigned int shards)
{
	const bool overRow = !rowAlias.IsEmpty();
	std::vector<std::pair<ibString, ibString>> out;

	if (!spec.m_periodColumn.IsEmpty()) {
		out.push_back({ spec.m_periodColumn, overRow
			? Truncate(dialect, unit, Fill(spec.m_periodSourceExpr, ibT("row"), rowAlias))
			: spec.m_periodColumn });
	}
	if (!spec.m_periodUnitColumn.IsEmpty()) {
		out.push_back({ spec.m_periodUnitColumn, overRow
			? ibString::Format(ibT("%i"), static_cast<int>(unit))
			: spec.m_periodUnitColumn });
	}
	for (const ibString& k : spec.m_keyColumns)
		out.push_back({ k, overRow ? (rowAlias + ibT(".") + k) : k });

	if (shards > 1) {
		ibString shardExpr = Fill(mat.m_shardExprTemplate, ibT("conn"), mat.m_connectionIdExpr);
		shardExpr = Fill(shardExpr, ibT("n"), ibString::Format(ibT("%u"), shards));
		out.push_back({ ShardColumnName(), overRow ? shardExpr : ibString(ShardColumnName()) });
	}
	return out;
}

// The digest of that list — empty unless this table carries its identity in one field
// (ibKeyNeedsHash). Each part is hashed BEFORE the parts are joined: a key field may be a binary
// reference key or an unbounded string, and casting either into text to join it is a character-set
// error or a silent truncation, while a hashed part is fixed-width ASCII whatever it holds.
ibString RenderKeyHash(const ibMaterializeSpec& spec, const ibMaterializationDialect& mat,
                       const ibDialectDictionary& dialect, const ibString& rowAlias, ibTotalsPeriod unit,
                       unsigned int shards)
{
	if (spec.m_keyHashColumn.IsEmpty() || mat.m_keyHashDigest.IsEmpty())
		return ibEmptyString;

	// A dialect may open the digest with the row's {unit} and {period} (Firebird does, and says why); either is absent
	// from a table that does not keep it.
	ibString period = ibT("NULL"), unitOf = ibT("0");
	std::vector<ibString> parts;
	for (const auto& keyColumn : KeyColumnValues(spec, mat, dialect, rowAlias, unit, shards)) {
		parts.push_back(Fill(mat.m_keyHashItem, ibT("value"), keyColumn.second));
		if (keyColumn.first == spec.m_periodColumn)
			period = keyColumn.second;
		else if (keyColumn.first == spec.m_periodUnitColumn)
			unitOf = keyColumn.second;
	}
	ibString digest = Fill(mat.m_keyHashDigest, ibT("expr"), Join(parts, mat.m_keyHashJoin));
	digest = Fill(digest, ibT("period"), period);
	return Fill(digest, ibT("unit"), unitOf);
}

// ---------------------------------------------------------------------------
// One delta statement: "accumulate this movement into the row for its key".
//
// `rowAlias` is NEW or OLD; `negate` flips the contribution's sign. That pair is what lets ONE
// declaration serve all three events: insert adds the value over NEW, delete adds the NEGATED
// value over OLD, update does both in sequence. The accumulate itself is ALWAYS '+' — the sign
// rides in the VALUE, never in the operator — so no engine needs a second template and a delete
// cannot accidentally be emitted as a replace.
//
// `unit` picks the row of ONE stored unit; a table that keeps several takes one statement per unit.
// ---------------------------------------------------------------------------
ibString RenderDelta(const ibMaterializeSpec& spec,
                     const ibMaterializationDialect& mat,
                     const ibDialectDictionary& dialect,
                     const ibString& rowAlias,
                     bool negate,
                     ibTotalsPeriod unit,
                     unsigned int shards)
{
	auto overRow = [&](ibString e) { return Fill(std::move(e), ibT("row"), rowAlias); };

	std::vector<ibString> columns, values, keyNames, keyMatch, update, selectItems;

	// --- key columns ---
	for (const auto& keyColumn : KeyColumnValues(spec, mat, dialect, rowAlias, unit, shards)) {
		columns.push_back(keyColumn.first);
		values.push_back(keyColumn.second);
		keyNames.push_back(keyColumn.first);
	}

	// ⭐⭐ THE KEY'S IDENTITY IN ONE FIELD — declared only where an index cannot hold the key itself
	// (ibKeyNeedsHash), and digested from the very expressions the key columns are filled with, so the
	// stored digest and the stored key cannot describe different rows.
	//
	// It joins {columns} / {values} and NOT {keyNames}: the match goes on comparing the key columns
	// (exact), and the digest only carries the UNIQUE index. It is also absent from {update} — a
	// matched row keeps the key it was inserted with, so its digest is already right, and re-deriving
	// one on every movement would be work with no answer to give.
	const ibString keyHashValue = RenderKeyHash(spec, mat, dialect, rowAlias, unit, shards);
	if (!keyHashValue.IsEmpty()) {
		columns.push_back(spec.m_keyHashColumn);
		values.push_back(keyHashValue);
	}

	// --- accumulating columns ---
	const ibString target = Fill(mat.m_deltaTargetAlias, ibT("table"), spec.m_table);
	const ibString source = mat.m_deltaSourceAlias;

	for (const ibMaterializeDelta& d : spec.m_deltas) {
		// NULL-SAFE ON THE SOURCE: a movement written before its figure existed holds NULL there, and a NULL
		// delta inserted as a new row's figure makes that row absorb every later addition (m_deltaUpdateItem).
		ibString value = ibT("COALESCE(") + overRow(d.m_valueExpr) + ibT(", 0)");
		if (negate)
			value = ibT("-(") + value + ibT(")");
		columns.push_back(d.m_column);
		values.push_back(value);

		ibString item = Fill(mat.m_deltaUpdateItem, ibT("col"), d.m_column);
		item = Fill(item, ibT("target"), target);
		item = Fill(item, ibT("source"), source);
		update.push_back(item);
	}

	// (THE DIGEST IS NOT MATCHED ON. Leading the `ON`, so the MERGE would probe the unique index once rather than
	// walk the rows sharing the key's head on `_KL`, it made the ledger's debit insert slower: 1.1–1.3 ms → 1.9 ms
	// a movement, 100 receipts at 36 000 documents, two runs each (fb_load_1118, 2026-11-19). Why is not known —
	// the trigger's plan was not read. load-million-rows.md § 17.)
	for (const ibString& k : keyNames) {
		ibString item = Fill(mat.m_deltaKeyMatchItem, ibT("col"), k);
		item = Fill(item, ibT("target"), target);
		item = Fill(item, ibT("source"), source);
		keyMatch.push_back(item);
	}

	for (size_t i = 0; i < columns.size(); i++)
		selectItems.push_back(values[i] + ibT(" AS ") + columns[i]);

	// A guarded delta is a SELECT with a WHERE, and a source-less SELECT cannot carry one on every
	// engine — hence the dummy relation, whose spelling already lives in the query dictionary
	// (RDB$DATABASE / DUAL) and is therefore not restated in the materialization one.
	const ibString guard = FillBinaryLiterals(overRow(spec.m_guard), dialect);
	ibString from, where;
	if (!dialect.m_selectFromDual.IsEmpty())
		from = ibT(" FROM ") + dialect.m_selectFromDual;
	if (!guard.IsEmpty())
		where = ibT(" WHERE ") + guard;

	ibString sourceRel;
	if (!mat.m_deltaSourceTemplate.IsEmpty()) {
		sourceRel = Fill(mat.m_deltaSourceTemplate, ibT("selectItems"), Join(selectItems, ibT(", ")));
		sourceRel = Fill(sourceRel, ibT("from"),  from);
		sourceRel = Fill(sourceRel, ibT("where"), where);
	}

	ibString sql = mat.m_deltaUpsertTemplate;
	sql = Fill(sql, ibT("table"),     spec.m_table);
	sql = Fill(sql, ibT("columns"),   Join(columns, ibT(", ")));
	sql = Fill(sql, ibT("values"),    Join(values, ibT(", ")));
	// {keys} is the CONFLICT TARGET, and a conflict target has to name an existing unique index. Where
	// the key's uniqueness moved into the digest column, that is the index there is — so the engines
	// that spell ON CONFLICT (<columns>) name it, and the ones that match by their own ON clause
	// (Firebird's MERGE) never look at this placeholder at all.
	sql = Fill(sql, ibT("keys"),      keyHashValue.IsEmpty() ? Join(keyNames, ibT(", ")) : spec.m_keyHashColumn);
	sql = Fill(sql, ibT("update"),    Join(update, ibT(", ")));
	sql = Fill(sql, ibT("keyMatch"),  Join(keyMatch, ibT(" AND ")));
	sql = Fill(sql, ibT("sourceRel"), sourceRel);
	sql = Fill(sql, ibT("target"),    target);
	sql = Fill(sql, ibT("source"),    source);
	sql = Fill(sql, ibT("from"),      from);
	sql = Fill(sql, ibT("where"),     where);
	return sql;
}

// One trigger: shell (+ a separate function object where the engine needs one) around a body of
// N delta statements. N, not one: a single movement can feed SEVERAL derived tables — an
// accounting line carries a debit side and a credit side, each accumulating into its own totals —
// and all of them land inside the one transaction that wrote the movement.
void RenderTrigger(ibMaterializeSql& out,
                   const ibMaterializationDialect& mat,
                   const ibString& name,
                   const ibString& sourceTable,
                   const ibString& timing,
                   const std::vector<ibString>& statements)
{
	ibString body;
	for (const ibString& s : statements)
		body += s + mat.m_bodyStatementTerminator;

	ibString functionName;
	if (!mat.m_functionShellTemplate.IsEmpty()) {
		functionName = ibT("fn_") + name;
		ibString fn = Fill(mat.m_functionShellTemplate, ibT("name"), functionName);
		fn = Fill(fn, ibT("body"), body);
		out.AddCreate(fn);
	}

	ibString sql = Fill(mat.m_triggerShellTemplate, ibT("name"), name);
	sql = Fill(sql, ibT("table"),    sourceTable);
	sql = Fill(sql, ibT("timing"),   timing);
	sql = Fill(sql, ibT("body"),     body);
	sql = Fill(sql, ibT("function"), functionName);
	out.AddCreate(sql);
}

// The READ view — a THIN projection of the derived table, never a re-aggregation of the source.
// Thinness is load-bearing: a thin view co-locates and stays an index lookup, while a view that
// re-aggregated the movements would JOIN just as well and recompute on every read, leaving the
// scale ceiling exactly where it was. JOINability comes from the table shape; speed comes from
// the trigger-maintained table underneath. Two separable properties, and the view needs both.
//
// Its extra columns are the period PROJECTIONS — every unit coarser than the stored one — so a
// consumer groups by month or quarter inside one query without a second source. A split table
// additionally folds its shards here (SUM + GROUP BY), which is what keeps the split invisible:
// nothing upstream can tell a split table from a plain one.
// A resource column as the view reads it. SPLIT totals spread one logical key over N rows, so every
// read of a split table is a SUM over its shards — and that is the only place the split is visible.
// Above the view nothing can tell a split table from a plain one, which is what makes the split a
// storage decision rather than a schema one.
ibString Fold(const ibString& column, bool collapsing)
{
	return collapsing ? (ibT("SUM(") + column + ibT(")")) : column;
}

// The period column plus every COARSER unit as its own projection, so one query can group by month
// or quarter without a second source. Finer than stored is absent by construction — that
// information does not exist, and a column silently repeating the month under the name "day" would
// be worse than its absence.
void AppendPeriodColumns(const ibMaterializeSpec& spec, const ibDialectDictionary& dialect,
                         std::vector<ibString>& select, std::vector<ibString>& groupBy,
                         const ibString& periodExpr = ibEmptyString)
{
	if (spec.m_periodColumn.IsEmpty())
		return;

	// The period reads differently per ARM: a stored row carries it in its own column, a movement
	// carries the raw instant. Everything else -- the projections, their names, the grouping -- is
	// the same sentence over whichever expression that is, which is why the arm passes it in rather
	// than each arm growing its own copy of this walk.
	const ibString base = periodExpr.IsEmpty() ? spec.m_periodColumn : periodExpr;

	select.push_back(base + (periodExpr.IsEmpty() ? ibString() : (ibT(" AS ") + spec.m_periodColumn)));
	groupBy.push_back(base);
	for (const ibTotalsPeriod unit : g_units) {
		if (unit <= spec.m_periodUnits.front())
			continue;
		const ibString expr = Truncate(dialect, unit, base);
		select.push_back(expr + ibT(" AS ") + spec.m_periodColumn + ibT("_") + UnitSuffix(unit));
		groupBy.push_back(expr);
	}
}

// ---------------------------------------------------------------------------
// The movement arm of a union view: every movement, as the contribution it makes.
//
// It is rendered from `spec.m_deltas` -- the very expressions the trigger accumulates through -- so
// a movement counted here and the same movement counted into the totals are the same arithmetic by
// construction, not by two files agreeing. Nothing in this function knows what the figures mean.
//
// The period is the RAW instant rather than a truncation: that is the whole reason this arm exists.
// The stored arm answers down to the grain; below it, only a movement knows when it happened.
// ---------------------------------------------------------------------------
ibString RenderMovementArm(const ibMaterializeSpec& spec,
                           const ibMaterializeView& view,
                           const ibDialectDictionary& dialect)
{
	auto overRow = [&](ibString e) { return Fill(std::move(e), ibT("row"), spec.m_source); };

	// What a movement contributes to a stored column -- looked up, never re-derived. A column with
	// no delta contributes nothing, which is the honest answer for a scaffold column.
	auto contribution = [&](const ibString& column) -> ibString {
		for (const ibMaterializeDelta& d : spec.m_deltas)
			if (d.m_column == column)
				return ibT("(") + overRow(d.m_valueExpr) + ibT(")");
		return ibT("0");
	};

	std::vector<ibString> select, unusedGroupBy;
	if (view.m_withPeriod)
		AppendPeriodColumns(spec, dialect, select, unusedGroupBy, overRow(spec.m_periodSourceExpr));
	for (const ibString& k : spec.m_keyColumns)
		select.push_back(spec.m_source + ibT(".") + k);

	for (const ibMaterializeViewColumn& c : view.m_columns) {
		const ibString a = contribution(c.m_columnA);
		const ibString b = c.m_columnB.IsEmpty() ? ibString() : contribution(c.m_columnB);
		const ibString diff = b.IsEmpty() ? a : (ibT("(") + a + ibT(" - ") + b + ibT(")"));

		// ⚠ A RUNNING FORM HAS NO MEANING ON THIS ARM. A running sum is defined over the ordered
		// stored rows; a movement is one row of the tail. A view that needs both is two views.
		select.push_back(diff + ibT(" AS ") + c.m_alias);
	}

	for (const auto& c : view.m_movementColumns)
		select.push_back(spec.m_source + ibT(".") + c.first);

	// The SAME guard the trigger accumulates under. The stored arm holds only what was in force
	// (the trigger saw to that); the movement arm has to apply the condition itself, or the tail
	// would add rows the totals below it deliberately never counted.
	ibString body = ibT("SELECT ") + Join(select, ibT(", ")) + ibT(" FROM ") + spec.m_source;
	if (!spec.m_guard.IsEmpty())
		body += ibT(" WHERE ") + FillBinaryLiterals(overRow(spec.m_guard), dialect);

	return body;
}

// ---------------------------------------------------------------------------
// ONE view renderer, driven entirely by the caller's description.
//
// It composes PRIMITIVES — a shard fold, a difference, a running sum — and never learns what they
// add up to. "Balance", "turnover", "opening" are metadata's words; an accounting register will
// compose the same primitives into debit / credit turnovers and per-dimension breakdowns without
// this file gaining a line. That independence is the requirement: level 2 must not know which
// tables exist above it.
// ---------------------------------------------------------------------------
ibString RenderView(const ibMaterializeSpec& spec,
                    const ibMaterializeView& view,
                    const ibMaterializationDialect& mat,
                    const ibDialectDictionary& dialect,
                    unsigned int shards)
{
	// Does this view MERGE stored rows? Two independent reasons, and either one means every stored
	// column must be summed rather than read:
	//   * split totals — one logical key lives across N shard rows;
	//   * a view without the period — dropping a key column genuinely merges every period into one.
	// Miss this and a balance view reports whatever single period the engine happened to return.
	const bool collapses = (shards > 1) || !view.m_withPeriod;

	std::vector<ibString> select, groupBy;
	if (view.m_withPeriod)
		AppendPeriodColumns(spec, dialect, select, groupBy);
	for (const ibString& k : spec.m_keyColumns) { select.push_back(k); groupBy.push_back(k); }

	// The window every running form is evaluated over: partition by the key, ordered by the period.
	// The DATABASE walks the periods — the alternative is carrying every row out to a client and
	// accumulating there, which turns a report into a transfer.
	//
	// ⭐ THE FRAME IS NAMED, not left to the engine. RANGE takes every row sharing this row's period
	// (its PEERS), so a period holding three movements yields ONE closing figure no matter which
	// order they come back in. That was already the behaviour — it was the unwritten default of all
	// three engines — and writing it down is what keeps it from changing under a fourth.
	//
	// The clause itself is spelled by L2-1's ibRenderOverClause. This file used to concatenate it,
	// which made a second place that knew what an OVER looks like and, worse, one that never asked
	// whether the engine HAS window functions. Now the refusal is the shared function's.
	// ⚠ ASKED FOR ONLY WHERE IT IS USED. The clause speller REFUSES an engine without window
	// functions, so building it up front would refuse a view that has no running column at all —
	// a turnovers-only surface would stop working on an engine it never needed windows for.
	bool hasRunningForm = false;
	for (const ibMaterializeViewColumn& c : view.m_columns)
		if (c.m_agg == ibMaterializeAgg::RunningSum || c.m_agg == ibMaterializeAgg::RunningSumExcludingCurrent)
			hasRunningForm = true;

	const std::vector<ibString> windowOrder = spec.m_periodColumn.IsEmpty()
		? std::vector<ibString>()
		: std::vector<ibString>{ spec.m_periodColumn };
	const ibString over = hasRunningForm
		? ibRenderOverClause(dialect, spec.m_keyColumns, windowOrder, ibQueryFrame::RangeThroughPeers)
		: ibString();

	ibString nonZero;
	for (const ibMaterializeViewColumn& c : view.m_columns) {
		const ibString a = Fold(c.m_columnA, collapses);
		const ibString b = c.m_columnB.IsEmpty() ? ibString() : Fold(c.m_columnB, collapses);
		const ibString diff = b.IsEmpty() ? a : (ibT("(") + a + ibT(" - ") + b + ibT(")"));

		ibString expr;
		switch (c.m_agg) {
			case ibMaterializeAgg::Value:      expr = a;    break;
			case ibMaterializeAgg::Difference: expr = diff; break;
			case ibMaterializeAgg::RunningSum:
				expr = ibT("SUM(") + diff + ibT(")") + over;
				break;
			case ibMaterializeAgg::RunningSumExcludingCurrent:
				// The running sum through this row, minus this row's own contribution. One window
				// instead of two, and no self-join: the value entering a period is what left the
				// previous one, by construction.
				expr = ibT("(SUM(") + diff + ibT(")") + over + ibT(" - ") + diff + ibT(")");
				break;
		}
		select.push_back(expr + ibT(" AS ") + c.m_alias);

		if (view.m_dropZeroRows) {
			// Survives if ANY column is non-zero — an item with quantity 0 but amount 5 still
			// reports. All-zero means NO ROW, not a row of zeros: the latter lists everything ever
			// touched instead of what is actually there. Windowed forms are excluded because a
			// window cannot appear in HAVING.
			if (c.m_agg == ibMaterializeAgg::Value || c.m_agg == ibMaterializeAgg::Difference) {
				const ibString nz = expr + ibT(" <> 0");
				nonZero = nonZero.IsEmpty() ? nz : (nonZero + ibT(" OR ") + nz);
			}
		}
	}

	// A movement-only column is absent from the stored arm, and NULL is how a union says so — but a
	// TYPED null, never a bare one. A bare NULL carries no type for the engine to reconcile the arms
	// with, and Firebird answers "expression evaluation not supported" when it compiles the view,
	// which it does at COMMIT rather than at CREATE (see m_movementColumns).
	for (const auto& c : view.m_movementColumns)
		select.push_back(ibT("CAST(NULL AS ") + ibMapColumnType(dialect, c.second) + ibT(") AS ") + c.first);

	// GROUP BY only when something actually merges (see `collapses` above). An unsplit,
	// period-carrying view already holds one row per key, and grouping it would buy nothing while
	// costing the engine a sort or a hash on every single read.
	ibString body = ibT("SELECT ") + Join(select, ibT(", ")) + ibT(" FROM ") + spec.m_table;
	// The FINEST unit's rows, when the table keeps several: the view means the stored grain, and a coarser
	// unit's row read beside its days would count every movement twice.
	const ibString unitRows = spec.m_periodUnitColumn.IsEmpty() ? ibString()
		: spec.m_periodUnitColumn + ibT(" = ") + ibString::Format(ibT("%i"), static_cast<int>(spec.m_periodUnits.front()));
	if (!unitRows.IsEmpty())
		body += ibT(" WHERE ") + unitRows;
	if (collapses && !groupBy.empty())
		body += ibT(" GROUP BY ") + Join(groupBy, ibT(", "));
	if (collapses && !nonZero.IsEmpty())
		body += ibT(" HAVING ") + nonZero;
	else if (!nonZero.IsEmpty())   // nothing was grouped, so the same test belongs in WHERE
		body += unitRows.IsEmpty() ? (ibT(" WHERE ") + nonZero) : (ibT(" AND (") + nonZero + ibT(")"));

	if (view.m_withMovements)
		body += ibT(" UNION ALL ") + RenderMovementArm(spec, view, dialect);

	return Fill(Fill(mat.m_createViewTemplate, ibT("name"), view.m_name), ibT("body"), body);
}

// Every object the bundle for this spec owns, as DROP statements.
//
// Rendered from the SPEC, which means the names are the ones that spec would have created — so
// removing a bundle that is being replaced and removing one that is going away for good are the
// same call over a different spec. The view goes first: it depends on the table, and on the
// trigger's column set through it.
void RenderDrops(ibMaterializeSql& out, const ibMaterializeSpec& spec, const ibMaterializationDialect& mat)
{
	for (const ibMaterializeView& v : spec.m_views)
		if (!v.m_name.IsEmpty())
			out.AddDrop(Fill(mat.m_dropViewTemplate, ibT("name"), v.m_name),
			            Fill(mat.m_viewExistsQuery, ibT("name"), v.m_name));

	for (const ibString& n : { spec.m_table + ibT("_AI"), spec.m_table + ibT("_AU"), spec.m_table + ibT("_AD") }) {
		out.AddDrop(Fill(Fill(mat.m_dropTriggerTemplate, ibT("name"), n), ibT("table"), spec.m_source),
		            Fill(mat.m_triggerExistsQuery, ibT("name"), n));
		if (!mat.m_dropFunctionTemplate.IsEmpty())
			out.AddDrop(Fill(mat.m_dropFunctionTemplate, ibT("name"), ibT("fn_") + n));
	}
}

} // namespace

const ibChar* ShardColumnName()      { return ibT("shard_"); }
const ibChar* PeriodUnitColumnName() { return ibT("unit_"); }
const ibChar* KeyHashColumnName()    { return ibT("keyhash_"); }

unsigned int ibIndexFieldCapacity(const std::shared_ptr<ibDatabaseLayer>& conn)
{
	return conn->GetDialect().m_maxIndexSegments;
}

bool ibIndexKeyFits(const std::shared_ptr<ibDatabaseLayer>& conn, size_t keyFieldCount, size_t keyByteWidth)
{
	const unsigned int segCeiling  = ibIndexFieldCapacity(conn);
	const unsigned int byteCeiling = conn->GetMaxIndexKeyBytes();
	return (segCeiling == 0 || keyFieldCount <= segCeiling) && (byteCeiling == 0 || keyByteWidth <= byteCeiling);
}

bool ibKeyNeedsHash(const std::shared_ptr<ibDatabaseLayer>& conn, size_t keyFieldCount, size_t keyByteWidth)
{
	// ⭐⭐ TWO CEILINGS, AND EITHER ONE FORCES THE HASH. The field COUNT — a reference dimension is
	// three physical fields, so a key of five columns is already fifteen segments — and the byte
	// WIDTH, which a count cannot see: a string is declared in CHARACTERS and indexed in BYTES, so a
	// UTF8 VARCHAR(255) is 1020 bytes and TWO of them overflow a key of two fields.
	//
	// 🛑 ONLY THE COUNT WAS ASKED, and the width went unnoticed until a register with a wide string
	// key met Firebird: CREATE INDEX refused with "key size exceeds implementation restriction", the
	// failed apply rolled back leaving a cursor open, and the cleanup DROP deadlocked against it —
	// an apply hung at 0% CPU naming a table that was not the cause (2026-08-30).
	//
	// `keyByteWidth` 0 means the caller did not measure, which is the old behaviour exactly: only the
	// count decides. Both ceilings are read here, before any DDL, so the identity can move into the
	// hashed field instead of the engine refusing the index later.
	if (ibIndexKeyFits(conn, keyFieldCount, keyByteWidth))
		return false;   // no ceiling declared, or the key is under both — the plain unique index stands

	// The ceiling is passed and the engine has no digest to offer. Say so by saying NO: the caller
	// then declares the index it meant, and the engine refuses it at apply time in its own words. A
	// hash column nothing fills would be worse — a UNIQUE index over a column of NULLs enforces
	// nothing on any engine, and it LOOKS like it enforces the key.
	const ibMaterializationDialect* mat = conn->GetMaterializationDialect();
	return mat != nullptr && !mat->m_keyHashDigest.IsEmpty();
}

bool ibFillKeyHashes(const std::shared_ptr<ibDatabaseLayer>& conn, const ibMaterializeSpec& spec,
                     const ibMaterializationDialect* dialectOrNull)
{
	const ibMaterializationDialect* mat = dialectOrNull != nullptr ? dialectOrNull : conn->GetMaterializationDialect();
	if (mat == nullptr || spec.m_table.IsEmpty() || spec.m_keyHashColumn.IsEmpty())
		return true;   // nothing carries an identity here — not a failure

	// Off the table, every part — the unit too — is read as stored, so the unit handed over truncates nothing.
	const ibString digest = RenderKeyHash(spec, *mat, conn->GetDialect(), ibEmptyString, spec.m_periodUnits.front(),
	                                      EffectiveShardCount(spec, mat));
	if (digest.IsEmpty())
		return true;

	// Only the rows that have none. A row the TRIGGER wrote already carries its digest, and rewriting
	// it would be an update per movement-bearing key for nothing; a row a REBUILD wrote has an empty
	// one, because a rebuild writes through the ordinary door and knows nothing about an identity the
	// database computes.
	//
	// It is an UPDATE and not a constraint because the value is a function of the row: read off the
	// table's own key columns, digested by the same expression the trigger uses over the movement row
	// (KeyColumnValues walks one list for both), so a filled row and a triggered row are the same row.
	//
	// ⚠ MINTED, NOT HANDED OVER. The text is assembled here and then becomes an ibRenderedStatement —
	// the type only this renderer can construct — and runs through the same Apply every other
	// statement of the bundle runs through. Calling the connection with a string built by hand would
	// be exactly the raw-L1 door this level exists to close: the rule that no SQL string reaches a
	// driver except through here is held by the type, and a bypass costs nothing until the day
	// something else copies it.
	ibMaterializeSql fill;
	fill.AddCreate(ibT("UPDATE ") + spec.m_table + ibT(" SET ") + spec.m_keyHashColumn +
	               ibT(" = ") + digest +
	               ibT(" WHERE ") + spec.m_keyHashColumn + ibT(" IS NULL"));
	return fill.Apply(conn);
}

bool ibFoldShards(const std::shared_ptr<ibDatabaseLayer>& conn, const ibMaterializeSpec& spec, ibTotalsPeriod unit,
                  const ibDateTime& period)
{
	const ibMaterializationDialect* mat = conn->GetMaterializationDialect();
	if (mat == nullptr || spec.m_table.IsEmpty() || spec.m_deltas.empty() || EffectiveShardCount(spec, mat) < 2)
		return true;   // nothing split here: an engine that never splits (SQLite) keeps no shard column at all

	const ibString& table = spec.m_table;
	const ibString  shard = ShardColumnName();

	// The period is BOUND — a date spelled into the text is a dialect question this level has no dictionary entry
	// for. The unit is a literal, as the trigger writes it.
	ibString periodValue = ibT("?");
	if (conn->GetDialect().m_paramStyle == ibParamStyle::DollarN)
		periodValue = ibT("$1");
	else if (conn->GetDialect().m_paramStyle == ibParamStyle::Colon)
		periodValue = ibT(":p1");

	// ONE PASS OVER THE SLICE: group it by key, keep the keys spread over several shards, and match each back to
	// its rows — the way the trigger matches a key, field by field (m_deltaKeyMatchItem), so rows the table keeps
	// apart stay apart. The unit and the period ride the grouping too, so the match never reaches out of the slice.
	std::vector<ibString> slice, group, columns, match;
	const auto Grouped = [&](const ibString& col) {
		group.push_back(ibT("s_.") + col);
		columns.push_back(ibT("s_.") + col + ibT(" AS ") + col);
	};
	if (!spec.m_periodUnitColumn.IsEmpty()) {
		slice.push_back(ibString::Format(ibT("s_.%s = %i"), spec.m_periodUnitColumn, static_cast<int>(unit)));
		Grouped(spec.m_periodUnitColumn);
		match.push_back(table + ibT(".") + spec.m_periodUnitColumn + ibT(" = g_.") + spec.m_periodUnitColumn);
	}
	if (!spec.m_periodColumn.IsEmpty()) {
		slice.push_back(ibT("s_.") + spec.m_periodColumn + ibT(" = ") + periodValue);
		Grouped(spec.m_periodColumn);
		match.push_back(table + ibT(".") + spec.m_periodColumn + ibT(" = g_.") + spec.m_periodColumn);
	}
	for (const ibString& k : spec.m_keyColumns) {
		Grouped(k);
		match.push_back(Fill(Fill(Fill(mat->m_deltaKeyMatchItem, ibT("col"), k), ibT("target"), table), ibT("source"), ibT("g_")));
	}
	std::vector<ibString> select = columns, moved;
	select.push_back(ibT("MIN(s_.") + shard + ibT(") AS lo_"));
	for (size_t n = 0; n < spec.m_deltas.size(); n++) {
		const ibString sum = ibString::Format(ibT("f%u_"), static_cast<unsigned>(n));
		select.push_back(ibT("SUM(s_.") + spec.m_deltas[n].m_column + ibT(") AS ") + sum);
		moved.push_back(spec.m_deltas[n].m_column + ibT(" = COALESCE(g_.") + sum + ibT(", 0)"));
	}

	// The ABSORBER is the lowest shard PRESENT, not shard 0 — the trigger hashes the connection, so a key may have no
	// shard-0 row at all. It takes the key's whole figure; the key's other rows go.
	//
	// ⚠ ONE ROW UNDER EACH (KEY, SHARD), or the key is left as it is. A NULL in a key field is a row the unique index
	// does not guard, so two rows may answer to one key and one shard, and no statement can tell them apart. A split
	// key reads exactly right anyway.
	const ibString sql = ibT("MERGE INTO ") + table +
		ibT(" USING (SELECT ") + Join(select, ibT(", ")) + ibT(" FROM ") + table + ibT(" s_") +
		(slice.empty() ? ibString() : ibT(" WHERE ") + Join(slice, ibT(" AND "))) +
		(group.empty() ? ibString() : ibT(" GROUP BY ") + Join(group, ibT(", "))) +
		ibT(" HAVING COUNT(DISTINCT s_.") + shard + ibT(") > 1 AND COUNT(*) = COUNT(DISTINCT s_.") + shard + ibT(")) g_") +
		ibT(" ON ") + (match.empty() ? ibString(ibT("1 = 1")) : Join(match, ibT(" AND "))) +
		ibT(" WHEN MATCHED AND ") + table + ibT(".") + shard + ibT(" = g_.lo_ THEN UPDATE SET ") + Join(moved, ibT(", ")) +
		ibT(" WHEN MATCHED THEN DELETE");

	// Run here, at the level that wrote the text (ExistsByProbe, Apply) — no SQL string leaves L2-2. A statement is
	// data, not a format.
	ibPreparedStatement* stmt = conn->PrepareStatement(ibT("%s"), sql);
	if (stmt == nullptr)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure, sql);
	try {
		if (!spec.m_periodColumn.IsEmpty())
			stmt->SetParamDate(1, period);
		stmt->RunQuery();
	}
	catch (const ibCoreException&) {
		conn->CloseStatement(stmt);
		conn->ResetErrorCodes();   // a conflict is the caller's to handle — it must not resurface later as a stale error
		throw;
	}
	conn->CloseStatement(stmt);
	return true;
}

unsigned int EffectiveShardCount(const ibMaterializeSpec& spec, const ibMaterializationDialect* mat)
{
	if (mat == nullptr || mat->m_connectionIdExpr.IsEmpty())
		return 1;   // nothing to hash => one shard; not a failure, the split is simply pointless here
	return spec.m_shards > 0 ? spec.m_shards : 1;
}

ibMaterializeSql RenderMaterialization(const ibMaterializeSpec& spec,
                                       const ibMaterializationDialect* mat,
                                       const ibDialectDictionary& dialect)
{
	ibMaterializeSql out;
	if (mat == nullptr)
		return out;   // driver cannot maintain derived state (ODBC) — live aggregation stands in
	if (spec.m_table.IsEmpty() || spec.m_source.IsEmpty())
		return out;   // nothing to maintain, or nothing to hang the triggers on

	// --- DROP first, and UNCONDITIONALLY. The bundle is always replaced WHOLE rather than patched:
	// a trigger body carries the column list it was generated with, so any structural change
	// silently invalidates it. Recreating is cheap — no data moves, the accumulated rows are
	// untouched — and it removes the entire class of "trigger still writing the old column set" bugs.
	//
	// Before the early exit below, not after: a register that LOST its last resource has nothing to
	// create, and that is exactly when a surviving trigger is most harmful — it would keep writing
	// columns the same apply just dropped.
	RenderDrops(out, spec, *mat);

	// NOTHING TO ACCUMULATE — a register with no resources yet (freshly created in the studio,
	// or one that only ever had dimensions). There is no delta to apply, so there is no
	// maintenance to install: an empty accumulate list would render `UPDATE SET` with no
	// assignments, which is not a statement any engine accepts. Dropping and creating nothing is
	// the honest answer — the totals table simply has nothing to keep current.
	if (spec.m_deltas.empty())
		return out;

	const unsigned int shards = EffectiveShardCount(spec, mat);

	const ibString nameAI = spec.m_table + ibT("_AI");
	const ibString nameAU = spec.m_table + ibT("_AU");
	const ibString nameAD = spec.m_table + ibT("_AD");

	// --- CREATE. The three events differ ONLY in which row the delta reads and which sign it
	// carries, which is why one declaration covers all of them.
	//
	// …and a movement goes into the row of EVERY unit the table keeps — one delta per unit, an update's pair
	// unit by unit. A table of one unit renders exactly the one delta it always did.
	std::vector<ibString> plusNew, minusOld, minusOldPlusNew;
	for (const ibTotalsPeriod unit : spec.m_periodUnits) {
		plusNew.push_back(RenderDelta(spec, *mat, dialect, mat->m_newRowAlias, false, unit, shards));
		minusOld.push_back(RenderDelta(spec, *mat, dialect, mat->m_oldRowAlias, true,  unit, shards));
		minusOldPlusNew.push_back(minusOld.back());
		minusOldPlusNew.push_back(plusNew.back());
	}

	RenderTrigger(out, *mat, nameAI, spec.m_source, mat->m_timingInsert, plusNew);
	RenderTrigger(out, *mat, nameAU, spec.m_source, mat->m_timingUpdate, minusOldPlusNew);
	RenderTrigger(out, *mat, nameAD, spec.m_source, mat->m_timingDelete, minusOld);

	// The READ views — the BRIDGE. Above each one: an ordinary relation, joined and filtered by the
	// engine's own machinery with no special case anywhere upstream. Below: the materialisation it
	// hides — that the numbers come from a trigger-maintained table rather than a scan, and that the
	// table may be split across shards. Whatever the caller composed them to mean, this loop does
	// not know; it renders primitives.
	for (const ibMaterializeView& v : spec.m_views)
		if (!v.m_name.IsEmpty())
			out.AddCreate(RenderView(spec, v, *mat, dialect, shards));
	return out;
}

// ============================================================================
// READING the materialised surface — L2-2's other half.
//
// The metaobject says WHICH figures it wants and over WHAT range; every expression that follows is
// engine business and lives here. Previously this was assembled as L2-1 IR up in metadata, which
// put SQL shaping in the layer that should only be naming columns.
// ============================================================================

static ibQueryExprPtr BoundedByMoment(const ibQueryExprPtr& period, const ibValue& at,
                                      const std::vector<std::pair<ibString, ibQueryExprPtr>>& tail,
                                      bool atMost, bool excluding);

namespace {

// The predicate a conditional column is summed under. Unbounded sides simply drop out — an absent
// interval start makes "before the start" empty, which is the honest reading of "no start given";
// the caller says that empty as a zero, since no condition here would mean every row.
//
// ⭐ A BOUNDARY IS A MOMENT, AND HERE TOO. The arm cut below compares a boundary as an instant AND the
// document at it; this sorts a row BEFORE or INSIDE the interval, and when the movements carry the rows
// on both sides of the lower boundary (an opening balance of an interval that starts at noon) it is the
// only place that decides which side a posting at that very instant stands on. Spelled by the same
// function, so the two cannot place one posting on two sides.
ibQueryExprPtr WhenPredicate(const ibMaterializeReadSpec& spec, ibMaterializeWhen when)
{
	const bool hasFrom = (spec.m_from.GetType() == TYPE_DATE);
	const bool hasTo   = (spec.m_to.GetType()   == TYPE_DATE);
	const ibQueryExprPtr period = ibCol(spec.m_periodColumn);

	const auto inFromOn = [&]() {
		return BoundedByMoment(period, spec.m_from, spec.m_boundaryHead, /*atMost*/ false, spec.m_fromExcluding);
	};
	const auto upToTo = [&]() {
		return BoundedByMoment(period, spec.m_to, spec.m_boundaryTail, /*atMost*/ true, spec.m_toExcluding);
	};

	switch (when) {
		case ibMaterializeWhen::Always:
			return nullptr;
		case ibMaterializeWhen::BeforeFrom:
			return hasFrom ? ibNot(inFromOn()) : nullptr;
		case ibMaterializeWhen::UpToTo:
			return hasTo ? upToTo() : nullptr;
		case ibMaterializeWhen::InRange: {
			ibQueryExprPtr p;
			if (hasFrom) p = inFromOn();
			if (hasTo) {
				ibQueryExprPtr hi = upToTo();
				p = p ? ibBinOp(ibQueryBinOp::And, p, hi) : hi;
			}
			return p;
		}
	}
	return nullptr;
}

// Does every period of `unit` lie inside one period of `within`? A week crosses every coarser edge, so it holds
// days and nothing holds it.
bool NestsIn(ibTotalsPeriod unit, ibTotalsPeriod within)
{
	if (unit == ibTotalsPeriod::Week || within == ibTotalsPeriod::Week)
		return unit == within || (unit < within && unit <= ibTotalsPeriod::Day);
	return unit <= within;
}

// A run of whole days, [first, second) over day starts; an end left empty is unbounded on that side.
using ibDayRun = std::pair<std::optional<ibDateTime>, std::optional<ibDateTime>>;

// ⭐⭐ THE STORED ARM, UNIT BY UNIT — which rows answer for `days`, the runs of whole days the arm takes.
//
// The totals keep a movement once per unit (ibMaterializeReadSpec::m_storedUnits), so a run is read as the
// coarsest rows that fit it: the years, and at its ends the quarters, the months, the days. Whatever the date,
// a balance costs the years behind it and a few rows more.
//
// Two rules keep a coarser row from saying what its days would not:
//   - a row is taken whole, so each boundary falls BETWEEN rows — at the first day that begins inside the
//     interval, and at the first that begins past it: the conditions around this one (WhenPredicate, the outer
//     bounds) ask a row's first instant, and every day of the row then answers as that instant does;
//   - from the first period a reading REPORTS, only the units that nest in its own are taken: a year's row
//     truncated to a month is its January. Before it the rows only accumulate, and any unit does. A reading
//     that hands the rows on as they stand (`asStored`) reports every one of them, so it takes the days.
//
// ⭐ ONE CONDITION PER UNIT TAKEN, NOT THEIR OR — `unit = u AND period >= a AND period < b`, for the reading to
// make a selection of each. Under an OR no engine is bound to take the unit and the period to an index beside
// the caller's own equalities, and this is the reading every posting makes: said apart, each is one range of
// one index and reads the rows it answers with and no other. None at all = no whole day, nothing stored is read.
std::vector<ibQueryExprPtr> InStoredUnits(const ibMaterializeReadSpec& spec, const std::vector<ibDayRun>& days, bool asStored)
{
	const ibTotalsPeriod day = spec.m_storedUnits.front();

	// The first day beginning at `boundary` or after it — `strictly` after, where a day begun at it is not past it.
	const auto firstDayPast = [day](const ibValue& boundary, bool strictly) {
		const ibDateTime at = boundary.GetDate(), begun = at.BeginOfPeriod(day);
		return begun == at && !strictly ? at : begun.BeginOfNextPeriod(day);
	};
	std::vector<ibDateTime> edges;
	if (spec.m_from.GetType() == TYPE_DATE)
		edges.push_back(firstDayPast(spec.m_from, /*strictly*/ spec.m_fromExcluding));
	if (spec.m_to.GetType() == TYPE_DATE)
		edges.push_back(firstDayPast(spec.m_to, /*strictly*/ !spec.m_toExcluding));
	const bool periodised = spec.m_grain == ibMaterializeGrain::Calendar || spec.m_grain == ibMaterializeGrain::StoredPeriod;
	const bool reportsFrom = periodised && spec.m_fromGrain.GetType() == TYPE_DATE;
	if (reportsFrom)
		edges.push_back(spec.m_fromGrain.GetDate());
	std::sort(edges.begin(), edges.end());

	// The units a run may be read in, coarsest first.
	const auto unitsOf = [&](const ibDayRun& run) {
		ibTotalsPeriod within = ibTotalsPeriod::Year;
		const bool reported = periodised
			&& (!reportsFrom || (run.first && !(*run.first < spec.m_fromGrain.GetDate())));
		if (asStored)
			within = day;
		else if (reported)
			within = spec.m_grain == ibMaterializeGrain::Calendar ? spec.m_periodUnit : day;
		std::vector<ibTotalsPeriod> units;
		for (auto unit = spec.m_storedUnits.rbegin(); unit != spec.m_storedUnits.rend(); ++unit)
			if (*unit == day || NestsIn(*unit, within))
				units.push_back(*unit);
		return units;
	};

	struct ibUnitRows { ibTotalsPeriod m_unit; std::optional<ibDateTime> m_from, m_to; };
	std::vector<ibUnitRows> taken;
	const auto take = [&taken](ibTotalsPeriod unit, const std::optional<ibDateTime>& from, const std::optional<ibDateTime>& to) {
		if (!taken.empty() && taken.back().m_unit == unit && from && taken.back().m_to && *taken.back().m_to == *from)
			taken.back().m_to = to;   // the same unit, on from where it stopped
		else
			taken.push_back({ unit, from, to });
	};

	const auto read = [&](const ibDayRun& run) {
		const std::vector<ibTotalsPeriod> units = unitsOf(run);
		std::optional<ibDateTime> at = run.first;
		if (!at) {
			// From the first row there is: the coarsest unit, up to its last edge inside the run.
			if (!run.second) {
				take(units.front(), std::nullopt, std::nullopt);
				return;
			}
			at = run.second->BeginOfPeriod(units.front());
			take(units.front(), std::nullopt, at);
		}
		while (!run.second || *at < *run.second) {
			ibTotalsPeriod unit = units.back();
			for (const ibTotalsPeriod coarser : units)
				if (at->BeginOfPeriod(coarser) == *at && (!run.second || at->BeginOfNextPeriod(coarser) <= *run.second)) {
					unit = coarser;
					break;
				}
			if (!run.second && unit == units.front()) {
				take(unit, at, std::nullopt);   // to the last row there is
				return;
			}
			const ibDateTime next = at->BeginOfNextPeriod(unit);
			take(unit, at, next);
			at = next;
		}
	};

	for (ibDayRun run : days)
		for (size_t i = 0; i <= edges.size(); ++i) {
			// The run up to the next edge inside it, then on from that edge.
			const bool inside = i < edges.size()
				&& (!run.first || *run.first < edges[i]) && (!run.second || edges[i] < *run.second);
			if (i < edges.size() && !inside)
				continue;
			if (run.first && run.second && !(*run.first < *run.second))
				break;
			read(inside ? ibDayRun{ run.first, edges[i] } : run);
			if (inside)
				run.first = edges[i];
		}

	const ibQueryExprPtr unitColumn = ibCol(spec.m_periodUnitColumn);
	const ibQueryExprPtr period     = ibCol(spec.m_periodColumn);
	std::vector<ibQueryExprPtr> units;
	for (const ibUnitRows& rows : taken) {
		ibQueryExprPtr one = ibBinOp(ibQueryBinOp::Eq, unitColumn, ibConst(ibValue(static_cast<int>(rows.m_unit))));
		if (rows.m_from)
			one = ibBinOp(ibQueryBinOp::And, one, ibBinOp(ibQueryBinOp::Ge, period, ibConst(ibValue(*rows.m_from))));
		if (rows.m_to)
			one = ibBinOp(ibQueryBinOp::And, one, ibBinOp(ibQueryBinOp::Lt, period, ibConst(ibValue(*rows.m_to))));
		units.push_back(one);
	}
	return units;
}

} // namespace

// (a, b, c) <= (x, y, z) spelled out: a < x OR (a = x AND (b < y OR (b = y AND c <= z))). Every
// engine takes it, and it is the SAME order the boundary value compares by — one order, so a
// balance computed on the server and one computed in memory cannot disagree about which of two
// documents at the same instant came first.
static ibQueryExprPtr TupleCompare(const std::vector<std::pair<ibString, ibQueryExprPtr>>& tail,
                                   size_t i, bool atMost, bool excluding = false)
{
	const ibQueryExprPtr col = tail[i].second ? ibCol(tail[i].first) : nullptr;
	const ibQueryExprPtr val = tail[i].second;
	if (col == nullptr)
		return nullptr;

	if (i + 1 == tail.size()) {
		const ibQueryBinOp last = excluding ? (atMost ? ibQueryBinOp::Lt : ibQueryBinOp::Gt)
		                                    : (atMost ? ibQueryBinOp::Le : ibQueryBinOp::Ge);
		return ibBinOp(last, col, val);
	}

	const ibQueryExprPtr rest = TupleCompare(tail, i + 1, atMost, excluding);
	return ibBinOp(ibQueryBinOp::Or,
		ibBinOp(atMost ? ibQueryBinOp::Lt : ibQueryBinOp::Gt, col, val),
		ibBinOp(ibQueryBinOp::And, ibBinOp(ibQueryBinOp::Eq, col, val), rest));
}

// "at this instant, no later than this document" -- the period compared first, the tuple only when
// the instants are equal. That is the whole of what a moment adds to a date.
static ibQueryExprPtr BoundedByMoment(const ibQueryExprPtr& period, const ibValue& at,
                                      const std::vector<std::pair<ibString, ibQueryExprPtr>>& tail,
                                      bool atMost, bool excluding)
{
	// EXCLUDING moves the operator, not the value. Nudging the instant by a second instead would be
	// a guess about the storage grain, and it would still include a document recorded in that
	// second — the very row the caller said to leave out.
	const ibQueryBinOp closed = atMost ? ibQueryBinOp::Le : ibQueryBinOp::Ge;
	const ibQueryBinOp open   = atMost ? ibQueryBinOp::Lt : ibQueryBinOp::Gt;

	const ibQueryExprPtr edge = ibConst(at);
	const ibQueryExprPtr plain = ibBinOp(excluding ? open : closed, period, edge);
	if (tail.empty())
		return plain;

	// Inside the same instant the tail decides — and EXCLUDING there means the named document
	// itself is out, so its own comparison opens while everything before it stays in.
	const ibQueryExprPtr inside = TupleCompare(tail, 0, atMost, excluding);
	if (!inside)
		return plain;

	return ibBinOp(ibQueryBinOp::Or,
		ibBinOp(open, period, edge),
		ibBinOp(ibQueryBinOp::And, ibBinOp(ibQueryBinOp::Eq, period, edge), inside));
}

// ============================================================================
// ⭐⭐ THE ARMS OF A VIEW, AS RELATIONS — the rows as they stand, for a reader that folds them.
//
// RenderView spells a view's two arms as text for a CREATE VIEW; these spell the SAME arms of the same
// declaration as IR, for a reading to put in its own FROM. So the reading needs nothing in the database
// beyond the two tables themselves — no second view to create, none a base built before it lacks, none a
// downgrade leaves standing — and it pays for nothing it does not name: no coarser calendar unit is
// computed and no shard fold groups the stored rows, because the reader groups by the key itself, above a
// condition the engine was free to push down to an index.
//
// The columns and their names are the view's (`view.m_columns`, `view.m_movementColumns`), each figure
// spelled the way that arm of the view spells it.
// ============================================================================

ibQueryRelPtr RenderStoredRows(const ibMaterializeSpec& spec, const ibMaterializeView& view)
{
	std::vector<ibQueryProjItem> proj;
	if (view.m_withPeriod && !spec.m_periodColumn.IsEmpty())
		proj.push_back(ibQueryProjItem{ ibCol(spec.m_periodColumn), spec.m_periodColumn });   // as stored: no coarser unit
	// The rows of EVERY unit, each saying its own: which of them answer is the reading's to say, per run of days
	// (RenderMaterializedRead), and said here it would be one unit for the whole of it.
	if (!spec.m_periodUnitColumn.IsEmpty())
		proj.push_back(ibQueryProjItem{ ibCol(spec.m_periodUnitColumn), spec.m_periodUnitColumn });
	for (const ibString& k : spec.m_keyColumns)
		proj.push_back(ibQueryProjItem{ ibCol(k), k });

	for (const ibMaterializeViewColumn& c : view.m_columns) {
		const ibQueryExprPtr a = ibCol(c.m_columnA);
		const bool difference = c.m_agg != ibMaterializeAgg::Value && !c.m_columnB.IsEmpty();
		proj.push_back(ibQueryProjItem{ difference ? ibBinOp(ibQueryBinOp::Sub, a, ibCol(c.m_columnB)) : a, c.m_alias });
	}

	// The movement-only columns, NULL here — TYPED, for the reason the view casts them: a bare NULL in an
	// arm of a UNION is an expression of no type, and Firebird refuses the statement that holds it.
	for (const auto& c : view.m_movementColumns)
		proj.push_back(ibQueryProjItem{ ibCast(ibConst(ibValue()), c.second), c.first });

	ibDatabaseQueryBuilder q;
	q.From(spec.m_table).Project(proj);
	return q.Build().m_root;
}

ibQueryRelPtr RenderMovementRows(const ibMaterializeSpec& spec, const ibMaterializeView& view)
{
	// Without its read forms the spec cannot say what a movement counts for, nor which movements count at
	// all — and rows read past the guard would be figures the totals below them never held.
	if (!spec.m_guard.IsEmpty() && !spec.m_guardIR)
		return nullptr;

	std::vector<ibQueryProjItem> proj;
	if (view.m_withPeriod && !spec.m_periodColumn.IsEmpty()) {
		if (!spec.m_periodSourceIR)
			return nullptr;
		proj.push_back(ibQueryProjItem{ spec.m_periodSourceIR, spec.m_periodColumn });   // the instant, untruncated
	}
	for (const ibString& k : spec.m_keyColumns)
		proj.push_back(ibQueryProjItem{ ibCol(spec.m_source, k), k });

	// What a movement contributes to a stored column — looked up, never re-derived, exactly as the view's
	// movement arm looks it up. A column with no delta contributes nothing.
	bool unreadable = false;
	const auto contribution = [&](const ibString& column) -> ibQueryExprPtr {
		for (const ibMaterializeDelta& d : spec.m_deltas)
			if (d.m_column == column) {
				if (!d.m_valueIR)
					unreadable = true;
				return d.m_valueIR;
			}
		return ibCast(ibConst(ibValue(0.0)), ibTypeNumber(18, 6));
	};
	for (const ibMaterializeViewColumn& c : view.m_columns) {
		const ibQueryExprPtr a = contribution(c.m_columnA);
		const ibQueryExprPtr figure = c.m_columnB.IsEmpty() ? a
			: ibBinOp(ibQueryBinOp::Sub, a, contribution(c.m_columnB));
		proj.push_back(ibQueryProjItem{ figure, c.m_alias });
	}
	if (unreadable)
		return nullptr;

	for (const auto& c : view.m_movementColumns)
		proj.push_back(ibQueryProjItem{ ibCol(spec.m_source, c.first), c.first });

	ibDatabaseQueryBuilder q;
	q.From(spec.m_source).Project(proj);
	// The SAME guard the trigger accumulates under — the stored rows hold only what was in force.
	if (spec.m_guardIR)
		q.Where(spec.m_guardIR);
	if (spec.m_periodIsDateIR)
		q.Where(spec.m_periodIsDateIR);
	return q.Build().m_root;
}

// The conditions an AND holds together, one by one.
static void Conjuncts(const ibQueryExprPtr& expr, std::vector<ibQueryExprPtr>& out)
{
	if (expr && expr->m_kind == ibQueryExprKind::BinOp && expr->m_binOp == ibQueryBinOp::And) {
		Conjuncts(expr->m_lhs, out);
		Conjuncts(expr->m_rhs, out);
	}
	else if (expr)
		out.push_back(expr);
}

ibQueryRelPtr RenderMaterializedRead(const ibMaterializeReadSpec& spec, const ibString& alias)
{
	const ibQueryExprPtr zero = ibConst(ibValue(0.0));

	std::vector<ibQueryProjItem> proj;
	std::vector<ibQueryExprPtr>  keys;
	for (const ibString& k : spec.m_keyColumns) {
		proj.push_back(ibQueryProjItem{ ibCol(k), ibString() });
		keys.push_back(ibCol(k));
	}

	// ⭐⭐ THE GRAIN — what one row of the answer is.
	//
	// Periodised, the period joins the keys in the GROUP BY and becomes the order the running
	// columns accumulate along. It is projected under the period column's OWN name, so everything
	// above (the outer bound below, and the caller's own query) names one thing whether the grain is
	// the surface's or a calendar unit. By the movement it is each movement's own instant, as stored.
	const bool movements  = spec.m_grain == ibMaterializeGrain::Movements;
	// ⭐ THE ROWS ARE THE MOVEMENTS ALONE — by the movement, or handed the movements with no stored rows beside
	// them: a reading by what no stored row carries (the account a posting moved against), at its own grain.
	const bool movedAlone = movements || (spec.m_movedRows && !spec.m_storedRows);
	const bool periodised = spec.m_grain != ibMaterializeGrain::Whole && !spec.m_periodColumn.IsEmpty();
	ibQueryExprPtr grain;
	if (periodised) {
		grain = (spec.m_grain == ibMaterializeGrain::Calendar)
			? ibPeriodTrunc(ibCol(spec.m_periodColumn), spec.m_periodUnit)
			: ibCol(spec.m_periodColumn);
		proj.push_back(ibQueryProjItem{ grain, spec.m_periodColumn });
	}

	bool anyAggregate = false;
	ibQueryExprPtr nonZero;        // HAVING — plain aggregates only
	ibQueryExprPtr outerNonZero;   // the same test over the finished rows, when a window is involved

	// 🛑 A RUNNING FORM WITHOUT A GRAIN IS A CALLER ERROR, and a loud one on purpose. "Accumulate
	// along the periods" has no meaning when the answer holds one row per key: read as a plain sum
	// it would return the interval's total under the name of an opening balance — a number that
	// looks right, reconciles to nothing, and blames the register.
	for (const ibMaterializeReadColumn& c : spec.m_columns)
		if (!periodised && (c.m_agg == ibMaterializeAgg::RunningSum
		                 || c.m_agg == ibMaterializeAgg::RunningSumExcludingCurrent))
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("A running total was asked for in a reading that reports no periods"));

	for (const ibMaterializeReadColumn& c : spec.m_columns) {
		const bool runningForm = c.m_agg == ibMaterializeAgg::RunningSum
		                      || c.m_agg == ibMaterializeAgg::RunningSumExcludingCurrent;

		// The value before any conditioning: a stored column, or the difference of two.
		ibQueryExprPtr value = ibCol(c.m_columnA);
		if ((c.m_agg == ibMaterializeAgg::Difference || runningForm) && !c.m_columnB.IsEmpty())
			value = ibBinOp(ibQueryBinOp::Sub, ibCol(c.m_columnA), ibCol(c.m_columnB));

		// Conditioning turns "sum this column" into "sum it only for the rows that count" — which
		// is how one pass yields an opening balance, an interval turnover and a closing balance
		// side by side instead of three scans or a full outer join.
		// …and "before an absent start" is no row at all. WhenPredicate answers an unbounded side with no
		// condition, which for this one column would sum the whole history into the opening balance - the
		// balance as it stands today, shown as what the interval began with (2026-10-28, a report by
		// recorder with no period given). So it is a zero of the figure's type, and NOT SUMMED: a sum of a
		// constant is the constant, and the bare zero summed was SUM(?), which Firebird refuses - "Argument for
		// SUM in dialect 3 must be numeric" (2026-11-05, the same report once the reading by the recorder ran in
		// the database). Still a figure of a grouped read, and it keeps no row: a read of such zeros alone is a
		// key set, which is never pruned.
		if (c.m_when == ibMaterializeWhen::BeforeFrom && spec.m_from.GetType() != TYPE_DATE) {
			proj.push_back(ibQueryProjItem{ ibCast(zero, ibTypeNumber(18, 6)), c.m_alias });
			anyAggregate = true;
			continue;
		}
		if (ibQueryExprPtr when = WhenPredicate(spec, c.m_when))
			value = ibCase({ { when, value } }, zero);

		if (runningForm && periodised) {
			// ⭐⭐ EACH PERIOD OPENS WHERE THE PREVIOUS ONE CLOSED — the computation conditional sums
			// cannot express, and the reason this reading fell back to RAM until the IR had a window.
			//
			// Two levels of fold, and both are honest SQL: the inner SUM is this period's own
			// movement, the outer one accumulates those period sums along the order. RANGE, so
			// nothing depends on the order rows arrive in within a period.
			const ibQueryExprPtr periodSum = ibCast(ibFunc(ibT("SUM"), { value }), ibTypeNumber(18, 6));
			const ibQueryExprPtr running = ibWindowed(ibFunc(ibT("SUM"), { periodSum }),
				ibQueryWindow{ keys, { ibQuerySortKey{ grain, ibQuerySortDir::Asc } },
				               ibQueryFrame::RangeThroughPeers });

			// The OPENING balance is the same accumulation minus what this period itself did: one
			// window instead of two, and true by construction — what enters a period is what left
			// the one before it.
			value = (c.m_agg == ibMaterializeAgg::RunningSumExcludingCurrent)
				? ibBinOp(ibQueryBinOp::Sub, running, periodSum)
				: running;
			anyAggregate = true;

			// A window may not appear in HAVING — it is computed after it. So a row carrying only a
			// balance is kept or dropped OUTSIDE, by its alias, where it is an ordinary column.
			if (spec.m_dropZeroRows) {
				ibQueryExprPtr nz = ibBinOp(ibQueryBinOp::Ne, ibCol(c.m_alias), zero);
				outerNonZero = outerNonZero ? ibBinOp(ibQueryBinOp::Or, outerNonZero, nz) : nz;
			}
		}
		else if (c.m_aggregate) {
			// Pin the width: a bare SUM narrows to (9,0)/(10,0) on Firebird and silently
			// truncates the fraction.
			value = ibCast(ibFunc(ibT("SUM"), { value }), ibTypeNumber(18, 6));
			anyAggregate = true;
			if (spec.m_dropZeroRows) {
				ibQueryExprPtr nz = ibBinOp(ibQueryBinOp::Ne, value, zero);
				nonZero = nonZero ? ibBinOp(ibQueryBinOp::Or, nonZero, nz) : nz;
				// Periodised, the whole test moves outside — a row must survive if ANY figure is
				// non-zero, and some of those figures are windows. Splitting the test between a
				// HAVING and an outer WHERE would drop rows the other half would have kept.
				ibQueryExprPtr onz = ibBinOp(ibQueryBinOp::Ne, ibCol(c.m_alias), zero);
				outerNonZero = outerNonZero ? ibBinOp(ibQueryBinOp::Or, outerNonZero, onz) : onz;
			}
		}
		proj.push_back(ibQueryProjItem{ value, c.m_alias });
	}

	// The period column rides through unaggregated reads: the caller groups or reports by it. A
	// periodised read already projects it as the grain, above.
	if (!anyAggregate && !periodised && !spec.m_periodColumn.IsEmpty())
		proj.insert(proj.begin(), ibQueryProjItem{ ibCol(spec.m_periodColumn), ibString() });

	// The rows as they stand when the reading was handed them (m_storedRows), the named surface otherwise.
	const ibString rows = spec.m_rowsAlias.IsEmpty() ? alias + ibT("_rows") : spec.m_rowsAlias;

	// 🛑 STORED ROWS WITHOUT THE MOVEMENTS CANNOT ANSWER BY THE MOVEMENT, nor can a view without its movement arm:
	// the rows would be read from nowhere, and the reading would report nothing moved.
	if (movements && !spec.m_movedRows && (spec.m_storedRows || spec.m_markColumn.IsEmpty()))
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
			_("A reading by the movement was handed a surface without its movements"));

	ibDatabaseQueryBuilder q;
	if (movedAlone && spec.m_movedRows)
		q.From(ibSubquery(spec.m_movedRows, rows)).Project(proj);
	else if (spec.m_storedRows)
		q.From(ibSubquery(spec.m_storedRows, rows)).Project(proj);
	else
		q.From(spec.m_view).Project(proj);
	bool filtersRideInside = false;   // set where a cut is read half by half (below)

	// ⭐ THE CALLER'S FILTERS, AND WHICH OF THEM WALK. One that compares the rows' own fields, or holds one to a set,
	// narrows each half, where an index can take it. One that walks through a reference (a correlated EXISTS) is a
	// query of its own for every type the reference may hold, and rides no index of these rows: it is asked ONCE, of
	// the rows the halves hand up. Said in each half it was multiplied by them — seven for a balance beside
	// turnovers — and a dimension of any document passed the 256 tables Firebird lets a statement read (#872).
	std::vector<ibQueryExprPtr> filters, walks;
	for (const ibQueryExprPtr& f : spec.m_filters) {
		std::vector<ibQueryExprPtr> conditions;
		Conjuncts(f, conditions);
		for (const ibQueryExprPtr& condition : conditions) {
			bool walk = false;
			ibQueryForEachExpr(condition, [&walk](const ibQueryExpr& e) { walk = walk || e.m_kind == ibQueryExprKind::Exists; });
			(walk ? walks : filters).push_back(condition);
		}
	}

	// The OUTER bound of the scan. Rows past the interval belong to no reported figure, so they are
	// excluded before grouping rather than conditioned away column by column.
	if (spec.m_to.GetType() == TYPE_DATE && !spec.m_periodColumn.IsEmpty())
		q.Where(ibBinOp(ibQueryBinOp::Le, ibCol(spec.m_periodColumn), ibConst(spec.m_to)));
	if (!anyAggregate && spec.m_from.GetType() == TYPE_DATE && !spec.m_periodColumn.IsEmpty())
		q.Where(ibBinOp(ibQueryBinOp::Ge, ibCol(spec.m_periodColumn), ibConst(spec.m_from)));

	// ⭐⭐ DOES ANY FIGURE LOOK BEFORE THE LOWER BOUNDARY? A turnover looks only inside the
	// interval, so everything before its start can be left out of both arms. An opening or a
	// closing balance — and any running form, which accumulates from the first period — needs
	// that history, and the arms have to carry it.
	//
	// 🛑 They did not. The stored arm began at the head split and the movement arm was bounded
	// below by the start of the interval, so for an interval starting INSIDE a grain everything
	// before its start was in neither arm: the opening balance read zero and the closing one
	// lost every earlier posting. Measured 2026-09-16 against the movements themselves, on a
	// correspondence ledger read from 14.07 13:00 to 16.09 11:00 — coffee opened at 0 instead of
	// 45 000 and closed at -41 400 instead of 3 600.
	bool readsHistory = false;
	for (const ibMaterializeReadColumn& c : spec.m_columns)
		if (c.m_when == ibMaterializeWhen::BeforeFrom || c.m_when == ibMaterializeWhen::UpToTo
		    || c.m_agg == ibMaterializeAgg::RunningSum || c.m_agg == ibMaterializeAgg::RunningSumExcludingCurrent)
			readsHistory = true;

	// A plain turnover reads nothing below its interval: every stored row before `from` adds a zero to its group,
	// and with all-zero rows dropped anyway the group is the same without them. Rows handed on as they stand are
	// bounded there outright (above).
	const bool nothingBelowFrom = spec.m_from.GetType() == TYPE_DATE && !spec.m_periodColumn.IsEmpty()
		&& (!anyAggregate || (!readsHistory && spec.m_dropZeroRows));

	// ⭐ WHICH UNIT'S ROWS THE STORED ARM TAKES, where they are kept by several (InStoredUnits) — a condition per
	// unit, each a selection of its own (`half`, below). Its whole days: everything below the floor — or up to the
	// upper boundary's day where nothing is cut — less what the cut below leaves to the movements at the lower
	// boundary, and less what a turnover never reads.
	//
	// These are the stored arm's WHOLE bounds, and the only ones said to it: a second, wider bound on the period
	// beside a unit's own is one an engine may take to the index in its place, and the days of a ten-year interval
	// are then walked for the sake of its first week.
	const bool byUnits = !movedAlone && spec.m_storedRows && !spec.m_storedUnits.empty()
		&& !spec.m_periodUnitColumn.IsEmpty() && !spec.m_periodColumn.IsEmpty();
	std::vector<ibQueryExprPtr> storedUnits;
	if (byUnits) {
		const ibTotalsPeriod day = spec.m_storedUnits.front();

		// Up to the floor; with none and a head cut, to the last row there is (an interval open above).
		std::optional<ibDateTime> upTo;
		if (spec.m_floor.GetType() == TYPE_DATE)
			upTo = spec.m_floor.GetDate();
		else if (spec.m_to.GetType() == TYPE_DATE)
			upTo = spec.m_to.GetDate().BeginOfPeriod(day).BeginOfNextPeriod(day);   // the outer bound: a day begun by then

		std::vector<ibDayRun> days;
		if (spec.m_headSplit.GetType() == TYPE_DATE) {
			if (readsHistory && spec.m_headGrain.GetType() == TYPE_DATE)
				days.push_back({ std::nullopt, spec.m_headGrain.GetDate() });
			days.push_back({ spec.m_headSplit.GetDate(), upTo });
		}
		else if (nothingBelowFrom) {
			const ibDateTime from = spec.m_from.GetDate(), begun = from.BeginOfPeriod(day);
			days.push_back({ begun == from ? from : begun.BeginOfNextPeriod(day), upTo });   // a day begun at `from` or after
		}
		else
			days.push_back({ std::nullopt, upTo });
		storedUnits = InStoredUnits(spec, days, /*asStored*/ !anyAggregate);
	}

	// ⭐ A HALF OF THE ROWS, READ ON ITS OWN — the stored rows or the movements, under what narrows that half: its
	// condition and the caller's filters, in its own WHERE, where an index can take them (the cut below says what
	// this was measured against). Both halves read under ONE name (`rows`), and what they hand up is read under it
	// too: they are separate SELECTs, and the filters were lowered against it — a walk through a reference finds its
	// outer row under that name. Each hands up only what the reading and its walks name.
	std::vector<ibString> carried;
	const auto carry = [&carried](const ibString& name) {
		if (!name.IsEmpty() && std::find(carried.begin(), carried.end(), name) == carried.end())
			carried.push_back(name);
	};
	for (const ibString& k : spec.m_keyColumns) carry(k);
	carry(spec.m_periodColumn);
	carry(spec.m_markColumn);
	for (const auto& b : spec.m_boundaryHead) carry(b.first);
	for (const auto& b : spec.m_boundaryTail) carry(b.first);
	for (const ibMaterializeReadColumn& c : spec.m_columns) { carry(c.m_columnA); carry(c.m_columnB); }
	for (const ibQueryExprPtr& walk : walks)   // asked of what the halves hand up, so handed what it reads
		ibQueryForEachExpr(walk, [&](const ibQueryExpr& e) {
			if (e.m_kind == ibQueryExprKind::Column && e.m_qualifier.IsSameAs(rows, false))
				carry(e.m_name);
		});

	const auto half = [&](const ibQueryExprPtr& narrowed, const ibQueryRelPtr& relation) {
		std::vector<ibQueryProjItem> columns;
		for (const ibString& name : carried)
			columns.push_back(ibQueryProjItem{ ibCol(name), ibString() });
		ibDatabaseQueryBuilder arm;
		arm.From(ibSubquery(relation, rows)).Project(columns);
		arm.Where(narrowed);
		for (const ibQueryExprPtr& f : filters)
			arm.Where(f);
		return arm.Build().m_root;
	};
	// The stored rows unit by unit, and the movements' half after them where there is a cut. No whole day and no
	// movements is a reading of nothing: no row is of no unit.
	const auto storedByUnits = [&](const ibQueryRelPtr& movedHalf) {
		ibQueryRelPtr all;
		for (const ibQueryExprPtr& unit : storedUnits) {
			const ibQueryRelPtr one = half(unit, spec.m_storedRows);
			all = all ? ibUnionAll(all, one) : one;
		}
		if (movedHalf)
			all = all ? ibUnionAll(all, movedHalf) : movedHalf;
		return all ? all : half(ibIsNull(ibCol(spec.m_periodUnitColumn)), spec.m_storedRows);
	};

	// ⭐ BY THE MOVEMENT THERE IS NOTHING TO CUT. Every row is a movement and is counted by itself — the stored rows are
	// not read at all — so only the boundaries are said: an instant, or an instant AND the document at it, exactly as
	// the movement half of a cut says them. The same for the movements handed alone, whatever the grain.
	if (movedAlone) {
		if (!spec.m_movedRows)
			q.Where(ibIsNull(ibCol(spec.m_markColumn), /*negated*/ true));   // the view's movement arm
		if (!spec.m_periodColumn.IsEmpty()) {
			const ibQueryExprPtr period = ibCol(spec.m_periodColumn);
			if (spec.m_to.GetType() == TYPE_DATE)
				q.Where(BoundedByMoment(period, spec.m_to, spec.m_boundaryTail, /*atMost*/ true, spec.m_toExcluding));
			if (spec.m_from.GetType() == TYPE_DATE && !readsHistory)
				q.Where(BoundedByMoment(period, spec.m_from, spec.m_boundaryHead, /*atMost*/ false, spec.m_fromExcluding));
		}
	}

	// ⭐⭐ THE CUT BETWEEN THE ARMS — the one place this whole arrangement can lie.
	//
	// Stored rows are complete up to the grain boundary; movements carry everything after it. Take
	// stored rows BELOW the floor and movement rows from the floor onward and each movement is
	// counted exactly once — by the trigger below the line, by itself above it. Drop the floor and
	// the current grain arrives twice, which reads as a balance that is quietly too large.
	else if (!spec.m_markColumn.IsEmpty() && !spec.m_periodColumn.IsEmpty()) {
		const ibQueryExprPtr period    = ibCol(spec.m_periodColumn);
		const ibQueryExprPtr fromTotal = ibIsNull(ibCol(spec.m_markColumn));

		const bool floored   = spec.m_floor.GetType() == TYPE_DATE;
		const bool headSplit = spec.m_headSplit.GetType() == TYPE_DATE;
		if (!floored && !headSplit) {
			// The question stops at the grain or above it. The movements have nothing to add that
			// the totals do not already hold, so the arm is excluded — one predicate, and the
			// planner never touches that side of the union.
			q.Where(fromTotal);
		}
		else {
			// No floor with a head split: an interval open above. The stored arm runs to its last row and the
			// movements answer the head alone.
			const bool headGrain = readsHistory && headSplit && spec.m_headGrain.GetType() == TYPE_DATE;
			const ibQueryExprPtr inHeadGrain = headGrain
				? ibBinOp(ibQueryBinOp::And,
					ibBinOp(ibQueryBinOp::Ge, period, ibConst(spec.m_headGrain)),
					ibBinOp(ibQueryBinOp::Lt, period, ibConst(spec.m_headSplit)))
				: nullptr;

			// THE STORED ARM TAKES WHOLE GRAINS ONLY, and ends before the floor. A partial grain at
			// either end is the movements' business, because a stored row cannot be asked for half of
			// itself. Which whole grains BEFORE the lower boundary it takes is the question above: none
			// for a turnover, all but the boundary's own grain for a balance.
			ibQueryExprPtr stored = !floored ? fromTotal
				: ibBinOp(ibQueryBinOp::And, fromTotal, ibBinOp(ibQueryBinOp::Lt, period, ibConst(spec.m_floor)));
			if (headGrain)
				stored = ibBinOp(ibQueryBinOp::And, stored, ibNot(inHeadGrain));
			else if (headSplit)
				stored = ibBinOp(ibQueryBinOp::And, stored,
					ibBinOp(ibQueryBinOp::Ge, period, ibConst(spec.m_headSplit)));

			// THE MOVEMENT ARM TAKES THE PARTIAL ENDS -- and only them. Written as one range minus
			// the middle rather than two ranges, because two ranges OVERLAP when the whole interval
			// fits inside a single grain, and an overlap here is a movement counted twice.
			ibQueryExprPtr moved = ibIsNull(ibCol(spec.m_markColumn), /*negated*/ true);

			ibQueryExprPtr ends = floored ? ibBinOp(ibQueryBinOp::Ge, period, ibConst(spec.m_floor)) : nullptr;
			const ibQueryExprPtr head = headGrain ? inHeadGrain
				: headSplit ? ibBinOp(ibQueryBinOp::Lt, period, ibConst(spec.m_headSplit)) : nullptr;
			if (head)
				ends = ends ? ibBinOp(ibQueryBinOp::Or, ends, head) : head;
			moved = ibBinOp(ibQueryBinOp::And, moved, ends);

			// The boundaries themselves: an instant, or an instant AND the document at it. The lower
			// one bounds the arm only when nothing looks before it — otherwise the rows before it are
			// what the balances are made of, and WhenPredicate sorts each to its side.
			if (spec.m_to.GetType() == TYPE_DATE)
				moved = ibBinOp(ibQueryBinOp::And, moved,
					BoundedByMoment(period, spec.m_to, spec.m_boundaryTail, /*atMost*/ true, spec.m_toExcluding));
			if (spec.m_from.GetType() == TYPE_DATE && !readsHistory)
				moved = ibBinOp(ibQueryBinOp::And, moved,
					BoundedByMoment(period, spec.m_from, spec.m_boundaryHead, /*atMost*/ false, spec.m_fromExcluding));

			q.Where(ibBinOp(ibQueryBinOp::Or, stored, moved));

			// ⭐⭐ …AND EACH HALF IS ALSO READ ON ITS OWN, so its bound can ride an index.
			//
			// The cut above is one condition: `(stored AND period < floor) OR (moved AND period >= floor)`.
			// True, and useless to a planner — a bound under an OR is not a bound it can take to an index,
			// so the movement half walked EVERY movement to keep today's, on every reading that stops
			// inside a grain: every balance as of a document, i.e. every posting (measured 2026-09-19 on
			// 203 000 movements: 0.20 s of a 0.26 s balance, against ~0 when the floor reaches the index).
			//
			// The two halves are DISJOINT — the mark is null in one and not null in the other — so the
			// union of the two selections IS the selection by their OR, row for row. Each is given
			// everything that narrows it: its half of the cut, the upper bound, the filters that do not walk.
			// The conditions above stay where they were; over rows already chosen by them they cost
			// nothing and keep this a change of ROAD, not of meaning.
			//
			// ONLY WHERE THE READING HOLDS THE HALVES APART (m_storedRows / m_movedRows) - both registers' readings do.
			// One that names a dressed relation for both (m_view) would have each half select from that same
			// union view: four arms expanded where there were two, the shard fold of the stored arm evaluated
			// twice, and nothing gained, since neither half is any nearer an index than the OR was. It keeps
			// the single selection above, exactly as it was.
			//
			// 🛑 STORED ROWS WITHOUT THE MOVEMENTS CANNOT BE CUT. The relation above holds no movement at all, so
			// the partial grain would be read from nowhere — a balance short of today's postings, silently. The
			// movement rows are null only where the spec could not say what a movement counts for.
			if (spec.m_storedRows && !spec.m_movedRows)
				ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
					_("A reading inside the stored grain was handed the stored rows without the movements to complete them"));
			if (spec.m_movedRows) {
				// The outer bound, said to a half as well.
				const auto upToOuterBound = [&](const ibQueryExprPtr& narrowed) {
					return spec.m_to.GetType() != TYPE_DATE ? narrowed
						: ibBinOp(ibQueryBinOp::And, narrowed, ibBinOp(ibQueryBinOp::Le, period, ibConst(spec.m_to)));
				};
				// Each half of its OWN relation: asked of a union, the stored half still made the engine visit
				// the movements to learn they hold no stored row, and the other way round (measured 2026-09-19:
				// 0.15 s through the union against 0.05 s off the stored rows alone, for the same rows).
				const ibQueryRelPtr movedHalf = half(upToOuterBound(moved), spec.m_movedRows);
				filtersRideInside = true;
				if (byUnits)
					q.From(ibSubquery(storedByUnits(movedHalf), rows));
				else {
					// A turnover's own start (nothingBelowFrom), said to the stored half: the index bounds the
					// period on BOTH sides, and a day's turnovers no longer walk the warehouse's whole history.
					// (With a head split the stored half is already bounded below.)
					if (nothingBelowFrom && !headSplit)
						stored = ibBinOp(ibQueryBinOp::And, stored, ibBinOp(ibQueryBinOp::Ge, period, ibConst(spec.m_from)));
					q.From(ibSubquery(ibUnionAll(half(upToOuterBound(stored), spec.m_storedRows), movedHalf), rows));
				}
			}
		}
	}

	// ⭐ NOTHING TO CUT, AND THE STORED ROWS ARE STILL OF SEVERAL UNITS — the reading that stops on a grain's edge
	// or names no date at all, and the surface with one arm. The same selections, with no movements under them.
	if (byUnits && !filtersRideInside) {
		filtersRideInside = true;
		q.From(ibSubquery(storedByUnits(nullptr), rows));
	}

	// …unless both halves of a cut already carry them: the relation above then publishes only the columns the
	// reading and its walks name, and a filter may name one that is not among them.
	if (!filtersRideInside)
		for (const ibQueryExprPtr& f : filters)
			q.Where(f);
	for (const ibQueryExprPtr& walk : walks)
		q.Where(walk);

	if (anyAggregate) {
		for (const ibQueryExprPtr& k : keys) q.GroupBy(k);
		if (grain) q.GroupBy(grain);   // the period is a key too, once the reading reports per period
		// HAVING is post-aggregation but PRE-window, so it can only test the plain sums. Periodised,
		// the test is done outside instead — see outerNonZero.
		if (nonZero && !periodised) q.Having(nonZero);
	}

	if (!periodised)
		return ibSubquery(q.Build().m_root, alias);

	// ⭐ THE PERIODISED READ HAS AN OUTER LAYER, and it is not decoration: a window is computed after
	// WHERE / GROUP BY / HAVING, so anything that tests a running figure — the lower bound of the
	// interval, the drop-zero rule — has to stand where the window has already been evaluated.
	//
	// The accumulation therefore runs over EVERY period up to the upper bound, including those
	// before the interval, and the rows the reader did not ask for are dropped here. That is what
	// makes the first period's opening balance correct: it is the closing balance of a period the
	// answer never shows.
	ibDatabaseQueryBuilder outer;
	outer.From(ibSubquery(q.Build().m_root, alias + ibT("_acc")));

	if (spec.m_fromGrain.GetType() == TYPE_DATE)
		outer.Where(ibBinOp(ibQueryBinOp::Ge, ibCol(spec.m_periodColumn), ibConst(spec.m_fromGrain)));
	if (spec.m_dropZeroRows && outerNonZero)
		outer.Where(outerNonZero);

	return ibSubquery(outer.Build().m_root, alias);
}

// Does the object a guarded drop targets actually exist? A read, never DDL — so it cannot fail the
// way a speculative DROP does, and the transaction stays intact whatever the answer.
static bool ExistsByProbe(const std::shared_ptr<ibDatabaseLayer>& conn, const ibString& probe)
{
	// "NOT THERE" AND "COULD NOT ASK" ARE OPPOSITE ANSWERS, and this used to return both as `false`.
	// The probe reads a system table, so it does not fail on an absent object — it returns no rows.
	// It fails when the TRANSACTION is already broken, and then every later probe fails too: each one
	// reports "absent", each guarded DROP is skipped, and the views and triggers stay standing over
	// the table the apply is about to drop. The database then refuses with "there are 1 dependencies"
	// and the first fault arrives disguised as a second, unrelated one.
	//
	// So a probe that cannot run RAISES. That is the honest reading, and it is also the one that
	// stops the restructuring where the fault is instead of letting it walk on half-applied.
	ibDatabaseResultSet* rs = nullptr;
	try {
		rs = conn->RunQueryWithResults(ibT("%s"), probe);   // a statement is data, not a format (ibRunRendered)
	}
	catch (const ibCoreException&) {
		conn->ResetErrorCodes();
		throw;
	}
	const bool found = (rs != nullptr && rs->Next());
	if (rs != nullptr)
		conn->CloseResultSet(rs);
	conn->ResetErrorCodes();
	return found;
}

// Execution stays at the level that rendered the text — the same arrangement as
// ibDatabaseQueryBuilder running what it built. No SQL string crosses out of L2-2.
bool ibMaterializeSql::Apply(const std::shared_ptr<ibDatabaseLayer>& conn) const
{
	// A drop must not be ATTEMPTED unless the object is there. Swallowing the failure is not
	// enough: on Firebird a failed DDL rolls the transaction back, so dropping something that was
	// never created takes the entire restructuring down — the first apply would destroy itself,
	// and every later statement would run in a dead transaction.
	//
	// So a guarded drop asks first. (Every engine carries the guard now, IF EXISTS or not — the same probe
	// answers IsInstalled; see databaseLayer.h.)
	for (const ibRenderedStatement& s : m_drop) {
		if (!s.m_guard.IsEmpty() && !ExistsByProbe(conn, s.m_guard)) {
			// ⚠ A SKIPPED DROP IS THE ONE WAY AN OBJECT SURVIVES A TABLE IT DEPENDS ON. The probe says
			// "not there", the drop is passed over, and if the probe was wrong the view stays standing
			// over a table the differ is about to remove — which surfaces much later, and elsewhere, as
			// "cannot delete TABLE …: there are 1 dependencies". The skip is silent by design (a first
			// apply has nothing to drop); this note is here so the silence is not mistaken for proof.
			continue;
		}
		// "Never fatal" has to hold however the DRIVER reports the failure — and it is the
		// EXCEPTION that reports it. See the note on the create loop below.
		try {
			conn->RunStatement(s.m_sql);
		}
		catch (const ibCoreException&) {
			conn->ResetErrorCodes();   // the object was not there — that is the normal first apply
		}
	}

	// A failed CREATE is real: the maintenance would silently not exist, and the totals would drift
	// from the movements with nothing to signal it.
	//
	// FAILURE IS AN EXCEPTION, NOT A RETURN CODE — this loop used to test
	// `== DATABASE_LAYER_QUERY_RESULT_ERROR` and got BOTH halves wrong:
	//   * that constant is 0, while RunStatement returns the AFFECTED-ROW COUNT — which for DDL
	//     (CREATE TRIGGER / CREATE VIEW) is legitimately 0. So every successful create read as a
	//     failure and Apply returned false having installed the bundle perfectly.
	//   * a real failure never reaches the comparison anyway: the driver throws
	//     (ibDatabaseErrorReporter::ThrowDatabaseException), which makes the `return …_ERROR`
	//     line inside SQLite's DoRunQuery dead code.
	// Both surfaced together on the first apply against a clean in-memory database — first the
	// unguarded DROP threw, then, with that caught, every CREATE "failed" at zero rows.
	// Caught 2026-08-02 by tests/test_totalsNumericParity.cpp.
	//
	// ⭐⭐ AND IT IS NOT SWALLOWED HERE. It used to be, turned into `false`, and `false` became a status
	// nobody read — so a CREATE TRIGGER that could not compile ended like one that succeeded and the
	// apply walked on, saving the application over a schema it had failed to build.
	//
	// It travels as a QUERY-layer failure, not as a database one, and the distinction is the whole
	// point of the variety: the engine merely REPORTED the fault, it did not commit it. The trigger
	// body is text WE generated, and "Column unknown NEW.FLDnnnn_RTRef" says our declaration named a
	// column our own schema does not carry — a translation failure by any reading. Typed as a DB
	// fault it would inherit DB retry semantics (docs/private/exceptions.md §3), and retrying a mistranslation
	// is an infinite loop.
	//
	// The driver's message rides along verbatim, because it names the exact column and no summary of
	// ours could. A refusal is an exception (docs/private/exceptions.md §5a).
	// AND THE STATEMENT TRAVELS WITH IT. The driver names the fault ("expression evaluation not
	// supported") but not what it was evaluating, and the maintenance is the ONE place where the
	// failing text is OURS — a trigger body this level rendered a moment ago. Reported without it,
	// the message arrives with nothing to look at and nothing to grep: the maintenance is also the
	// only DDL that does not pass through ibExecuteDdl, so no log holds a copy either.
	for (const ibRenderedStatement& s : m_create) {
		try {
			conn->RunStatement(s.m_sql);
		}
		catch (const ibCoreException& err) {
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			                               ibString::Format(ibT("%s\n\nstatement:\n%s"),
			                                                err.GetErrorDescription(), s.m_sql));
		}
	}
	return true;
}

// Do these two declarations produce the SAME bundle on this engine? Answered by rendering both and
// comparing the text — the same test ibApplyMaterialization uses to decide it has nothing to do, so
// there is one definition of "unchanged" rather than a second one written in terms of struct fields.
// A caller above uses it to decide what to TELL the user; it never decides what to run.
bool ibMaterializationEquivalent(const std::shared_ptr<ibDatabaseLayer>& conn, const ibMaterializeSpec& a,
                                 const ibMaterializeSpec& b)
{
	const ibMaterializationDialect* mat = conn->GetMaterializationDialect();
	if (mat == nullptr)
		return true;   // nothing is maintained here, so nothing can differ
	return RenderMaterialization(a, mat, conn->GetDialect()).CreateText()
	    == RenderMaterialization(b, mat, conn->GetDialect()).CreateText();
}

bool ibCanMaterialize(const std::shared_ptr<ibDatabaseLayer>& conn)
{
	return conn != nullptr && conn->GetMaterializationDialect() != nullptr;
}

bool ibMaterializeSql::IsInstalled(const std::shared_ptr<ibDatabaseLayer>& conn) const
{
	if (m_create.empty())
		return true;   // nothing is supposed to exist, so nothing can be missing
	for (const ibRenderedStatement& s : m_drop)
		if (!s.m_guard.IsEmpty() && !ExistsByProbe(conn, s.m_guard))
			return false;
	return true;
}

ibMaterializeApply ibApplyMaterialization(const std::shared_ptr<ibDatabaseLayer>& conn, const ibMaterializeSpec& spec,
                                          const ibMaterializeSpec* previous)
{
	// Both dictionaries come off the connection HERE. A caller that had to fetch them first would
	// be a caller that knows what a dialect is — and the point of this level is that nothing above
	// it does.
	const ibMaterializationDialect* mat = conn->GetMaterializationDialect();
	const ibMaterializeSql sql = RenderMaterialization(spec, mat, conn->GetDialect());
	if (sql.IsEmpty())
		return ibMaterializeApply::Unchanged;   // nothing to maintain on this driver

	// UNCHANGED and INTACT — leave it alone. Dropping and recreating an identical bundle is not
	// merely wasted DDL: on an engine that invalidates dependent plans it costs every register on
	// every apply, and it makes the change log claim work that did not happen.
	if (previous != nullptr) {
		const ibMaterializeSql was = RenderMaterialization(*previous, mat, conn->GetDialect());
		if (was.CreateText() == sql.CreateText() && sql.IsInstalled(conn))
			return ibMaterializeApply::Unchanged;
	}

	// Apply RAISES when it cannot install the bundle — so reaching this line means it is installed,
	// and there is no failing value to answer with (docs/private/exceptions.md §5a).
	sql.Apply(conn);
	return ibMaterializeApply::Rebuilt;
}

bool ibDropMaterialization(const std::shared_ptr<ibDatabaseLayer>& conn, const ibMaterializeSpec& spec)
{
	const ibMaterializationDialect* mat = conn->GetMaterializationDialect();
	if (mat == nullptr || spec.m_table.IsEmpty() || spec.m_source.IsEmpty()) {
		// ⚠ THREE DIFFERENT FACTS LEAVE BY THE SAME DOOR, AND THE ANSWER IS "nothing to drop" FOR ALL
		// THREE. A driver with no materialization has genuinely nothing here; a spec with no table or
		// no source is a spec that was never FILLED IN, and that is not the same statement — it reads
		// as "nothing was installed" while an object may well be standing over a table the differ is
		// about to remove ("cannot delete TABLE …: there are 1 dependencies"). Kept because a caller
		// that hands over an empty spec has nothing this function could act on either way; noted
		// because the emptiness is an assumption about the CALLER, not knowledge about the database.
		return true;   // nothing was ever installed here
	}

	ibMaterializeSql sql;
	RenderDrops(sql, spec, *mat);
	return sql.Apply(conn);   // drops only — Apply's guards keep a missing object from failing the transaction
}
