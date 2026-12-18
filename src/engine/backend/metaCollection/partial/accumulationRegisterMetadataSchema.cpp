////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : accumulation register — the derived TOTALS bundle declaration (L3-2)
////////////////////////////////////////////////////////////////////////////

#include "accumulationRegister.h"

#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/query/queryColumn.h"
#include "backend/query/columnLayout.h"                          // DescribeColumnLayout -- physical fields WITH their canonical types
#include "backend/query/tempTableQueryable.h"                       // ibSchemaTableQueryable — the totals table as a source
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/query/provider/database/registerQueryLowering.h"  // ibRegValueField
#include "backend/databaseLayer/databaseMaterializeBuilder.h"      // ibCanMaterialize — ask L2-2, never a dialect
#include "backend/appData.h"                                        // db_query

// THE RECORD TYPE IS STORED — every movement's own column, and the totals' triggers compare with it as text.
static_assert(eExpense == 0 && eReceipt == 1, "a movement's record type is a stored number");

// ============================================================================
// What this file DECLARES (it renders nothing):
//
//   mov      — the movements, contributed by the base. SOURCE data: dumped, restored, never derived.
//   totals   — one row per (period, dimensions), holding each resource as a RECEIVED / SPENT pair.
//              DERIVED: never moved, regenerated on demand, kept current by trigger.
//   3 views  — the read surface. Ordinary relations upstream; the materialisation is what they hide.
//
// Why the pair rather than one signed column: a net cannot be taken apart again. A period that
// received 100 and spent 100 is indistinguishable from a period with no movement at all, and the
// register already reports receipt and expense separately today. Two stored columns, and every
// reported figure derives from them — turnover is their difference, the balance is the running sum
// of that difference.
//
// Everything below speaks L2-2's vocabulary (Value / Difference / RunningSum). The words "balance"
// and "turnover" appear only in COLUMN NAMES, which is metadata's business; the layer that renders
// the SQL never learns them, so an accounting register composes the same primitives into its own
// tables without changing anything underneath.
// ============================================================================

// ⭐⭐ THE STORED NAME OF A FIGURE COLUMN — `<the resource's own field>_<figure>`, spelled HERE and only
// here, for BOTH sides of the one contract: the CREATE VIEW that makes the column, and the source a query
// reads that view through (GetViewQueryable). From the resource's FIELD, never its user name: the name
// reaches CREATE VIEW as an identifier, and a Cyrillic one took the whole apply down.
//
// 🛑 THE TWO SIDES WERE SPELLED APART, AND ONLY ONE OF THEM MOVED. cb1edbae took the view's columns from
// the user name to the field (`fld1410_N_Turnover`) and left the source on the user name
// (`Amount_Turnover`), so after the next apply every report over the turnovers asked the view for a
// column it no longer had — `-206 Column unknown AMOUNT_TURNOVER`, "Fixed assets statement", measured
// 2026-09-10. A base not applied since still had the old view and kept working, which is why it read as a
// report that broke by itself.
static ibString ibAccumFigureField(const ibString& resourceField, const ibString& figure)
{
	return resourceField + ibT("_") + figure;
}

void ibValueMetaObjectAccumulationRegister::ContributeTables(ibSchemaSnapshot& out) const
{
	// The movements table, its indexes and its columns.
	ibValueMetaObjectRegisterData::ContributeTables(out);

	// A turnover-only register carries no record type, so nothing signs its movements: there is no
	// expense side and no balance to run. It still gets totals — just the single accumulating
	// column and no balance views.
	const bool withSign = (GetRegisterType() == ibRegisterType::eBalances);

	// A register with NO RESOURCES has nothing to total: movements can be written, but no figure
	// will ever be accumulated from them and every report over it reads empty.
	//
	// WARN rather than refuse. It is a legitimate intermediate state — a register is built up over
	// several edits, and blocking the update would force the whole shape to be finished before it
	// could be applied once. But it is also a state nobody wants to KEEP, and silence about it is
	// how one ships: the movements record fine, and the emptiness only shows up in a report much
	// later. The warning is what makes the difference between "not finished yet" and "quietly
	// broken" visible at the moment it is created.
	if (GetResourceArrayObject().empty()) {
		RestructureWarning(ibString::Format(
			_("Register '%s' has no resources: no totals are maintained for it"), GetName()));
		return;
	}

	const ibString totalsName  = GetRegisterTableNameDB();
	const ibString periodField = ibRegValueField(GetRegisterPeriod());

	// ⭐⭐ THE INACTIVE KIND'S TABLE IS DECLARED TOO — EMPTY, AND WITHOUT MAINTENANCE.
	//
	// Both totals objects are PREDEFINED: whichever kind the register is, the other one is still in
	// the application and visible to both sides of every diff. Declaring only the active table made
	// the two disagree — object present, table absent — and the disagreement outlived a save:
	// switching the kind dropped one table, switching back produced "alter" rather than "create"
	// (the baseline still knew the object), so nothing re-created it and the maintenance was built
	// against a table that was gone. Exactly what the accounting register's credit side did.
	//
	// An empty relation costs storage and nothing else. Only the MAINTENANCE follows the setting,
	// which is what the setting means: the inactive kind accumulates nothing, so nothing writes here.
	{
		const ibRegisterType idleKind = (GetRegisterType() == ibRegisterType::eBalances)
			? ibRegisterType::eTurnovers : ibRegisterType::eBalances;
		if (const ibValueMetaObjectTotals* idle = GetTotalsObject(idleKind)) {
			ibSchemaTable& idleTable = out.Shared(idle->GetAppMetaId(), GetRegisterTableNameDB(idleKind));
			idleTable.Scaffold(ibBackendColumnRawDB::Date(periodField));
			for (const auto dimension : GetDimensionArrayObject())
				idleTable.Add(dimension->GetQueryColumn());
		}
	}

	// The identity comes from the totals METAOBJECT of the active kind — a real metaId, unique by
	// construction, stable across saves.
	const ibValueMetaObjectTotals* totals = GetTotalsObject();
	ibSchemaTable& t = out.Shared(totals->GetAppMetaId(), totalsName);

	// --- structure: the period, the dimensions, and a stored pair per resource -----------------
	const std::shared_ptr<const ibBackendQueryColumn> periodCol = t.Scaffold(ibBackendColumnRawDB::Date(periodField));
	// The UNIT a row is kept at — the totals keep every unit of ibRegTotalsUnits, each its own rows. An IDENTITY
	// rather than scaffold, for the shard column's reason (ibRegSplitIntoKey): a base built before it gets it by
	// ALTER. Numbered over the period (ibRegDerivedColumnId), whose own number is free here: the period is scaffold.
	const std::shared_ptr<const ibBackendQueryColumn> unitCol = ibBackendColumnRawDB::Number(PeriodUnitColumnName(),
		ibRegDerivedColumnId(GetRegisterPeriod()->GetColumnId()), /*precision*/ 2);
	t.Add(unitCol);
	for (const auto dimension : GetDimensionArrayObject())
		t.Add(dimension->GetQueryColumn());   // same physical fields as the movements, so a trigger reads NEW.<field> directly

	// ⭐ THE UNIT OPENS THE KEY, the period after it. A reading takes each unit's rows by the unit and a range of
	// the period (ibMaterializeReadSpec::m_storedUnits): the years before a date are `unit = Year AND period < …`,
	// one range of this index. Opened by the period, that range held every unit's rows — the years were found
	// by walking the days. The upsert names every column of the key and rides it in either order.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols;
	keyCols.push_back(unitCol);
	keyCols.push_back(periodCol);
	for (const auto dimension : GetDimensionArrayObject())
		keyCols.push_back(dimension->GetQueryColumn());

	// SPLIT TOTALS: the shard column joins the KEY, which is what makes several physical rows
	// legal for one logical key. It exists only when the switch is on — turning the switch changes
	// the key shape, so it takes an Apply, and the regenerator rebuilds the table because a
	// re-keyed row cannot be migrated in place.
	//
	// The shard column carries an IDENTITY rather than being scaffold: turning the switch ADDS a
	// physical column to an existing table (and turning it back REMOVES one), and scaffold columns
	// are created with their table and never migrated. Without the id the differ would rebuild the
	// key around a column it never created.
	//
	// The totals object's own metaId names it. There is exactly one shard column per totals table and
	// it belongs to that table, so the table's identity IS the column's — a table id and a column id
	// are matched in different places and cannot be confused for one another.
	const bool split = IsTotalsSplitEnabled();
	const bool sharded = ibRegSplitIntoKey(t, totals, ShardColumnName(), split, keyCols);

	// The key is DECLARED here; how the engine is made to hold it unique is decided by
	// ibDeclareDerivedKey, because that answer depends on the engine rather than on the register — an
	// index has a segment ceiling, a reference dimension is three physical fields, and five reference
	// dimensions already pass Firebird's sixteen. Past the ceiling the identity moves into a hash
	// column and the match still runs over the key columns themselves.
	// The hash column, when there is one, is a virtual column of the totals object (ibRegDerivedColumnId).
	ibDeclareDerivedKey(t, totalsName, keyCols, ibRegDerivedColumnId(totals->GetAppMetaId()));

	// ⭐⭐ AND AN INDEX A READING CAN RIDE — the dimensions FIRST, the period after them.
	//
	// The key above opens with the unit and the period, which is right for a reading of every key. A READING
	// of one names the other end — "the balance of THIS warehouse, of THESE items, up to a moment" is
	// equalities on the dimensions and a range on the period — and an index that opens with the period
	// cannot serve it: every balance of one warehouse walked the totals of all of them,
	// through the whole history, on every posting (measured 2026-09-19 on three months of a
	// ten-warehouse base: 0.15 s for one warehouse's balances straight off this table, 0.06 s with this
	// index — and with it the cost stops growing with the NUMBER of warehouses at all).
	//
	// As many leading DIMENSIONS as the engine's index will hold beside the period (ibDeclareLookupIndex), in
	// the order they are declared — which is the order their author reads them in, most general first. The
	// period CLOSES the index whatever is cut: cut from the end it was the period that went first, and a
	// register with many dimensions got an index that narrowed by them and then walked the whole history.
	//
	// The UNIT stands between them: a reading asks for one unit's rows — an equality, as a dimension is.
	//
	// A register with NO dimensions has nothing to put first: the index would be the unit and the period, which
	// is how the key above already opens - one more index for the trigger to keep, serving no reading.
	//
	// …and each dimension has an index of its own beside it (ibRegDeclareCutIndexes): `_DL` serves a reading of the
	// leading dimensions, a reading by any other one rides its own.
	if (!GetDimensionArrayObject().empty()) {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> readCols;
		for (const auto dimension : GetDimensionArrayObject())
			readCols.push_back(dimension->GetQueryColumn());
		ibRegDeclareCutIndexes(t, totalsName, readCols, unitCol, periodCol);
		readCols.push_back(unitCol);
		ibDeclareLookupIndex(t, totalsName + ibT("_DL"), readCols, /*closing*/ periodCol);
	}

	ibSchemaMaterialize& m = t.Derived(GetQueryable());
	m.Split(sharded ? kTotalsShardCount : 1u);   // the COLUMN decides, not the setting -- see ibRegSplitIntoKey

	// STORED GRANULARITY = DAY, and the choice is load-bearing rather than a default.
	//
	// It is the FLOOR on what can ever be read back: a projection is derivable only into a unit no
	// finer than the stored one. Store by month and PeriodDay / PeriodWeek / PeriodTenDays — and
	// every sub-day unit — become unanswerable, because the information no longer exists. Six of the
	// ten units we expose would be dead.
	//
	// Store by second and the totals table degenerates into a copy of the movements: one row per
	// movement, no compression, no point.
	//
	// Day is where compression is still large (a key usually sees many movements a day) while the
	// coverage includes everything an accounting register is actually asked — day and coarser.
	// Sub-day readings are served by the MOVEMENTS, which is also where per-recorder and per-record
	// granularity comes from; that is the boundary the enum draws.
	//
	// It wants to become a per-register property: a register posted once a month per key gains
	// nothing from daily rows, and one that must answer hourly cannot use them. Introducing it later
	// is a property plus a regeneration — the mechanism already reads this value rather than assuming.
	//
	// …AND THE COARSER UNITS ARE KEPT BESIDE IT (ibRegTotalsUnits, Day first), each a row of its own under the
	// unit column, so a later reading takes a year as one row instead of folding its days.
	m.Period(periodField, PeriodUnitColumnName(), GetRegisterPeriod()->GetQueryColumn(), ibT("{row}.") + periodField,
		std::vector<ibTotalsPeriod>(std::begin(ibRegTotalsUnits), std::end(ibRegTotalsUnits)));

	// ⭐⭐ AN INACTIVE MOVEMENT EXISTS AND COUNTS FOR NOTHING.
	//
	// Active is what separates a record that is THERE from a record that is IN FORCE: an entry
	// written but not in effect still occupies its row, still shows in the register, and must not
	// move a single figure. Flip the flag and the same row starts counting — nothing is rewritten,
	// the totals simply include it from then on.
	//
	// Declared as the delta's GUARD, which is the one place that meaning belongs: the trigger then
	// accumulates only what is in force, and the movement arm of the view reads under the same
	// condition. Filtering it in each READING instead would be the same rule written in as many
	// places as there are readings — and the day one of them forgot, an inactive entry would show up
	// in exactly one report.
	//
	// ⚠ THE GUARD IS AN EXPRESSION, AND IT HAS TO BE A BOOLEAN ONE. A "boolean" attribute is stored as
	// a SMALLINT, so `WHERE NEW.fld…_B` is a field where a condition is required — Firebird answers
	// "invalid usage of boolean expression" and the whole CREATE TRIGGER fails, taking the
	// restructuring that emitted it down with it. The comparison is written out for that reason, and
	// the cost of getting it wrong is asymmetric: nothing READS wrong, the APPLY does not finish.
	ibRegGuardInForce(m, GetRegisterActive());

	// THE DIMENSIONS, AND ONLY THEY. `Key` names the parts of the identity that are read off a
	// movement row VERBATIM — the period and the shard are declared by `Period()` and `Split()`
	// above precisely because neither is: the period is a truncation of the movement's instant to
	// the stored grain, and the shard is an expression over the connection. The movements table has
	// no shard column at all.
	//
	// So the three are held apart on purpose, and whoever needs the WHOLE key composes it in this
	// order — period, its unit, dimensions, shard. `KeyColumnValues`
	// (databaseMaterializeBuilder.cpp) does exactly that for the trigger, and the rebuild does the same for its upsert.
	//
	// 🛑 Handing `keyCols` here instead — the table's whole key, right for the unique index below —
	// emitted each of those two twice: `NEW.shard_` (a column that does not exist, so CREATE TRIGGER
	// failed and took the restructuring with it) and the period once truncated and once raw.
	for (const auto dimension : GetDimensionArrayObject())
		m.Key(dimension->GetQueryColumn());

	// --- the stored columns + what a movement contributes to each ------------------------------
	struct Pair { ibString m_in, m_out, m_name; };
	std::vector<Pair> pairs;

	for (const auto res : GetResourceArrayObject()) {
		const ibString resField = ibRegValueField(res);
		const ibString inName   = resField + ibT("_In");
		const ibString outName  = resField + ibT("_Out");

		// Accumulating columns carry an IDENTITY (not scaffold), so the differ can add and drop them
		// as the register gains resources or switches type. A scaffold field is created with its
		// table and never migrated — which would mean a register whose resources changed kept a
		// totals table shaped for the old ones. The two ids derive from the resource's own metaId,
		// so they are stable across saves and unique within the table — the second one a VIRTUAL
		// column's, synthetic (ibRegDerivedColumnId): negative, so no metaId can be it. (It was the
		// metaId with a high bit set, a range nobody had claimed yet rather than one nobody can; the
		// id is not stored, both snapshots compute it, so the change moved no column.)
		// The figure is stored in the RESOURCE's own type (ibRegAccumulatorColumn) — declared flat it was
		// NUMERIC(18,0), so a resource carrying a fraction lost it on the way INTO the totals.
		const ibQueryId idIn  = res->GetColumnId();
		const ibQueryId idOut = ibRegDerivedColumnId(res->GetColumnId());

		if (!withSign) {
			// No record type — nothing signs a movement, so there is no expense side to keep apart.
			const std::shared_ptr<const ibBackendQueryColumn> c = ibRegAccumulatorColumn(t, inName, idIn, res);
			m.Accumulate(c, ibT("{row}.") + resField, ibQueryColumnExpr::Col(res->GetQueryColumn()));
			// 🛑 THE THIRD FIELD IS THE PHYSICAL BASE OF THE VIEW'S COLUMNS (ibAccumFigureField), so
			// it becomes a REAL SQL IDENTIFIER in CREATE VIEW and must be ASCII. Spelled from the
			// resource's USER name, a Cyrillic resource took the whole apply down on Firebird: the
			// deferred CREATE VIEW was refused ("Dynamic SQL Error"), the failed maintenance rolled
			// back, and UndoCreatedTables' DROP then deadlocked against the unclosed cursor — an
			// apply that hung at 0% CPU with nothing to read (2026-08-30, on an import that
			// carried Cyrillic resource names).
			//
			// ⭐ The user name stays the LOGICAL query name on the read side — the query layer already
			// maps it to the physical field, which is this file's own principle: the SQL layer does
			// not know words.
			pairs.push_back({ inName, ibString(), resField });
			continue;
		}

		const std::shared_ptr<const ibBackendQueryColumn> cIn  = ibRegAccumulatorColumn(t, inName,  idIn,  res);
		const std::shared_ptr<const ibBackendQueryColumn> cOut = ibRegAccumulatorColumn(t, outName, idOut, res);

		// The record type splits one movement into the two sides. The accumulate stays
		// UNCONDITIONAL — only the VALUE branches — so the trigger needs no procedural IF and the
		// delta template stays the same one every engine uses.
		//
		// ⚠ THE TAG IS THE ENUM'S ORDINAL, AND IT IS NOT ZERO FOR RECEIPT. `ibRecordType` declares
		// Expense first, so a movement stores 0 for an EXPENSE — while the column below is published
		// as `<Res>_Receipt` and the balance is computed as In − Out. Comparing against 0 therefore
		// filed every receipt as an expense and inverted the sign of every balance and turnover.
		//
		// Spelled through the enum rather than a literal, so the two can no longer disagree: what
		// goes into the receipt column is the movement whose record type IS Receipt.
		const ibString recField = ibRegValueField(GetRegisterRecordType());
		const int receiptTag = static_cast<int>(ibRecordType::eReceipt);
		const ibString receiptTagText = ibString::Format(ibT("%i"), receiptTag);

		// 🛑⭐⭐ THE REBUILD COMPARES A VALUE, AND IT HAS TO BE THE ENUM'S. The trigger text above reads the
		// raw ordinal and is right; the rebuild's condition goes through the query layer, which compares a
		// TYPED column by its tag AND its value — and `ibValue(receiptTag)` is a NUMBER, whose tag no
		// movement carries. So the condition was false for every row: every rebuild of the totals filed
		// every movement as an expense, and the balance came back as minus the sum of all movements
		// (measured 2026-09-15 on a copy: -62411 from the totals against 36131 - 26280 = 9851 from the
		// movements) — silently, after any change that rebuilds the table. Asked with the Receipt VALUE,
		// the rebuild and the trigger now count the same movement on the same side.
		const ibValue receipt = ibValue::CreateEnumObject<ibValueEnumAccumulationRegisterRecordType>(ibRecordType::eReceipt);

		m.Accumulate(cIn,  ibT("CASE WHEN {row}.") + recField + ibT(" = ") + receiptTagText + ibT(" THEN {row}.") + resField + ibT(" ELSE 0 END"),
			ibQueryColumnExpr::Case(
				{ { ibQueryPredicate::Leaf(ibQueryCondition{ GetRegisterRecordType()->GetQueryColumn(), ibQueryFilterOp::Equal, receipt }),
				    ibQueryColumnExpr::Col(res->GetQueryColumn()) } },
				ibQueryColumnExpr::Const(ibValue(0.0))));
		m.Accumulate(cOut, ibT("CASE WHEN {row}.") + recField + ibT(" = ") + receiptTagText + ibT(" THEN 0 ELSE {row}.") + resField + ibT(" END"),
			ibQueryColumnExpr::Case(
				{ { ibQueryPredicate::Leaf(ibQueryCondition{ GetRegisterRecordType()->GetQueryColumn(), ibQueryFilterOp::Equal, receipt }),
				    ibQueryColumnExpr::Const(ibValue(0.0)) } },
				ibQueryColumnExpr::Col(res->GetQueryColumn())));

		pairs.push_back({ inName, outName, resField });   // physical base — see the note above
	}

	// --- the totals table AS A SOURCE -----------------------------------------------------------
	// This table is declared BY a metaobject but is not one, so nothing else vends a queryable for
	// it — and the door needs one to read or write anything. Both L3-4 operations gate on exactly
	// that (`m_queryable == nullptr` -> "nothing to do"), so without this binding regeneration and
	// the shard fold are unreachable code: they return success having touched nothing.
	//
	// Bound HERE, after every column exists, and built from the table's OWN declaration — the
	// scaffold period plus every logical column — so the source cannot drift from the schema it
	// describes. The physical TABLE, deliberately, not one of the views below: a view sums the
	// shards away, and the fold's whole business is the individual shard rows underneath.
	//
	// It is handed `keyCols` — the same list the unique index above is built from — so the table
	// answers for its own identity and nothing downstream has to reassemble one.
	ibRegSelfSourceFromDeclaration(t, GetMetaData(), keyCols);

	// --- the read views, composed from L2-2 primitives ------------------------------------------
	// TURNOVERS — per period: what came in, what went out, and the net.
	//
	// ⭐ AND THE READINGS THAT FOLD (a balance, a turnover) read the same two arms AS THEY STAND — not
	// through this view, whose coarser units and shard fold they would pay for per row and never name, and
	// not through a second view either: ibRegFillTotalsRows renders the arms of THIS declaration as relations
	// over the two tables, so nothing more has to exist in a base for them.
	{
		ibMaterializeView& v = m.View(GetTurnoverViewName(), /*withPeriod*/ true);

		// ⭐⭐ THE SECOND ARM: THIS VIEW ALSO CARRIES THE MOVEMENTS.
		//
		// A maintained total is complete only down to the grain it is stored at (a day). Everything
		// that happened INSIDE the current day is in the movements and nowhere else — so a balance
		// "at noon" is the stored total at midnight plus this morning's movements, and there is no
		// third place to get the second half from.
		//
		// Rather than a second relation and a fold in memory, the view offers both halves as ONE
		// relation: the stored rows UNION ALL the movements, each movement contributing exactly what
		// it contributed to the total (the same delta expressions the trigger accumulates through).
		// A reader takes stored rows BELOW the grain boundary and movement rows above it, so nothing
		// is counted twice; ask a question at the grain or coarser and the movement arm matches
		// nothing at all.
		//
		// The recorder and the line number ride along because they are what makes a row's own
		// identity readable — and what a boundary INSIDE one instant compares against, when three
		// documents share a date and have to be told apart.
		if (HasMovementArm()) {
			v.m_withMovements = true;
			// Name AND type — the stored arm stands a CAST null in their place (see the accounting
			// register's twin of this block, and ibMaterializeView::m_movementColumns).
			for (const ibColumnSlot& s : DescribeColumnLayout(*GetRegisterRecorder()->GetQueryColumn()))
				v.m_movementColumns.push_back({ s.m_name, s.m_type });
			for (const ibColumnSlot& s : DescribeColumnLayout(*GetRegisterLineNumber()->GetQueryColumn()))
				v.m_movementColumns.push_back({ s.m_name, s.m_type });
		}

		for (const Pair& p : pairs) {
			v.m_columns.push_back({ ibAccumFigureField(p.m_name, ibRegFigure::Receipt),  p.m_in,  ibString(), ibMaterializeAgg::Value });
			if (p.m_out.IsEmpty()) {
				v.m_columns.push_back({ ibAccumFigureField(p.m_name, ibRegFigure::Turnover), p.m_in, ibString(), ibMaterializeAgg::Value });
				continue;
			}
			v.m_columns.push_back({ ibAccumFigureField(p.m_name, ibRegFigure::Expense),  p.m_out, ibString(), ibMaterializeAgg::Value });
			v.m_columns.push_back({ ibAccumFigureField(p.m_name, ibRegFigure::Turnover), p.m_in,  p.m_out,    ibMaterializeAgg::Difference });
		}
	}

	if (!withSign)
		return;   // no sign, no balances

	// BALANCE — no period column at all: this answers "what is on hand", folded over every period.
	// dropZeroRows, because no stock means NO ROW — a row of zeros would list every item ever
	// traded instead of the ones actually held.
	{
		ibMaterializeView& v = m.View(GetBalanceViewName(), /*withPeriod*/ false, /*dropZeroRows*/ true);
		for (const Pair& p : pairs)
			v.m_columns.push_back({ ibAccumFigureField(p.m_name, ibRegFigure::Balance), p.m_in, p.m_out, ibMaterializeAgg::Difference });
	}

	// There is NO third view for balance-and-turnovers. It is not a third thing to store — it is
	// the opening balance, the turnovers of the interval, and the closing balance, which is how
	// anyone builds that report by hand: take the balance entering the period, the movements
	// within it, and the balance leaving it. All three come from the TURNOVERS view in a single
	// grouped pass with conditional sums (see ibBalanceAndTurnoverQueryable::GetSourceRelation).
	//
	// Dropping it removed a window function, and with it the one genuinely unfinished corner of
	// sharding: a running balance over shards is fiddly, an ordinary SUM over shards is not. The
	// gap closed by DELETING the construct that created it rather than by finishing it.
}

// ============================================================================
// The views AS SOURCES.
//
// A view is an ordinary named relation, so L3 needs nothing new to read one: ibDbTempTableQueryable
// already models exactly that — a table name plus generic columns, read by the standard physical
// provider. That is the payoff of the bridge. Everything a reader does to these — filter, join,
// page, restrict by role — is the engine's own machinery, and nothing upstream can tell that the
// numbers come from a trigger-maintained table split across shards.
// ============================================================================

bool ibValueMetaObjectAccumulationRegister::HasMaterializedViews() const
{
	// Presence of the driver's materialization dialect IS the capability: without it no view was
	// ever created, so a reader must fall back to live aggregation rather than query a relation
	// that does not exist.
	return ibCanMaterialize(db_query);
}

std::shared_ptr<const ibBackendQueryable> ibValueMetaObjectAccumulationRegister::GetViewQueryable(
	const ibString& viewName, ibViewShape shape) const
{
	// One question, asked once: the turnovers view carries the period column, the balance
	// views do not. (There was a `withBalances` twin here, never read — it was just this
	// predicate negated, so the shape it described is the `else` of every `if (withPeriod)`.)
	// ⚠ BALANCE-AND-TURNOVERS CARRIES THE PERIOD TOO. It reports a row PER PERIOD — that is the whole
	// point of it, and the reference shape has `Period` and its coarser projections exactly as the
	// turnovers do. Only a plain BALANCE has none: it is one moment, not an interval cut into units,
	// so there is nothing for a period column to say.
	const bool withPeriod = (shape == ibViewShape::Turnovers
	                      || shape == ibViewShape::BalanceAndTurnovers);

	// ⚠⚠ THE CACHE IS KEYED BY WHAT IT WAS BUILT FROM, not merely by name — and both halves of that
	// rule now live in `ibRegSurfaceCache` (registerQueryLowering.h), because all three surface
	// builders needed them and only the KEY and the COLUMNS differ.
	//
	// The rule it protects, kept here because this is where it was learned: a view is built from the
	// register's dimensions and resources, which are read into the metaobject at LOAD time. Asked once
	// before they are there, a name-keyed cache answers with a table holding nothing but the period
	// columns — for the life of the session. It was not even a stable bug: WHO asks first decides, and
	// declaring the virtual tables' parameters moved the first ask earlier, so a shape that had been
	// right became empty with nothing said about columns changing.
	ibString shapeNow;
	ibRegSignAttribute(shapeNow, GetRegisterPeriod());
	for (const auto dimension : GetDimensionArrayObject()) ibRegSignAttribute(shapeNow, dimension);
	for (const auto resource  : GetResourceArrayObject())  ibRegSignAttribute(shapeNow, resource);

	// One name is one surface here, so the view's name IS the cache key.
	return m_surfaces.Obtain(viewName, shapeNow, viewName, GetMetaData(),
		[&](std::vector<ibTempColumn>& columns)
	{

	if (withPeriod) {
		// ⭐ TWO NAMES, AND THEY ARE NOT THE SAME NAME. The generated table stores `fld1124_D`; a query
		// says `Period`. Handing the storage name out as the column's name put the physical schema
		// straight into the constructor's field list — `fld1124_D_TenDays` beside `Resource1_Receipt`
		// — and made the table impossible to write against by hand.
		const ibString periodName  = GetRegisterPeriod()->GetName();       // what a query writes
		const ibString periodField = ibRegValueField(GetRegisterPeriod()); // what the table keeps
		// 🛑 …AND THE COLUMN IS THAT FIELD, SAID WITH THE KIND. `periodField` is already the period's
		// value field (`fld1043_D`); left declared Composite, a reader spreads it a SECOND time and
		// asks the database for `fld1043_D_D` beside a `fld1043_D_TYPE` that no view has — a role
		// suffix applied twice, `-206 Column unknown`.
		//
		// ⭐ THE SAME DEFECT, THE SAME CURE, ONE ROAD OVER. The accounting register met it on
		// 2026-08-31 (`fld1196_RTRef_RRRef`, `fld1217_N_Dr_N`) and it was fixed there, in
		// ibRegAttributeColumn — which this surface does not use for the period and the figures
		// because it builds their two names itself. The rule it encodes travelled with the helper and
		// not with the knowledge, so this half kept the old shape until a reading that spells fields
		// through the column layout came past it (a turnover folded by the recorder, 2026-09-02).
		// Numbered over the period (ibRegDerivedColumnId): the stored period first, each coarser unit after it.
		// ⭐ …AND IT IS THE MOMENT a balance's first and last are counted by — as is each coarser unit below.
		columns.push_back(ibTempColumn(periodName, periodField,
		                               GetRegisterPeriod()->GetTypeDesc(), ibRegDerivedColumnId(GetRegisterPeriod()->GetColumnId(), 1),
		                               GetMetaData(), GetRegisterPeriod()->GetSynonym(),
		                               ibBackendQueryColumn::Kind::Computed).StandsFor(GetRegisterPeriod()->GetQueryColumn())
		                  .PlaysInBalance(ibBalanceRole::Moment, g_registerPeriodRank));

		// The coarser projections the view exposes alongside the stored period. DERIVED from the
		// stored granularity, not listed by hand: the renderer emits exactly the units above it, and
		// a hand-written list would silently drift the moment that granularity changes — naming a
		// column the view does not have is how a reader gets NULLs instead of an error. The suffixes
		// must match the renderer's spelling, because that name IS the contract between the two.
		// The unit vocabulary is ibRegisterUnits() — one table, so the word this column is named after
		// and the word a query writes for the same granularity cannot part company.
		// The NAME loses the underscore (`PeriodWeek` is one word, the way every other field of this
		// language is); the PHYSICAL name keeps it, because that spelling is the contract with the
		// renderer and must not move.
		for (const auto& u : ibRegisterUnits())
			if (u.first > GetTotalsPeriodUnit())
				columns.push_back(ibTempColumn(periodName + u.second,
				                               periodField + ibT("_") + u.second,
				                               GetRegisterPeriod()->GetTypeDesc(),
				                               ibRegDerivedColumnId(GetRegisterPeriod()->GetColumnId(), 2 + static_cast<unsigned int>(u.first)),
				                               GetMetaData(), ibEmptyString, ibBackendQueryColumn::Kind::Computed).StandsFor(GetRegisterPeriod()->GetQueryColumn())
				                  .PlaysInBalance(ibBalanceRole::Moment, g_registerPeriodRank));   // a grain of the same period
	}

	// Dimensions keep their METAID as the column id, so a composed read reaches them by
	// Value(dimension) exactly as it would on the movements table — the view is interchangeable
	// with the register as a source, not a parallel vocabulary.
	// …and they are what keeps one balance apart from another.
	for (const auto dimension : GetDimensionArrayObject())
		columns.push_back(ibRegAttributeColumn(dimension).PlaysInBalance(ibBalanceRole::Dimension));

	// The movement arm's own identity — published EXACTLY as a dimension is (its own metaId, its own
	// type), because that is what it is on the source table: a real attribute of the register. Null
	// on every stored row, which is also how a reader tells the two arms apart. Only the turnovers
	// view carries them; a balance view has no arm to distinguish.
	// …and they are the junior PERIODS a balance's first and last are counted by after the period itself: two
	// documents of one second are told apart by the recorder, two lines of one document by the line number.
	if (withPeriod && HasRecorder() && GetRegisterRecorder() != nullptr && GetRegisterLineNumber() != nullptr) {
		columns.push_back(ibRegAttributeColumn(GetRegisterRecorder()).PlaysInBalance(ibBalanceRole::Moment, g_registerRecorderRank));
		columns.push_back(ibRegAttributeColumn(GetRegisterLineNumber()).PlaysInBalance(ibBalanceRole::Moment, g_registerLineNumberRank));
	}

	// Per-resource columns, by shape. A turnover-only register (no record type) has no expense side
	// and no balance to report, so those columns simply do not exist for it.
	const bool withSign = (GetRegisterType() == ibRegisterType::eBalances);
	// `add` takes the SUFFIX and spells both names from it: `Resource1Turnover` for a query to write,
	// `Resource1_Turnover` for the table to keep. One place, so the pair cannot drift.
	// …and a THIRD name with them: the CAPTION. A published figure is read by a person as well as by
	// a query, and the caption used to be built somewhere else entirely (in the manager, per figure,
	// spelled by hand) — so the same number had a presentation through the script door and none at
	// all through the query one. The word comes from the one list that already holds the figures.
	// …and a figure is ONE FIELD too, said with the kind for the same reason as the period above:
	// the view keeps `Quantity_Turnover`, and a column that still calls itself composite is asked for
	// `Quantity_Turnover_N`.
	// …and the stored name is the VIEW's, from the one function its CREATE VIEW spells it with
	// (ibAccumFigureField) — the field the view keeps, not the word a query writes.
	// …and numbered over its resource (ibRegDerivedColumnId, from 1), `figureNo` counting that resource's figures.
	unsigned int figureNo = 0;
	auto add = [&](const ibValueMetaObjectAttributeBase* res, const ibString& suffix) {
		columns.push_back(ibTempColumn(res->GetName() + suffix,
		                               ibAccumFigureField(ibRegValueField(res), suffix),
		                               res->GetTypeDesc(), ibRegDerivedColumnId(res->GetColumnId(), ++figureNo), GetMetaData(),
		                               ibRegColumnCaptionOf(res->GetSynonym(), ibRegFigureCaption(suffix)),
		                               ibBackendQueryColumn::Kind::Computed).StandsFor(res->GetQueryColumn())
		                  .PlaysInBalance(ibRegFigureBalanceRole(suffix)));
	};

	for (const auto res : GetResourceArrayObject()) {
		figureNo = 0;
		switch (shape) {
			case ibViewShape::Balance:
				if (withSign) add(res, ibRegFigure::Balance);
				break;

			// ⚠ A TURNOVER-ONLY REGISTER HAS NEITHER SIDE. Receipt and expense are what a movement's
			// SIGN means, and a register that keeps no balance has no sign: its records only add up.
			// So it reports the turnover and nothing else — `Receipt` was being offered here always,
			// which put a column on such a register that could never hold anything but the turnover
			// again under a different name.
			case ibViewShape::Turnovers:
				if (withSign) {
					add(res, ibRegFigure::Receipt);
					add(res, ibRegFigure::Expense);
				}
				add(res, ibRegFigure::Turnover);
				break;

			// The symbiosis: the turnover part AND the balance on each side of it. One row per key
			// carrying what entered, what moved, and what remains — assembled from the turnovers
			// surface by conditional sums, not stored anywhere.
			case ibViewShape::BalanceAndTurnovers:
				if (withSign) add(res, ibRegFigure::OpeningBalance);
				add(res, ibRegFigure::Receipt);
				if (withSign) add(res, ibRegFigure::Expense);
				add(res, ibRegFigure::Turnover);
				if (withSign) add(res, ibRegFigure::ClosingBalance);
				break;
		}
	}

	});
}
