////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : accumulation register metadata - TOTALS: the three readings and their virtual tables
////////////////////////////////////////////////////////////////////////////
//
// ONE PLACE FOR THE TOTALS. Balance, Turnovers and BalanceAndTurnovers are one virtual table read
// three ways: each is a clean function ON THE METAOBJECT (its own aggregate knowledge) plus a light
// companion queryable that publishes it to L3. The manager holds no reading of its own - it calls
// these and dresses the rows for a script (accumulationRegisterManager_impl.cpp).
//

#include "accumulationRegister.h"
#include "accumulationRegisterManager.h"

// ⚠ THE ONLY L2 THIS FILE STILL NEEDS, and it is the READ side of the materialised surface
// (GetSourceRelation hands the door a derived table). The L2-1 expression IR is gone with the
// hand-built aggregates: a reading that reads a view has nothing to build.
#include "backend/databaseLayer/databaseMaterializeBuilder.h"  // L2-2 — RenderMaterializedRead
#include "backend/query/dataQueryBuilder.h"                     // L3 door — From(balance/turnover queryable).Select()
#include "backend/query/provider/database/registerQueryLowering.h"  // ibRegFieldsOf / ibRegValueField — the physical names a materialised READ still spells
#include "backend/appData.h"
#include "backend/session/session.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

// ============================================================================
// Balance / turnover COMPUTE — on the register metaobject (its own aggregate-query
// knowledge, built as L2 IR). Each returns a RAM table the companion queryable hands
// to L3 via ComputeRows. Mirrors ibValueMetaObjectInformationRegister::ComputeSlice.
// ============================================================================

// ⭐⭐ ONE SHAPE FOR BOTH ROADS.
//
// A virtual table has two entrances — a QUERY that names it, and the runtime call through the
// manager — and they must hand over and hand back the same thing. The table these computes return is
// therefore seeded from the VIEW's shape: its column ids, its names, its types. Invented ids and a
// second spelling survive only while nobody crosses between the roads; the day a query reaches this
// one, a table that plainly reports `Resource1Turnover` answers that it has no such column.
//
// Folded WHOLE the rows carry no date, so no period column at all; by a unit, `Period`, rolled to it; the
// movement's own identity only where a row is a movement. That is ibRegisterViewColumns — the very list the
// descriptor and the reading give, so what the catalogue offers and what the read returns cannot drift.
static void SeedRamTableFromView(ibQueryRamTable& table, const std::shared_ptr<const ibBackendQueryable>& view,
                                 const ibValueMetaObjectAccumulationRegister* reg, const ibRegFold& fold, const ibQueryReadColumns& read)
{
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : ibRegisterViewColumns(reg, view, fold, read))
		table.AddColumn(col->GetColumnId(), col->GetName(), col->GetTypeDesc());
}

// ⭐⭐ THE VIEW HAS TWO ARMS, SO EVERY READER MUST SAY WHICH ONE IT WANTS.
//
// The turnovers view carries the stored rows AND the movements that came after them (the sub-grain
// tail). That is what lets a balance stop at noon or at a document -- and it is also why a reader
// that says NOTHING would get every movement of the current grain twice: once rolled into the
// total, once as itself. There is no safe default here: silence is the wrong answer, not the
// neutral one, and it is wrong in the direction that looks plausible.
//
// These readings fold whole intervals at the stored grain, so they take the stored arm. Sub-grain
// precision belongs to the boundary reads (FillArmCut), which is where the floor lives.
static void RestrictToStoredArm(ibDataQueryBuilder& b,
                                const ibValueMetaObjectAccumulationRegister* reg,
                                const std::shared_ptr<const ibBackendQueryable>& view)
{
	if (reg == nullptr || view == nullptr || !reg->HasRecorder() || reg->GetRegisterRecorder() == nullptr)
		return;

	if (const ibQueryPredicatePtr stored = ibRegStoredArm(view->ResolveColumnByName(reg->GetRegisterRecorder()->GetName())))
		b.Where(stored);
}

// ⛔ THE NUMERIC PIN IS GONE TOO, and its absence is the point: it existed to stop a hand-built
// CAST from narrowing money (a bare NUMERIC is NUMERIC(9,0) on Firebird). Nothing here casts now -
// the view stores each figure in the resource's own declared type, and reading it keeps that type.

// (ibRegPhysicalOf — "ask the view for the storage name, never spell it" — moved to
//  registerQueryLowering.h on 2026-08-13: the accounting register's server reading needs the same
//  rule, and a rule about not writing a name twice should not itself be written twice.)

// ⭐⭐ A BALANCE IS THE TURNOVERS, FOLDED UP TO A MOMENT — and the turnovers are already stored.
//
// This used to recompute them from the movements: a signed CASE per resource, a HAVING, GROUP BY over
// physical fields. None of that belonged here. GENERATING the totals is the materialisation's phase
// (L2-2 renders the bundle, L3-4 maintains it through the trigger); everything at this level READS.
ibQueryRamTable ibValueMetaObjectAccumulationRegister::ComputeBalance(const ibValue& cPeriod, const ibQueryPredicatePtr& cFilter,
                                                                      const ibQueryReadColumns& cRead) const
{
	ibQueryRamTable retTable;
	if (GetRegisterType() != ibRegisterType::eBalances)
		return retTable;   // a turnover-only register carries no balances at all

	// READ the turnovers surface, PUBLISH the balance shape: the two views differ, and that difference
	// is the whole of what a balance is.
	const std::shared_ptr<const ibBackendQueryable> source = GetViewQueryable(GetTurnoverViewName(), ibViewShape::Turnovers);
	SeedRamTableFromView(retTable, GetViewQueryable(GetBalanceViewName(), ibViewShape::Balance),
	                     this, ibRegFold(), cRead);
	if (source == nullptr)
		return retTable;

	const ibString periodName = GetRegisterPeriod() != nullptr ? GetRegisterPeriod()->GetName() : ibString();
	const std::shared_ptr<const ibBackendQueryColumn> periodCol = source->ResolveColumnByName(periodName);

	ibDataQueryBuilder b;
	b.From(source);
	b.WithAccessPolicy(nullptr);   // a total filtered by the caller's rights is a wrong total
	RestrictToStoredArm(b, this, source);

	if (const ibRegBound bound = ibReadBalanceBound(cPeriod); periodCol != nullptr && !bound.IsEmpty())
		b.WhereCompare(periodCol, bound.m_excluding ? ibQueryFilterOp::Less : ibQueryFilterOp::LessEqual, bound.m_date);

	// The condition, whole, on the surface this reads — selected before it is folded (ibRegConditionOn).
	if (const ibQueryPredicatePtr condition = ibRegConditionOn(source, cFilter, ibRegSelectsByDimensions(this)))
		b.Where(condition);

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols;
	for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : ibRegisterDimensionColumns(this, cRead))
		if (std::shared_ptr<const ibBackendQueryColumn> onView = source->ResolveColumnByName(dimension->GetName())) {
			keyCols.push_back(onView);
			b.GroupBy(onView);
		}

	// `<Resource>Turnover` summed up to the moment IS `<Resource>Balance` — read under the turnover
	// name, published under the balance one.
	std::vector<std::pair<ibString, ibString>> figures;   // read-as, publish-as
	for (const auto res : GetResourceArrayObject())
		if (res != nullptr)
			figures.push_back({ res->GetName() + ibRegFigure::Turnover, res->GetName() + ibRegFigure::Balance });
	for (const auto& figure : figures)
		if (std::shared_ptr<const ibBackendQueryColumn> col = source->ResolveColumnByName(figure.first))
			b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, col, figure.first);

	try {
		// The ids the cells are published under, found once and not by name per figure per row (#646, as the
		// turnovers below), and one buffer for every row — keys, then figures — laid down whole (AppendRow).
		const size_t keyCount = keyCols.size();
		std::vector<ibQueryId> ids;
		ids.reserve(keyCount + figures.size());
		for (const std::shared_ptr<const ibBackendQueryColumn>& key : keyCols)
			ids.push_back(key->GetColumnId());
		for (const auto& figure : figures)
			ids.push_back(retTable.ColumnIdByName(figure.second));
		std::vector<ibValue> cells(ids.size());
		ibDataQueryResult sel = b.SelectAggregate();
		while (sel.Next()) {
			// No stock means NO ROW — the same answer the materialised read gives (m_dropZeroRows).
			bool anyNonZero = false;
			for (size_t i = 0; i < figures.size(); i++) {
				ibValue& figure = cells[keyCount + i];
				figure = sel.GetColumn(figures[i].first);
				if (!(figure.GetNumber() == ibNumber())) anyNonZero = true;
			}
			if (!figures.empty() && !anyNonZero)
				continue;

			for (size_t k = 0; k < keyCount; k++)
				cells[k] = sel.GetValue(keyCols[k]);
			retTable.AppendRow(ids, cells);
		}
	}
	// 🛑 A BALANCE THAT COULD NOT BE READ IS NOT A BALANCE OF ZERO. Swallowed, this handed back the
	// rows gathered before the fault — figures under a register's name that reconcile to nothing,
	// with nothing said anywhere. The reading says what happened; the caller decides what it means.
	catch (const ibCoreException& err) {
		ibJournalError(ibT("register.totals"), ibT("balance read failed: %s"), err.GetErrorDescription());
		throw;
	}

	return retTable;
}

// ============================================================================
// Companion queryables — the LIVE fallback.
//
// ComputeRows runs only when there is no materialised surface (CanReadOnServer() is then false —
// on a driver that cannot maintain derived state, i.e. ODBC). With views present the source is a
// derived table instead and these are never called; see GetSourceRelation below.
//
// The fallback is not legacy. It is the only path on such a driver, and it is the ORACLE a parity
// test measures the materialised path against: two roads to the same numbers, and a disagreement
// is a bug in the new one.
// ============================================================================

ibQueryRamTable ibBalanceQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	return m_reg->ComputeBalance(m_period, m_filter, m_read);
}

ibQueryRamTable ibTurnoverQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	return m_reg->ComputeTurnover(m_begin, m_end, m_filter, m_fold, m_read);
}

ibQueryRamTable ibBalanceAndTurnoverQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	return m_reg->ComputeBalanceAndTurnover(m_begin, m_end, m_fold, m_filter, m_read);
}

// WHICH ROAD for a turnover — and A PERIOD IS NOT A REASON TO LEAVE THE SERVER, which it was until
// now. Broken into periods a turnover is still a plain sum: the truncated period joins the keys in
// the GROUP BY and each period's figures are that period's own rows added up. Nothing looks outside
// its own row, which is exactly what the balance below cannot say — and being the harder case, the
// balance is what got a server road first. The easy one stayed in memory behind a single `||`.
// …AND NEITHER IS THE RECORDER. No rolled-up total carries one, so a reading by the recorder or the line stands on the
// movements alone (ibMaterializeGrain::Movements) — and that is one GROUP BY as well (#646). It used to be a reason to
// compute in RAM, and with it every step of the query above the reading: 23 s a pass of a report over 99 291
// turnovers (2026-11-04, Debug).
bool ibTurnoverQueryable::CanReadOnServer() const
{
	if (m_reg == nullptr || !m_reg->HasMaterializedViews())
		return false;   // nothing stored to read — the live aggregation IS the reading

	if (m_fold.FromMovements() && !m_reg->HasMovementArm())
		return false;   // the surface carries no movement, and no rolled-up total carries a recorder

	if (ibRegFinerThanStored(m_reg, m_fold))
		return false;   // a unit finer than the stored grain is no projection of the surface — the movements answer it

	return true;        // whole, periodised or by the movement: one GROUP BY, and the surface answers it
}

// WHICH ROAD, and every clause of it is a different question — kept as separate returns rather than
// one folded expression, because "there is no surface", "no period was asked for" and "this driver
// cannot rank" are three unrelated reasons that happen to share an answer today.
bool ibBalanceAndTurnoverQueryable::CanReadOnServer() const
{
	if (m_reg == nullptr || !m_reg->HasMaterializedViews())
		return false;   // nothing stored to read — the live aggregation IS the reading

	if (m_fold.IsWholeInterval())
		return true;    // one row per key: three conditional sums over one pass, no window involved

	// By the recorder or the line each movement opens where the one before it closed (ibRegRunningMovements) — a window
	// along the movements, asked of the driver below like every periodised one (#646).
	if (m_fold.FromMovements() && (!m_reg->HasMovementArm() || m_reg->GetRegisterType() != ibRegisterType::eBalances))
		return false;   // no movement arm to read them from, or no balance to run along them

	// A unit finer than the stored grain is no projection of the surface: its turnovers are the movements', and the
	// balance carried in ends where they begin (ComputeBalanceAndTurnover).
	if (ibRegFinerThanStored(m_reg, m_fold))
		return false;

	// A calendar over an interval with both ends reports EVERY period of it, and the server spells that
	// calendar into the statement a row per period — past the limit of ibRegCalendarOf (a daily one over
	// years) it is the live path's, which walks the same periods in memory.
	if (m_fold.IsCalendar() && m_reg->GetRegisterType() == ibRegisterType::eBalances) {
		const ibValue from = ibReadRegisterBound(m_begin).m_date;
		const ibValue to   = ibReadRegisterBound(m_end).m_date;
		if (from.GetType() == TYPE_DATE && to.GetType() == TYPE_DATE
		    && ibRegCalendarOf(from, to, m_fold.m_unit).empty() && from.GetDate() <= to.GetDate())
			return false;
	}

	// Periodised. The running balance is a window, so this road exists only where the engine has
	// them — and where it does not, the live path answers exactly as it did before.
	return ibCanPushWindow(db_query);
}
// ⭐⭐ THE READING IS A READING. Nothing is recomputed here.
//
// This used to build the whole aggregate by hand in L2 IR — signed sums over the movements, a CASE
// per resource, a HAVING, GROUP BY over physical field names. All of it recomputed what the
// materialisation had already computed and stored.
//
// The algorithm belongs to the TRIGGER, which maintains the surface and regenerates it. The view is
// that surface's shop window, and a view is an ordinary named relation — so this asks the door for
// it exactly as any query would, and the only thing left here is WHICH rows and HOW they fold.
ibQueryRamTable ibValueMetaObjectAccumulationRegister::ComputeTurnover(const ibValue& cBegin, const ibValue& cEnd, const ibQueryPredicatePtr& cFilter,
                                                                       const ibRegFold& cFold, const ibQueryReadColumns& cRead) const
{
	const std::shared_ptr<const ibBackendQueryable> view = GetViewQueryable(GetTurnoverViewName(), ibViewShape::Turnovers);
	if (view == nullptr)
		return ibQueryRamTable();   // no surface, no totals — the trigger is where they come from

	// The table this returns IS the view's shape (ids, names, types), filtered by which period
	// columns this reading actually carries.
	ibQueryRamTable retTable;
	SeedRamTableFromView(retTable, view, this, cFold, cRead);

	// ⭐⭐ WHICH TABLE THE READING STANDS ON, AND THE FOLD DECIDES IT. A rolled-up total is written by
	// no one document — the trigger sums a period's movements into a single stored row, and the
	// recorder is exactly what that sum throws away. So a reading asked for at MOVEMENT grain cannot
	// come from the surface at all: it has to stand on the register's own movements, which is what
	// `FromMovements()` has said since it was written.
	//
	// 🛑 ✅ THE DEFECT BELOW IS CLOSED — the two lines under this paragraph are its cure, and the
	// `atMovementGrain` key on line ~337 is the rest of it. Read the rest of this as HISTORY: it says
	// what the code did BEFORE 2026-09-06, not what it does. (Spelling that out because a reader who
	// stops at the symptom reports it as today's behaviour — an outside audit did exactly that on
	// 2026-09-24, and told the owner that a reading in memory folds every document into one group.)
	//
	// WHAT IT USED TO DO: the recorder was not merely missing — it was FILTERED OUT. Every reading
	// here took the stored arm (`RestrictToStoredArm`, i.e. `Recorder IS NULL`), so a caller who asked
	// for `Periodicity = Recorder` got correct totals under an EMPTY recorder, all of them folded into
	// one group. MEASURED 2026-09-06 on GoodsInWarehouses: `Turnovers(, , Recorder, )` answered 116
	// against a blank name, while the same data read from the movements table named three documents
	// (1 / 55 / 60). The periodicity was parsed, the fold was built, the column was declared and the
	// key included it - and then the one clause that decides which rows are read said no.
	//
	// Everything above this line already knew: ibReadRegisterFold parses the word,
	// ibRegisterViewColumnFits publishes the column for Auto/Recorder/Record, KeyColumns puts it in
	// the key. The accounting register does the same thing on its own road
	// (accountingRegisterMetadataTotals.cpp, `atMovementGrain`). This is the accumulation register's
	// half of it, which was never written.
	//
	// ⭐ …AND A CALENDAR UNIT FINER THAN THE STORED GRAIN STANDS THERE TOO: a stored row holds its whole
	// grain under the grain's first instant and cannot be cut to the unit (ibRegFinerThanStored). The SOURCE
	// only — the movement's own identity joins the key at movement grain alone, and a reading by the day is
	// still a row per day.
	const bool atMovementGrain = cFold.FromMovements();
	const bool fromMovements = atMovementGrain || ibRegFinerThanStored(this, cFold);
	const std::shared_ptr<const ibBackendQueryable> source = fromMovements ? GetQueryable() : view;
	if (source == nullptr)
		return retTable;

	const ibString periodName = GetRegisterPeriod() != nullptr ? GetRegisterPeriod()->GetName() : ibString();
	const std::shared_ptr<const ibBackendQueryColumn> periodCol = source->ResolveColumnByName(periodName);

	ibDataQueryBuilder b;
	b.From(source);
	// ⚠ THE ARM QUESTION BELONGS TO THE SURFACE ONLY. The movements table has one arm - itself - and
	// asking it for `Recorder IS NULL` would return nothing at all.
	if (!fromMovements)
		RestrictToStoredArm(b, this, view);
	// …and the totals' guard is the movements' to say: a line out of force moved nothing (#646).
	ibRegWhereActive(b, this, source, /*onMovements*/ fromMovements);
	// ⚠ NOT FILTERED BY THE CALLER'S RIGHTS. Totals read through a right-limited view would report
	// figures computed from the rows that caller happens to see, and a wrong total does not look
	// like an error.
	b.WithAccessPolicy(nullptr);

	if (periodCol != nullptr) {
		if (!cBegin.IsEmpty()) b.WhereCompare(periodCol, ibQueryFilterOp::GreaterEqual, cBegin);
		if (!cEnd.IsEmpty())   b.WhereCompare(periodCol, ibQueryFilterOp::LessEqual,    cEnd);
	}

	// The condition names DIMENSIONS; this read stands on the view, so each leaf is re-pointed at the
	// view's own column of that name. The filter is written once and applies to whichever surface a
	// reading happens to stand on.
	if (const ibQueryPredicatePtr condition = ibRegConditionOn(source, cFilter, ibRegSelectsByDimensions(this)))
		b.Where(condition);

	// GROUP BY the keys — and by the truncated period when a granularity was asked for, which is the
	// whole of "the periodicity decides the fold".
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols;
	for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : ibRegisterDimensionColumns(this, cRead)) {
		const std::shared_ptr<const ibBackendQueryColumn> onView = source->ResolveColumnByName(dimension->GetName());
		if (onView != nullptr) { keyCols.push_back(onView); b.GroupBy(onView); }
	}

	// ⭐ AT MOVEMENT GRAIN THE MOVEMENT'S OWN IDENTITY IS PART OF THE KEY, which is what makes the row
	// a document's worth rather than a period's. It is added exactly as a dimension is — same metaId
	// for its column id on both tables, so the row-writing below reaches it without knowing which
	// table it came from.
	if (atMovementGrain) {
		if (GetRegisterRecorder() != nullptr)
			if (const std::shared_ptr<const ibBackendQueryColumn> rec = source->ResolveColumnByName(GetRegisterRecorder()->GetName())) {
				keyCols.push_back(rec);
				b.GroupBy(rec);
			}
		// A `Record` reading is one row per LINE; a `Recorder` reading folds a document's lines together.
		if (cFold.HasLineNumber() && GetRegisterLineNumber() != nullptr)
			if (const std::shared_ptr<const ibBackendQueryColumn> line = source->ResolveColumnByName(GetRegisterLineNumber()->GetName())) {
				keyCols.push_back(line);
				b.GroupBy(line);
			}
	}
	// ⭐ A CALENDAR FOLD TRUNCATES; THE REGISTER'S OWN PERIOD DOES NOT. `Period` groups by the column
	// as it stands -- which is a different reading from "the interval whole", and used to be the same
	// one because a bool could not hold the difference.
	// A movement grain carries the period AS IT STANDS for the same reason `Period` does: the row is
	// one movement's worth, and its moment is that movement's own.
	const bool withPeriodOut = periodCol != nullptr
		&& (cFold.IsCalendar() || cFold.m_kind == ibRegGranularity::Period || atMovementGrain);
	if (periodCol != nullptr) {
		if (cFold.IsCalendar())
			b.GroupByExpr(ibQueryColumnExpr::PeriodTrunc(ibQueryColumnExpr::Col(periodCol), cFold.m_unit), periodName);
		else if (cFold.m_kind == ibRegGranularity::Period || atMovementGrain)
			b.GroupBy(periodCol);
	}

	// SUM every figure the view reports. Which ones exist is the view's business — a turnover-only
	// register simply has no receipt or expense column, and nothing here needs to know that rule.
	const bool withSign = (GetRegisterType() == ibRegisterType::eBalances);
	std::vector<ibString> figures;
	for (const auto res : GetResourceArrayObject()) {
		if (res == nullptr)
			continue;
		figures.push_back(res->GetName() + ibRegFigure::Turnover);
		if (withSign) {
			figures.push_back(res->GetName() + ibRegFigure::Receipt);
			figures.push_back(res->GetName() + ibRegFigure::Expense);
		}
	}
	if (!fromMovements) {
		// The surface already holds each figure, computed and stored. Reading is all that is left.
		for (const ibString& figure : figures)
			if (std::shared_ptr<const ibBackendQueryColumn> col = view->ResolveColumnByName(figure))
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, col, figure);
	}
	else {
		// ⭐ ON THE MOVEMENTS THE FIGURES DO NOT EXIST YET — a movement carries ONE amount and a
		// RECORD TYPE that says which way it points. The three published figures are that one amount
		// read three ways, which is exactly what the materialisation's trigger does when it rolls a
		// period up. Said here as CASE sums so it stays one pass and one GROUP BY.
		// ⚠ TESTED FOR RECEIPT, NEVER FOR EXPENSE. `ibRecordType` declares Expense FIRST, so the
		// expense side is the enum's ZERO — and a condition written against zero reads as "no value
		// given" in half the places a value can be compared. Naming the receipt keeps the test on the
		// side that has a name.
		//
		// 🛑 AND IT IS COMPARED AS THE ENUM VALUE, NOT AS ITS ORDINAL, which is where this first went
		// wrong. The materialisation next door compares the ordinal
		// (accumulationRegisterMetadataSchema.cpp) and is right to: it writes the trigger, and there
		// the column IS the raw stored field. THIS reading stands on the register as the query layer
		// sees it, where the same column carries a typed enumeration — measured 2026-09-06:
		// `SELECT RecordType FROM AccumulationRegister.GoodsInWarehouses` answers `Receipt`, not `1`.
		// Compared against a bare number nothing matched, every receipt fell to the ELSE branch, and
		// three goods receipts reported as an expense of 116 with a turnover of -116.
		const ibValueMetaObjectAttributePredefined* const typeAttr = GetRegisterRecordType();
		const std::shared_ptr<const ibBackendQueryColumn> typeCol = typeAttr != nullptr ? typeAttr->GetQueryColumn() : nullptr;

		ibQueryPredicatePtr isReceipt;
		if (withSign && typeCol != nullptr)
			isReceipt = ibQueryPredicate::Leaf(ibQueryCondition{
				typeCol, ibQueryFilterOp::Equal,
				ibValue::CreateEnumObject<ibValueEnumAccumulationRegisterRecordType>(ibRecordType::eReceipt) });

		const ibQueryColumnExprPtr zero = ibQueryColumnExpr::Const(ibValue(0.0));

		for (const auto res : GetResourceArrayObject()) {
			if (res == nullptr || res->GetQueryColumn() == nullptr)
				continue;

			const ibQueryColumnExprPtr amount = ibQueryColumnExpr::Col(res->GetQueryColumn());

			// 🛑 A TURNOVER-ONLY REGISTER HAS NO SIDES, so its movements are simply added up. Signing
			// them by a record type it does not have would be inventing an expense arm.
			if (isReceipt == nullptr) {
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, amount,
					res->GetName() + ibRegFigure::Turnover);
				continue;
			}

			b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
				ibQueryColumnExpr::Case({ { isReceipt, amount } }, zero),
				res->GetName() + ibRegFigure::Receipt);

			b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
				ibQueryColumnExpr::Case({ { isReceipt, zero } }, amount),
				res->GetName() + ibRegFigure::Expense);

			// Receipt LESS expense, said in ONE expression rather than as a difference of two
			// aggregates - the door sums expressions, not columns of its own output.
			b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
				ibQueryColumnExpr::Case({ { isReceipt, amount } },
					ibQueryColumnExpr::Arith(ibQueryColumnArithOp::Sub, zero, amount)),
				res->GetName() + ibRegFigure::Turnover);
		}
	}

	try {
		// ⭐ THE IDS THE CELLS LAND UNDER ARE FOUND ONCE, not by name per figure per row (#646): a lookup by name walks
		// the columns comparing names, and stood in 5% of a report over 100 000 turnovers (2026-11-04, Debug). A row is
		// read into one buffer in the order it always was — keys, period, figures — and laid down whole (AppendRow).
		const size_t keyCount = keyCols.size();
		std::vector<ibQueryId> ids;
		ids.reserve(keyCount + 1 + figures.size());
		for (const std::shared_ptr<const ibBackendQueryColumn>& key : keyCols)
			ids.push_back(key->GetColumnId());
		ids.push_back(withPeriodOut ? retTable.ColumnIdByName(periodName) : 0);
		for (const ibString& figure : figures)
			ids.push_back(retTable.ColumnIdByName(figure));
		std::vector<ibValue> cells(ids.size());
		ibDataQueryResult sel = b.SelectAggregate();
		while (sel.Next()) {
			// A key whose every figure folded to nothing is not a row. The old read said so with a
			// HAVING; the door's HAVING takes ordered comparisons only, so it is said here — same
			// rows out, one clause fewer in the SQL.
			bool anyNonZero = false;
			for (size_t i = 0; i < figures.size(); i++) {
				ibValue& figure = cells[keyCount + 1 + i];
				figure = sel.GetColumn(figures[i]);
				if (!(figure.GetNumber() == ibNumber())) anyNonZero = true;
			}
			if (!figures.empty() && !anyNonZero)
				continue;

			for (size_t k = 0; k < keyCount; k++)
				cells[k] = sel.GetValue(keyCols[k]);
			// A calendar fold reports the TRUNCATED period, which is an aggregate alias; every other reading of it groups
			// by the column itself and reads it as one.
			if (ids[keyCount] != 0)
				cells[keyCount] = cFold.IsCalendar() ? sel.GetColumn(periodName) : sel.GetValue(periodCol);
			retTable.AppendRow(ids, cells);
		}
	}
	// Same rule as the balance above, and it is the ORACLE saying it: a parity test measures the
	// materialised road against this one, so a fault read as "no turnovers" would report the two
	// roads as disagreeing about the figures rather than as one of them being unable to answer.
	catch (const ibCoreException& err) {
		ibJournalError(ibT("register.totals"), ibT("turnover read failed: %s"), err.GetErrorDescription());
		throw;
	}

	return retTable;
}
// ============================================================================
// Balance AND turnover, per period — TWO server-side aggregates plus a shared in-memory fold:
//
//   1. the balance each key carried INTO the interval (everything strictly before `begin`).
//      Skipping it would report correct turnovers on top of balances that all start at zero —
//      the failure that reads like a rounding bug and is not one;
//   2. turnovers inside the interval, GROUPed BY the period TRUNCATED to the requested unit. The
//      unit is a QUERY parameter (the read granularity), and the truncation goes through the
//      dialect map, so the grouping means the same thing on every engine;
//   3. FoldBalancesForward turns (1) + (2) into per-period opening / closing.
//
// Step 3 deliberately lives in query/queryRamTable rather than here: it is identical for an
// accounting register, which signs its movements by debit / credit side instead of by record type
// — by the time rows reach the fold, both arrive as a receipt / expense pair per period.
// ============================================================================
ibQueryRamTable ibValueMetaObjectAccumulationRegister::ComputeBalanceAndTurnover(
	const ibValue& cBegin, const ibValue& cEnd, const ibRegFold& cFold, const ibQueryPredicatePtr& cFilter,
	const ibQueryReadColumns& cRead) const
{
	const bool withSign = (GetRegisterType() == ibRegisterType::eBalances);

	// READ the turnovers surface twice, PUBLISH the balance-and-turnovers shape. Both reads are
	// ordinary reads of an ordinary relation; the only thing this function still computes itself is
	// the forward roll, which is sequential by nature and cannot be a query.
	const std::shared_ptr<const ibBackendQueryable> source = GetViewQueryable(GetTurnoverViewName(), ibViewShape::Turnovers);

	ibQueryRamTable retTable;
	SeedRamTableFromView(retTable,
	                     GetViewQueryable(GetBalanceAndTurnoverViewName(), ibViewShape::BalanceAndTurnovers),
	                     this, cFold, cRead);
	if (source == nullptr)
		return retTable;

	// The period column is named after the register's OWN period attribute — the view names it that
	// way, so every reader must ask rather than assume the word.
	const ibString periodName = GetRegisterPeriod() != nullptr ? GetRegisterPeriod()->GetName() : ibString();
	const ibQueryId periodId   = retTable.ColumnIdByName(periodName);

	std::vector<ibBalanceFoldSlot> slots;
	std::vector<ibValueMetaObjectAttributeBase*> resources;
	for (const auto object : GetResourceArrayObject()) {
		ibBalanceFoldSlot s;
		s.m_opening  = retTable.ColumnIdByName(object->GetName() + ibRegFigure::OpeningBalance);
		s.m_receipt  = retTable.ColumnIdByName(object->GetName() + ibRegFigure::Receipt);
		s.m_expense  = retTable.ColumnIdByName(object->GetName() + ibRegFigure::Expense);
		s.m_turnover = retTable.ColumnIdByName(object->GetName() + ibRegFigure::Turnover);
		s.m_closing  = retTable.ColumnIdByName(object->GetName() + ibRegFigure::ClosingBalance);
		slots.push_back(s);
		resources.push_back(object);
	}

	const std::shared_ptr<const ibBackendQueryColumn> periodCol = source->ResolveColumnByName(periodName);

	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> dimensions = ibRegisterDimensionColumns(this, cRead);
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyOnView;
	for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : dimensions)
		if (std::shared_ptr<const ibBackendQueryColumn> onView = source->ResolveColumnByName(dimension->GetName()))
			keyOnView.push_back(onView);

	const ibQueryPredicatePtr condition = ibRegConditionOn(source, cFilter, ibRegSelectsByDimensions(this));

	// One shape for both reads: the surface, the rights opt-out, the keys, the condition.
	auto openRead = [&](ibDataQueryBuilder& b) {
		b.From(source);
		b.WithAccessPolicy(nullptr);   // a total filtered by the caller's rights is a wrong total
		RestrictToStoredArm(b, this, source);
		if (condition)
			b.Where(condition);
		for (const std::shared_ptr<const ibBackendQueryColumn>& key : keyOnView)
			b.GroupBy(key);
	};

	// THE KEY IS THE DIMENSION VALUES THEMSELVES. It used to be an identity string folded from them
	// (GetHashKey + \x1f) — the same fold FoldBalancesForward did on its side, so a text conversion
	// per dimension per row, twice. Both sides now key by the tuple (ibValueSeqHash / ibValueSeqEqual,
	// value.h); what still matters is that they agree, or every opening balance would silently miss
	// its key and the report would look like a fresh start.

	// ⭐ WHICH ROWS STEP 2 READS is decided before the opening, because the opening has to end where they begin. At
	// the movement's grain (see step 2) and by a calendar unit finer than the stored grain (ibRegFinerThanStored)
	// they are the MOVEMENTS: no stored row carries a recorder, and none can be cut to a finer unit.
	const bool fromMovements = cFold.FromMovements() || ibRegFinerThanStored(this, cFold);

	// --- 1. OPENING — the turnovers strictly before the interval, per key ----------------------
	// No beginning given, nothing stands before it: the reading starts at the first movement. Read anyway,
	// with no bound, the whole history came back as the seed - every key opened at today's balance and
	// rolled its own movements on top of it (2026-10-28, a report by recorder with no period given).
	//
	// ⭐ …AND WHERE STEP 2 READS THE MOVEMENTS, THE OPENING ENDS WHERE THEY BEGIN — cut at the grain the
	// beginning falls into, as every server reading is (ibRegFillArmCut). A stored row holds its whole grain,
	// so `< begin` took that grain whole, its movements after the beginning too, and step 2 read those a
	// second time: kept by the month, a reading by the day from the 15th opened with the whole month. The
	// stored rows answer the grains before it, the view's movement arm that grain up to the beginning.
	ibBalanceOpening opening;
	if (withSign && periodCol != nullptr && !cBegin.IsEmpty()) {
		const ibValue openAt = ibReadRegisterBound(cBegin).m_date;
		const ibValue grainStart = fromMovements && openAt.GetType() == TYPE_DATE
			? ibValue(openAt.GetDate().BeginOfPeriod(GetTotalsPeriodUnit())) : ibValue();
		// The movement arm, only where the beginning falls INSIDE a grain: on its edge the stored rows end there anyway.
		const std::shared_ptr<const ibBackendQueryColumn> headArm = grainStart.GetType() == TYPE_DATE && grainStart.GetDate() != openAt.GetDate()
			&& GetRegisterRecorder() != nullptr ? source->ResolveColumnByName(GetRegisterRecorder()->GetName()) : nullptr;

		// One half of the seed: the figures summed per key and ADDED to what the other half left — a key may stand in both.
		const auto seed = [&](ibDataQueryBuilder& b) {
			for (const auto res : resources)
				if (std::shared_ptr<const ibBackendQueryColumn> col = source->ResolveColumnByName(res->GetName() + ibRegFigure::Turnover))
					b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, col, res->GetName() + ibRegFigure::Turnover);
			ibDataQueryResult sel = b.SelectAggregate();
			while (sel.Next()) {
				std::vector<ibValue> keyValues;
				for (const std::shared_ptr<const ibBackendQueryColumn>& key : keyOnView)
					keyValues.push_back(sel.GetValue(key));
				std::map<ibQueryId, ibNumber>& row = opening[std::move(keyValues)];
				// ⚠ KEYED BY THE SLOT THE FOLD CARRIES ITS RUNNING TOTAL UNDER — the TURNOVER column, which
				// is what FoldBalancesForward reads the seed back by (and what its header states). Keyed by
				// the opening column instead, the seed was written where nothing ever looked: every key
				// appeared to start at zero, which is exactly the failure the step above is here to avoid.
				for (size_t i = 0; i < resources.size(); i++)
					row[slots[i].m_turnover] += sel.GetColumn(resources[i]->GetName() + ibRegFigure::Turnover).GetNumber();
			}
		};

		try {
			ibDataQueryBuilder b;
			openRead(b);
			b.WhereCompare(periodCol, ibQueryFilterOp::Less, headArm != nullptr ? grainStart : cBegin);
			seed(b);
			if (headArm != nullptr) {
				// The grain the beginning falls into, from its start up to the beginning — the rights left out and the
				// condition and the keys taken as openRead takes them.
				ibDataQueryBuilder head;
				head.From(source);
				head.WithAccessPolicy(nullptr);
				head.Where(ibRegMovementArm(headArm));
				if (condition)
					head.Where(condition);
				for (const std::shared_ptr<const ibBackendQueryColumn>& key : keyOnView)
					head.GroupBy(key);
				head.WhereCompare(periodCol, ibQueryFilterOp::GreaterEqual, grainStart);
				head.WhereCompare(periodCol, ibQueryFilterOp::Less, cBegin);
				seed(head);
			}
		}
		// 🛑 THE WORST OF THE FOUR TO SWALLOW. This step is the seed the whole fold rolls forward
		// from, so a fault read as "no openings" does not produce an empty answer — it produces a
		// complete one in which every key starts at zero. Every period after it is then wrong by the
		// same amount, and the report still adds up.
		catch (const ibCoreException& err) {
			ibJournalError(ibT("register.totals"), ibT("opening balances failed: %s"), err.GetErrorDescription());
			throw;
		}
	}

	// --- 2. RECEIPT / EXPENSE inside the interval, per key and truncated period -----------------
	// Read into groups per key first, not straight into the table: the periods a key did not move in are
	// added to its group (step 2a) and the group is ordered (step 2b) before anything reaches the fold.
	struct ibPeriodRow {
		ibValue              m_period;
		ibValue              m_recorder;   // at movement grain: the document the row is, and its line
		ibValue              m_line;
		std::vector<ibValue> m_receipt;
		std::vector<ibValue> m_expense;
	};
	std::vector<std::pair<std::vector<ibValue>, std::vector<ibPeriodRow>>> groups;
	std::unordered_map<std::vector<ibValue>, size_t, ibValueSeqHash, ibValueSeqEqual> groupIndex;
	const auto groupFor = [&](std::vector<ibValue> key) -> std::vector<ibPeriodRow>& {
		const auto found = groupIndex.find(key);
		if (found != groupIndex.end())
			return groups[found->second].second;
		groupIndex.emplace(key, groups.size());
		groups.push_back({ std::move(key), {} });
		return groups.back().second;
	};
	// ⭐ AT MOVEMENT GRAIN (Periodicity = Recorder / Record) THE ROWS ARE THE MOVEMENTS — read off the register's
	// own table, a document (and a line) apiece, the way ComputeTurnover reads them (2026-09-06). The surface
	// keeps periods, not documents: read there, every document of a key folded into one row with no period and
	// no recorder, and a balance by document was one balance for the whole interval (2026-09-29, the ROLE
	// battery: `Period`, `Recorder` and `LineNumber` empty on every row).
	// …and by a unit finer than the stored grain the rows are the movements too (`fromMovements`, above), grouped by
	// the unit and by no document: the movement's identity is the movement grain's alone.
	const bool atMovementGrain = cFold.FromMovements();
	const std::shared_ptr<const ibBackendQueryable> reading = fromMovements ? GetQueryable() : source;
	const ibString recorderName = GetRegisterRecorder()   != nullptr ? GetRegisterRecorder()->GetName()   : ibString();
	const ibString lineName     = GetRegisterLineNumber() != nullptr ? GetRegisterLineNumber()->GetName() : ibString();
	const ibQueryId recorderId   = !recorderName.IsEmpty() ? retTable.ColumnIdByName(recorderName) : 0;
	const ibQueryId lineId       = !lineName.IsEmpty() ? retTable.ColumnIdByName(lineName) : 0;
	if (reading != nullptr) {
		ibDataQueryBuilder b;
		const std::shared_ptr<const ibBackendQueryColumn> readPeriod = fromMovements ? reading->ResolveColumnByName(periodName) : periodCol;
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyOnReading = keyOnView;
		std::shared_ptr<const ibBackendQueryColumn> recorderCol;
		std::shared_ptr<const ibBackendQueryColumn> lineCol;
		if (!fromMovements)
			openRead(b);
		else {
			// The movements table has one arm — itself — so no arm is asked for; the rights are left out for
			// the reason openRead gives; the condition and the keys are resolved on this table.
			b.From(reading);
			b.WithAccessPolicy(nullptr);
			ibRegWhereActive(b, this, reading, /*onMovements*/ true);   // a line out of force moved nothing (#646)
			if (const ibQueryPredicatePtr onMoves = ibRegConditionOn(reading, cFilter, ibRegSelectsByDimensions(this)))
				b.Where(onMoves);
			keyOnReading.clear();
			for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : dimensions)
				if (const std::shared_ptr<const ibBackendQueryColumn> onMoves = reading->ResolveColumnByName(dimension->GetName())) {
					keyOnReading.push_back(onMoves);
					b.GroupBy(onMoves);
				}
			if (atMovementGrain && !recorderName.IsEmpty() && (recorderCol = reading->ResolveColumnByName(recorderName)) != nullptr)
				b.GroupBy(recorderCol);
			// A `Record` reading is one row per LINE; a `Recorder` reading folds a document's lines together.
			if (cFold.HasLineNumber() && !lineName.IsEmpty() && (lineCol = reading->ResolveColumnByName(lineName)) != nullptr)
				b.GroupBy(lineCol);
		}
		if (readPeriod != nullptr) {
			if (!cBegin.IsEmpty()) b.WhereCompare(readPeriod, ibQueryFilterOp::GreaterEqual, cBegin);
			if (!cEnd.IsEmpty())   b.WhereCompare(readPeriod, ibQueryFilterOp::LessEqual,    cEnd);
			if (cFold.IsCalendar())
				b.GroupByExpr(ibQueryColumnExpr::PeriodTrunc(ibQueryColumnExpr::Col(readPeriod), cFold.m_unit), periodName);
			else if (cFold.m_kind == ibRegGranularity::Period || atMovementGrain)
				b.GroupBy(readPeriod);   // a movement's moment is its own
		}
		if (!fromMovements) {
			for (const auto res : resources) {
				if (std::shared_ptr<const ibBackendQueryColumn> col = source->ResolveColumnByName(res->GetName() + ibRegFigure::Receipt))
					b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, col, res->GetName() + ibRegFigure::Receipt);
				if (withSign)
					if (std::shared_ptr<const ibBackendQueryColumn> col = source->ResolveColumnByName(res->GetName() + ibRegFigure::Expense))
						b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, col, res->GetName() + ibRegFigure::Expense);
			}
		}
		else {
			// ON THE MOVEMENTS THE FIGURES DO NOT EXIST YET — one amount and a record type, read two ways as CASE
			// sums, compared as the enum VALUE (see ComputeTurnover for why not its ordinal).
			const ibValueMetaObjectAttributePredefined* const typeAttr = GetRegisterRecordType();
			const std::shared_ptr<const ibBackendQueryColumn> typeCol = typeAttr != nullptr ? typeAttr->GetQueryColumn() : nullptr;
			ibQueryPredicatePtr isReceipt;
			if (withSign && typeCol != nullptr)
				isReceipt = ibQueryPredicate::Leaf(ibQueryCondition{
					typeCol, ibQueryFilterOp::Equal,
					ibValue::CreateEnumObject<ibValueEnumAccumulationRegisterRecordType>(ibRecordType::eReceipt) });
			const ibQueryColumnExprPtr zero = ibQueryColumnExpr::Const(ibValue(0.0));
			for (const auto res : resources) {
				if (res == nullptr || res->GetQueryColumn() == nullptr)
					continue;
				const ibQueryColumnExprPtr amount = ibQueryColumnExpr::Col(res->GetQueryColumn());
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
					isReceipt != nullptr ? ibQueryColumnExpr::Case({ { isReceipt, amount } }, zero) : amount,
					res->GetName() + ibRegFigure::Receipt);
				if (withSign && isReceipt != nullptr)
					b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
						ibQueryColumnExpr::Case({ { isReceipt, zero } }, amount),
						res->GetName() + ibRegFigure::Expense);
			}
		}

		try {
			ibDataQueryResult sel = b.SelectAggregate();
			while (sel.Next()) {
				std::vector<ibValue> keyValues;
				for (const std::shared_ptr<const ibBackendQueryColumn>& key : keyOnReading)
					keyValues.push_back(sel.GetValue(key));
				ibPeriodRow read;
				// A grouped column is read by the column, a truncation by the name it was given - as they were grouped above.
				if (readPeriod != nullptr && cFold.IsCalendar())
					read.m_period = sel.GetColumn(periodName);
				else if (readPeriod != nullptr && (cFold.m_kind == ibRegGranularity::Period || atMovementGrain))
					read.m_period = sel.GetValue(readPeriod);
				if (recorderCol != nullptr)
					read.m_recorder = sel.GetValue(recorderCol);
				if (lineCol != nullptr)
					read.m_line = sel.GetValue(lineCol);
				for (size_t i = 0; i < resources.size(); i++) {
					read.m_receipt.push_back(sel.GetColumn(resources[i]->GetName() + ibRegFigure::Receipt));
					read.m_expense.push_back(withSign ? sel.GetColumn(resources[i]->GetName() + ibRegFigure::Expense) : ibValue());
				}
				groupFor(std::move(keyValues)).push_back(std::move(read));
			}
		}
		// The movement inside the interval. Read as nothing, it says every period was quiet — and the
		// balances still roll forward through them, so the answer looks like a register nobody wrote to.
		catch (const ibCoreException& err) {
			ibJournalError(ibT("register.totals"), ibT("period figures failed: %s"), err.GetErrorDescription());
			throw;
		}
	}

	// --- 2a. every key carried in, and every period of the interval for every key --------------------------
	//
	// ⭐⭐ A KEY THAT CARRIED A BALANCE IN AND SAW NOTHING MOVE IS STILL A ROW — "opening = closing". Read by the
	// movements alone it had no row at all, on every periodicity, the whole interval included. With a calendar
	// periodicity it stands in the period the balance is carried into.
	//
	// ⭐⭐ AND WITH A CALENDAR PERIODICITY OVER AN INTERVAL WITH BOTH ENDS, EVERY PERIOD: a month with a balance
	// and no movement is a row with zero movement, a month with neither is pruned below (Max, 2026-09-16, the
	// owner's rule for the accounting register and "the same here"). The server road reads the same grid
	// (ibRegRunningGrid); without both ends neither road invents periods.
	const ibValue beginDate = ibReadRegisterBound(cBegin).m_date;
	const ibValue endDate   = ibReadRegisterBound(cEnd).m_date;
	const bool calendarFold = withSign && periodCol != nullptr && cFold.IsCalendar();
	const bool firstPeriodKnown = calendarFold && beginDate.GetType() == TYPE_DATE;
	const ibDateTime firstPeriod = firstPeriodKnown ? beginDate.GetDate().BeginOfPeriod(cFold.m_unit) : ibDateTime();
	for (const auto& entry : opening) {
		if (groupIndex.contains(entry.first))
			continue;
		ibPeriodRow carried;
		if (firstPeriodKnown)
			carried.m_period = ibValue(firstPeriod);
		// …and at movement grain it stands at the interval's beginning: no document wrote it, but a report by
		// period still has to find it somewhere — with no date it made a month heading of its own with none.
		else if (atMovementGrain && beginDate.GetType() == TYPE_DATE)
			carried.m_period = beginDate;
		carried.m_receipt.assign(resources.size(), ibValue());
		carried.m_expense.assign(resources.size(), ibValue());
		groupFor(entry.first).push_back(std::move(carried));
	}
	if (firstPeriodKnown && endDate.GetType() == TYPE_DATE) {
		// The same calendar the server grid stands on, uncapped: the live path is where a long one goes.
		const std::vector<ibDateTime> calendar = ibRegCalendarOf(ibValue(firstPeriod), endDate, cFold.m_unit, /*maxPeriods*/ 0);
		// …to its ceiling (ibRegMaxLiveRows): every key in every period, counted before any of them is made.
		if (!calendar.empty() && groups.size() > ibRegMaxLiveRows / calendar.size())
			ibBackendRuntimeException::Error(_("%s: the balance and turnovers by period would make %llu rows (%zu keys over "
				"%zu periods), more than a reading folded in memory may hold (%zu). Narrow the interval, read by a longer "
				"period, or filter by the dimensions."), GetSynonym(),
				static_cast<unsigned long long>(groups.size()) * calendar.size(), groups.size(), calendar.size(), ibRegMaxLiveRows);
		for (auto& group : groups) {
			std::unordered_set<ibValue, ibValueHash, ibValueEqual> present;
			for (const ibPeriodRow& row : group.second)
				present.insert(row.m_period);
			for (const ibDateTime& period : calendar) {
				if (present.find(ibValue(period)) == present.end()) {
					ibPeriodRow still;
					still.m_period = ibValue(period);
					still.m_receipt.assign(resources.size(), ibValue());
					still.m_expense.assign(resources.size(), ibValue());
					group.second.push_back(std::move(still));
				}
			}
		}
	}

	// --- 2b. poured in the order the roll needs -------------------------------------------------------------
	// Every row of one key together, its periods ascending. The roll is sequential (a period's opening IS the
	// previous closing), and the order a GROUP BY answers in is the engine's business, not a promise.
	// A row is put in one buffer and laid down whole (AppendRow, #646); the groups are not read again, so what a row
	// carries is moved into it.
	std::vector<ibQueryId> ids;
	std::vector<ibValue> cells;
	for (auto& group : groups) {
		std::stable_sort(group.second.begin(), group.second.end(), [](const ibPeriodRow& a, const ibPeriodRow& b) {
			const auto dateOf = [](const ibValue& v) { return v.GetType() == TYPE_DATE ? v.GetDate() : ibDateTime(); };
			if (dateOf(a.m_period) != dateOf(b.m_period))
				return dateOf(a.m_period) < dateOf(b.m_period);
			// …and at movement grain within one second by the recorder, then the line — the order a TOTALS fold
			// counts moments in (ibMomentBefore), so the row it calls a key's first is the row the roll reached
			// first. Rolled by the line alone, two documents of one second interleaved and a document's opening
			// carried the other's movement (2026-09-29).
			const ibValueEqual same;
			if (!same(a.m_recorder, b.m_recorder))
				return a.m_recorder < b.m_recorder;
			if (!same(a.m_line, b.m_line))
				return a.m_line < b.m_line;
			return false;
		});
		for (ibPeriodRow& read : group.second) {
			ids.clear();
			cells.clear();
			size_t k = 0;
			for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : dimensions) {
				if (k >= group.first.size())
					continue;
				ids.push_back(dimension->GetColumnId());
				cells.push_back(group.first[k++]);
			}
			if (periodCol != nullptr) {
				ids.push_back(periodId);
				cells.push_back(std::move(read.m_period));
			}
			if (atMovementGrain) {
				if (!read.m_recorder.IsEmpty() && recorderId != 0) {
					ids.push_back(recorderId);
					cells.push_back(std::move(read.m_recorder));
				}
				if (!read.m_line.IsEmpty() && lineId != 0) {
					ids.push_back(lineId);
					cells.push_back(std::move(read.m_line));
				}
			}
			for (size_t i = 0; i < resources.size(); i++) {
				ids.push_back(slots[i].m_receipt);
				cells.push_back(std::move(read.m_receipt[i]));
				if (withSign) {
					ids.push_back(slots[i].m_expense);
					cells.push_back(std::move(read.m_expense[i]));
				}
			}
			retTable.AppendRow(ids, cells);
		}
	}

	// --- 3. roll the openings forward through the periods --------------------------------------
	std::vector<ibQueryId> keyCols;
	for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : dimensions)
		keyCols.push_back(dimension->GetColumnId());
	FoldBalancesForward(retTable, keyCols, periodId, slots, opening);

	// ⭐⭐ AND A KEY WITH NOTHING TO REPORT IS NOT A ROW — the same answer the balance and the turnover
	// readings give, said here for the third of them.
	//
	// ⚠ ONLY AFTER THE ROLL-FORWARD, because until then a row's closing balance is not known: a key
	// carried in with stock and untouched in the interval has zeros in every MOVEMENT figure and is a
	// perfectly good row. Judged one pass earlier, every one of those would have vanished.
	//
	// The rule is "any figure non-zero", so a reversal (`+10` then `-10`) drops the row entirely while
	// receipt 10 against expense 10 keeps it: something happened there, and the figures say so.
	for (long row = retTable.RowCount() - 1; row >= 0; --row) {
		bool anyNonZero = false;
		for (const auto& slot : slots)
			for (const ibQueryId id : { slot.m_opening, slot.m_receipt, slot.m_expense,
			                           slot.m_turnover, slot.m_closing })
				if (!(retTable.GetCell(row, id).GetNumber() == ibNumber()))
					anyNonZero = true;
		if (!slots.empty() && !anyNonZero)
			retTable.EraseRow(row);
	}

	return retTable;
}

// ============================================================================
// The MATERIALISED path — each virtual table as a DERIVED TABLE over its view.
//
// GetSourceRelation is what puts the reading on the server. The parameters (the as-of date, the
// interval, the dimension filter) are baked into the SUBQUERY, so the selection happens inside it,
// before the outer query engine sees a row. A join to a catalog is then an ordinary SQL join and
// only matching rows ever leave the database — which is the whole point, since reading balances is
// the most latency-critical operation the platform performs.
//
// When there is no materialised surface these are never called: CanReadOnServer() stays false and
// the live aggregation answers instead.
// ============================================================================

// ⛔ TWO HELPERS STOOD HERE AND NOTHING CALLED THEM ANY MORE. They belonged to the hand-built L2
// road: one lowered the condition into a subquery's WHERE, the other projected a view's physical
// columns through. Both died with the demolition - the readings now hand the door a condition and
// let it read the view, which is what a view is for.

// ⭐⭐ A COMPANION NAVIGATES THROUGH ITS OWN SHAPE, ON BOTH ROADS.
//
// These used to swing with the road: the VIEW when the surface existed, the REGISTER when
// it did not. So the columns a query could name changed with the road it happened to take — on the
// live road it was told this table has `Quantity` and `Period` (the MOVEMENTS) and no
// `Resource1Turnover` at all, which is the one answer that is never true of a virtual table.
//
// The shape is metadata, not data: GetViewQueryable builds it from the register's own dimensions and
// resources, touching no database — the source explorer has always answered from it. So it is the
// right answer on every road, and the RAM tables the computes return are now seeded from the very
// same shape (SeedRamTableFromView), which is what makes the rows findable by the columns.
// THE SHAPE EACH READING PUBLISHES, answered from the one thing that distinguishes them. A balance
// FOLDS the turnovers surface, so its output is the dimensions plus one balance per resource — the
// BALANCE view's set, not the turnover view's. That is why the shape is declared by the reading and
// the read SOURCE stays each one's own business (GetSourceRelation).
std::shared_ptr<const ibBackendQueryable> ibAccumulationTotalsQueryable::NavigationSource() const
{
	switch (m_shape) {
	case ibViewShape::Turnovers:
		return m_reg->GetViewQueryable(m_reg->GetTurnoverViewName(), m_shape);
	case ibViewShape::BalanceAndTurnovers:
		return m_reg->GetViewQueryable(m_reg->GetBalanceAndTurnoverViewName(), m_shape);
	default:
		return m_reg->GetViewQueryable(m_reg->GetBalanceViewName(), ibViewShape::Balance);
	}
}

// What each reading LISTS — its shape, folded the way the reading folds (a balance: whole). The same list the
// descriptor answers with (ibRegisterViewColumns), and through it what a name resolves to.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibBalanceQueryable::GetQueryColumns() const
{
	return ibRegisterViewColumns(m_reg, NavigationSource(), ibRegFold(), m_read);
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibTurnoverQueryable::GetQueryColumns() const
{
	return ibRegisterViewColumns(m_reg, NavigationSource(), m_fold, m_read);
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibBalanceAndTurnoverQueryable::GetQueryColumns() const
{
	return ibRegisterViewColumns(m_reg, NavigationSource(), m_fold, m_read);
}


// ============================================================================
// The three virtual tables as DERIVED TABLES over the materialised surface.
//
// Each one DESCRIBES the reading — which figures, over what range, filtered how — and L2-2 spells
// the SQL. Nothing here builds an expression: that is the point of the level existing.
//
// The parameters land INSIDE the subquery, so the selection happens on the server before the outer
// query sees a row; a join to a catalog is then ordinary SQL. When there is no materialised surface
// these are not called at all — CanReadOnServer() stays false and the live aggregation answers.
// ============================================================================

namespace {

// The condition, as what L2-2 applies inside the read of the turnovers surface: the whole tree, found again on
// the surface's columns and lowered by the door that writes every other WHERE. It took the flat `=` leaves
// once, and a NOT, an OR or a walk through a reference was left out of the read without a word.
//
// 🛑 LOWERED UNDER THE NAME THE ROWS ARE READ BY (`rows`, ibMaterializeReadSpec::m_rowsAlias). A walk through
// a reference is a correlated EXISTS, and its outer column is qualified — by the view's own name when none was
// given, which named a relation the reading no longer selects from: `Item.Kind = &K` asked for
// `<register>_Turnovers.fld…` inside a statement that reads the rows as they stand, and failed on every engine.
std::vector<ibQueryExprPtr> ReadFilters(
	const ibValueMetaObjectAccumulationRegister* reg, const ibQueryPredicatePtr& filter, const ibString& rows)
{
	std::vector<ibQueryExprPtr> out;
	if (reg == nullptr || !filter)
		return out;
	const std::shared_ptr<const ibBackendQueryable> view = reg->GetViewQueryable(reg->GetTurnoverViewName(),
		ibValueMetaObjectAccumulationRegister::ibViewShape::Turnovers);
	if (const ibQueryPredicatePtr condition = ibRegConditionOn(view, filter, ibRegSelectsByDimensions(reg)))
		if (const ibQueryExprPtr lowered = ibDbTableProvider::BuildPredicateIR(view, condition, rows))
			out.push_back(lowered);
	return out;
}

// ⭐ THE ROWS AS THEY STAND, handed to a reading that folds them (all three below): the totals and the
// movements as relations rendered from the register's own declaration (ibRegFillTotalsRows), the filters lowered
// under the one name both are read by. False when the register declares no totals — the reading then has no
// surface to be composed over, and answers as the live road does.
bool ReadRowsAsTheyStand(const ibValueMetaObjectAccumulationRegister* reg, const ibQueryPredicatePtr& filter,
                         const ibString& alias, ibMaterializeReadSpec& r)
{
	if (!ibRegFillTotalsRows(r, reg))
		return false;
	r.m_rowsAlias = alias + ibT("_rows");
	r.m_filters   = ReadFilters(reg, filter, r.m_rowsAlias);
	return true;
}

// The physical fields of every dimension the rows are kept apart by — the key of any read over the surface.
std::vector<ibString> ReadKeys(const ibValueMetaObjectAccumulationRegister* reg, const ibQueryReadColumns& read)
{
	std::vector<ibString> out;
	for (const std::shared_ptr<const ibBackendQueryColumn>& dimension : ibRegisterDimensionColumns(reg, read))
		for (const ibString& f : ColumnFieldNames(*dimension))
			out.push_back(f);
	return out;
}

} // namespace

// ⭐⭐ WHERE THIS READ CUTS BETWEEN THE TOTALS AND THE MOVEMENTS.
//
// The turnovers view carries both: stored rows up to the grain it keeps (a day), and the movements
// themselves for everything after. Which half answers depends entirely on WHERE the question stops:
//
//   at the grain or above it   the totals are complete -- the movement arm is excluded outright, and
//                              a reading of a month costs exactly what it costs today;
//   inside the grain           the totals are complete up to the grain's START, and the rest of the
//                              answer is this grain's movements up to the boundary;
//   at a DOCUMENT              the same, plus the tail that separates documents sharing one instant.
//
// The floor is what keeps a movement from being counted twice -- once by the trigger that rolled it
// into today's total, once by itself. It is computed through `ibDateTime::BeginOfPeriod`, the RAM twin of
// the truncation the trigger renders, because a floor that disagreed with the stored key by one
// second would drop or duplicate a whole grain.

ibQueryRelPtr ibBalanceQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;

	// A balance AS OF A DATE is the turnovers folded up to that moment. The date cannot live in a
	// view, so it lives in this read — which is exactly why the surface is queried rather than
	// stored per date.
	// ⭐ THE BOUNDARY MAY NAME A DOCUMENT, not just a date. Three documents can carry one date, and
	// "the balance as of THIS one" is the question accounting actually asks; a date alone answers
	// about a moment nobody named.
	const ibRegBound bound = ibReadBalanceBound(m_period);

	ibMaterializeReadSpec r;
	// The rows as they stand: this read sums everything up to a moment and groups by the key, so the
	// dressed view's calendar units are never named and its shard fold would only be repeated here.
	if (!ReadRowsAsTheyStand(m_reg, m_filter, alias, r))
		return nullptr;
	r.m_periodColumn  = ibRegValueField(m_reg->GetRegisterPeriod());
	r.m_to            = bound.m_date;
	r.m_keyColumns    = ReadKeys(m_reg, m_read);
	r.m_dropZeroRows  = true;   // no stock means NO ROW, matching the live path
	ibRegFillArmCut(r, m_reg, bound);

	// Names asked for, not spelled: the balance view knows what it publishes, the turnovers view knows
	// what it stores.
	const std::shared_ptr<const ibBackendQueryable> outView = m_reg->GetViewQueryable(m_reg->GetBalanceViewName(),
		ibValueMetaObjectAccumulationRegister::ibViewShape::Balance);
	const std::shared_ptr<const ibBackendQueryable> srcView = m_reg->GetViewQueryable(m_reg->GetTurnoverViewName(),
		ibValueMetaObjectAccumulationRegister::ibViewShape::Turnovers);

	for (const auto res : m_reg->GetResourceArrayObject())
		if (res != nullptr)
			r.m_columns.push_back({ ibRegPhysicalOf(outView, res->GetName() + ibRegFigure::Balance),
			                        ibRegPhysicalOf(srcView, res->GetName() + ibRegFigure::Turnover),
			                        ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::UpToTo, true });

	return RenderMaterializedRead(r, alias);
}

ibQueryRelPtr ibTurnoverQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;

	// ⭐⭐ THE SURFACE HOLDS ROWS PER PERIOD; THE ANSWER IS PER KEY. Those are different things, and
	// reading the first as if it were the second is how "turnovers need no fold" read for a while —
	// an interval spanning four months came back as four rows for one key, each a quarter of the
	// figure, with nothing raised. The RAM oracle (ComputeTurnover) has always grouped and summed;
	// so does the accounting register's own turnover reading. This is the third of three, saying it
	// the same way.
	ibMaterializeReadSpec r;
	// The rows as they stand (see ibBalanceQueryable above): this reading sums and groups by the key — and
	// by the period it truncates ITSELF (ibPeriodTrunc) — so nothing the dressed view computes per row is
	// ever named here.
	if (!ReadRowsAsTheyStand(m_reg, m_filter, alias, r))
		return nullptr;
	// ⭐⭐ A REVERSAL LEAVES NOTHING TO REPORT. `+10` then `-10` on the same key folds every figure to
	// zero, and a row of zeros is not a turnover — it is a movement that undid itself. The figure IS
	// affected (that is what a reversal is for); what a reader must not get is a line claiming
	// something happened. To SEE that it happened, the tree is expanded to the recorder and the line
	// number, which is exactly what the movement arm carries.
	//
	// ⚠ ON THE READING, NOT ON THE VIEW. The view stores rows per period and per arm; the reading is
	// what folds them into the answer, so it is the only place that knows a figure's FINAL value. A
	// HAVING inside the view would drop a stored zero that a movement row was about to offset, and
	// keep a total that netted to zero across the two arms — wrong in both directions.
	//
	// ⚠ THE RULE IS "ANY FIGURE NON-ZERO", not "the net is zero": receipt 10 with expense 10 nets to
	// zero and MUST stay, because something did happen. Only an all-zero row goes.
	r.m_dropZeroRows = true;   // the RAM oracle (ComputeTurnover) has always said this
	r.m_periodColumn = ibRegValueField(m_reg->GetRegisterPeriod());
	r.m_from         = ibReadRegisterBound(m_begin).m_date;
	r.m_to           = ibReadRegisterBound(m_end).m_date;
	r.m_keyColumns   = ReadKeys(m_reg, m_read);

	// ⭐ THE GRAIN — what one row of the answer is, and the only thing a periodicity changes here.
	// The period joins the keys in the GROUP BY, truncated when a calendar unit was named and as it
	// stands when the register's own period was. No window: each period's figures are that period's
	// rows and no others, which is why this reading has no reason to leave the server at any grain.
	if (m_fold.HasPeriod()) {
		r.m_grain      = m_fold.IsCalendar() ? ibMaterializeGrain::Calendar : ibMaterializeGrain::StoredPeriod;
		r.m_periodUnit = m_fold.m_unit;
	}
	// ⭐ BY THE RECORDER OR THE LINE the rows are the movements alone — no stored row carries either — and the
	// movement's own fields join the key as a dimension's do, the period as it stands (#646).
	if (m_fold.FromMovements()) {
		r.m_grain = ibMaterializeGrain::Movements;
		for (const ibString& f : ibRegFieldsOf(m_reg->GetRegisterRecorder()))
			r.m_keyColumns.push_back(f);
		if (m_fold.HasLineNumber())
			for (const ibString& f : ibRegFieldsOf(m_reg->GetRegisterLineNumber()))
				r.m_keyColumns.push_back(f);
	}

	// ⭐ EITHER END MAY REACH BELOW THE GRAIN — "turnovers between this document and that one" is
	// the question, and both ends of it name a moment. Ask for whole days and the stored rows answer
	// alone; ask for noon-to-noon and only the two partial ends come from the movements.
	ibRegFillArmCut(r, m_reg, ibReadRegisterBound(m_end), ibReadRegisterBound(m_begin));

	// Straight through: what the view publishes IS what this reading reports, so both sides of every
	// pair are the same column — and neither side is typed out.
	const std::shared_ptr<const ibBackendQueryable> view = m_reg->GetViewQueryable(m_reg->GetTurnoverViewName(),
		ibValueMetaObjectAccumulationRegister::ibViewShape::Turnovers);

	const bool withSign = (m_reg->GetRegisterType() == ibRegisterType::eBalances);
	// SUMMED, AND ONLY OVER THE INTERVAL. `InRange` rather than a WHERE because the arm cut already
	// decides which rows each half of the union contributes; the bound belongs to the FIGURE, and a
	// row that falls outside adds a zero to its group rather than removing the group. Whatever is
	// then all zeros is dropped by m_dropZeroRows, which needs the aggregate to exist at all.
	auto passThrough = [&](const ibString& logical) {
		const ibString field = ibRegPhysicalOf(view, logical);
		if (!field.IsEmpty())
			r.m_columns.push_back({ field, field, ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange, true });
	};
	for (const auto res : m_reg->GetResourceArrayObject()) {
		if (res == nullptr)
			continue;
		const ibString base = res->GetName();
		passThrough(base + ibRegFigure::Receipt);
		if (withSign)
			passThrough(base + ibRegFigure::Expense);
		passThrough(base + ibRegFigure::Turnover);
	}

	return RenderMaterializedRead(r, alias);
}

ibQueryRelPtr ibBalanceAndTurnoverQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;

	// The symbiosis, in ONE pass: what was carried in, what moved, what remains. Three different
	// conditions over the same scan — which is why an UNPERIODISED reading needs no join and no
	// window, and why a register with an opening balance but no movements still reports.
	ibMaterializeReadSpec r;
	// The rows as they stand (see ibBalanceQueryable above): this reading sums and groups by the key — and
	// by the period it truncates ITSELF (ibPeriodTrunc) — so nothing the dressed view computes per row is
	// ever named here.
	if (!ReadRowsAsTheyStand(m_reg, m_filter, alias, r))
		return nullptr;
	r.m_periodColumn = ibRegValueField(m_reg->GetRegisterPeriod());
	r.m_from         = ibReadRegisterBound(m_begin).m_date;
	r.m_to           = ibReadRegisterBound(m_end).m_date;
	r.m_keyColumns   = ReadKeys(m_reg, m_read);

	// ⭐⭐ PER PERIOD IS A DIFFERENT COMPUTATION, and this is where it now happens instead of in RAM.
	//
	// Broken into periods, each one opens where the previous one closed — a running balance, which
	// the three conditional sums above cannot express at any grain. That is why this reading used to
	// route itself to the live path whenever a periodicity was asked for. With a window node in the
	// IR the accumulation is the server's, and the shape below says so: the figures of the period are
	// plain sums, the two balances are running forms over them.
	//
	// The lower bound travels as the GRAIN containing it, because the window has to accumulate over
	// the periods BEFORE the interval — that accumulation IS the first period's opening balance.
	const bool periodised = m_fold.HasPeriod();
	if (periodised) {
		r.m_grain      = m_fold.IsCalendar() ? ibMaterializeGrain::Calendar : ibMaterializeGrain::StoredPeriod;
		r.m_periodUnit = m_fold.m_unit;
		r.m_fromGrain  = (r.m_from.GetType() == TYPE_DATE && m_fold.IsCalendar())
			? ibValue(r.m_from.GetDate().BeginOfPeriod(m_fold.m_unit))
			: r.m_from;
	}
	// Same rule as the turnover reading above — and here the opening and closing balances count as
	// figures too, so a key carried in with a balance still reports even if nothing moved.
	r.m_dropZeroRows = true;

	// ⭐ EITHER END MAY REACH BELOW THE GRAIN — "turnovers between this document and that one" is
	// the question, and both ends of it name a moment. Ask for whole days and the stored rows answer
	// alone; ask for noon-to-noon and only the two partial ends come from the movements.
	ibRegFillArmCut(r, m_reg, ibReadRegisterBound(m_end), ibReadRegisterBound(m_begin));

	// ⭐ THE PHYSICAL NAMES ARE ASKED FOR, NOT SPELLED. Every one of these used to be written by hand
	// as `<Resource>` + `"_OpeningBalance"` — the storage spelling, typed out a fourth time, in a file
	// that already knows the figure suffixes and already holds a view that carries both names. Two
	// writings of one name is how they drift; here it would drift silently, because a read spec naming
	// a column the view does not have returns NULLs rather than an error.
	//
	// So each figure is looked up ON THE VIEW and hands over its own physical name. The logical side
	// is `ibRegFigure`; the physical side is the column's business, and nothing here spells either.
	const std::shared_ptr<const ibBackendQueryable> out = m_reg->GetViewQueryable(m_reg->GetBalanceAndTurnoverViewName(),
		ibValueMetaObjectAccumulationRegister::ibViewShape::BalanceAndTurnovers);
	const std::shared_ptr<const ibBackendQueryable> src = m_reg->GetViewQueryable(m_reg->GetTurnoverViewName(),
		ibValueMetaObjectAccumulationRegister::ibViewShape::Turnovers);
	if (out == nullptr || src == nullptr)
		return nullptr;

	// ⭐⭐ PER CALENDAR PERIOD, EVERY PERIOD — a month where a balance stands and nothing moved is a row with zero
	// movement, a month with neither is no row (Max, 2026-09-16, said of the accounting register and "the same
	// will be true here"). The window below answers only the periods something moved in, so a calendar
	// periodicity over an interval with both ends is read on the calendar grid instead — the same grid the
	// accounting register's periodised reading stands on (ibRegRunningGrid, registerQueryLowering.h). A
	// register without balances has nothing to carry into an empty period and keeps the window.
	const bool withSign = (m_reg->GetRegisterType() == ibRegisterType::eBalances);
	const std::vector<ibDateTime> calendar = (periodised && withSign && m_fold.IsCalendar())
		? ibRegCalendarOf(r.m_from, r.m_to, m_fold.m_unit) : std::vector<ibDateTime>();
	// ⭐ …AND BY THE RECORDER OR THE LINE, NO CALENDAR AT ALL: a row per movement, each opening where the one before it
	// closed, the same two reads under it (ibRegRunningMovements, #646). The movement's own fields join the key of the
	// movements' read only — the balance carried in is the key's, not a document's.
	const bool byMovement = m_fold.FromMovements();
	if (!calendar.empty() || byMovement) {
		// The movement per key per period, inside the interval — or per movement.
		ibMaterializeReadSpec t = r;
		std::vector<ibColumnSlot> movementFields;
		if (byMovement) {
			t.m_grain        = ibMaterializeGrain::Movements;
			t.m_dropZeroRows = false;   // a movement of nothing still stands between two balances; pruned below, after the run
			movementFields = DescribeColumnLayout(*m_reg->GetRegisterRecorder()->GetQueryColumn());
			if (m_fold.HasLineNumber())
				for (const ibColumnSlot& slot : DescribeColumnLayout(*m_reg->GetRegisterLineNumber()->GetQueryColumn()))
					movementFields.push_back(slot);
			for (const ibColumnSlot& slot : movementFields)
				t.m_keyColumns.push_back(slot.m_name);
		}
		else
			t.m_fromGrain = ibValue(calendar.front());
		// The balance each key carries in — NOT pruned, and grouped over every row up to the end, so it is also
		// the set of every key that holds a balance or moves in the interval.
		ibMaterializeReadSpec o = r;
		o.m_grain        = ibMaterializeGrain::Whole;
		o.m_fromGrain    = ibValue();
		o.m_dropZeroRows = false;

		std::vector<ibString> passThrough, published;
		std::vector<ibRegRunningFigure> running;
		for (const auto res : m_reg->GetResourceArrayObject()) {
			if (res == nullptr)
				continue;
			const ibString base = res->GetName();
			const ibString turn = ibRegPhysicalOf(src, base + ibRegFigure::Turnover);
			const ibString receipt  = ibRegPhysicalOf(out, base + ibRegFigure::Receipt);
			const ibString expense  = ibRegPhysicalOf(out, base + ibRegFigure::Expense);
			const ibString turnover = ibRegPhysicalOf(out, base + ibRegFigure::Turnover);
			const ibString opening  = ibRegPhysicalOf(out, base + ibRegFigure::OpeningBalance);
			const ibString closing  = ibRegPhysicalOf(out, base + ibRegFigure::ClosingBalance);
			t.m_columns.push_back({ receipt,  ibRegPhysicalOf(src, base + ibRegFigure::Receipt), ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange, true });
			t.m_columns.push_back({ expense,  ibRegPhysicalOf(src, base + ibRegFigure::Expense), ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange, true });
			t.m_columns.push_back({ turnover, turn, ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange, true });
			o.m_columns.push_back({ opening,  turn, ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::BeforeFrom, true });
			passThrough.insert(passThrough.end(), { receipt, expense, turnover });
			running.push_back({ turnover, opening, opening, closing });
			published.insert(published.end(), { opening, receipt, expense, turnover, closing });
		}

		const ibString aG = alias + ibT("_g");
		const ibQueryRelPtr openRead = RenderMaterializedRead(o, alias + ibT("_or"));
		const ibQueryRelPtr turnRead = RenderMaterializedRead(t, alias + ibT("_tr"));
		const ibQueryRelPtr grid = byMovement
			? ibRegRunningMovements(openRead, turnRead, r.m_from, r.m_periodColumn, r.m_keyColumns, movementFields, passThrough, running, alias)
			: ibRegRunningGrid(openRead, turnRead, calendar, r.m_periodColumn, r.m_keyColumns, passThrough, running, alias);
		if (grid == nullptr)
			return nullptr;

		// A period of the grid that holds no balance and saw no movement is no row — the same "any figure
		// non-zero" the window read prunes by.
		ibQueryExprPtr anyFigure;
		std::vector<ibQueryProjItem> projection;
		for (const ibString& key : r.m_keyColumns)
			projection.push_back({ ibCol(aG, key), key });
		projection.push_back({ ibCol(aG, r.m_periodColumn), r.m_periodColumn });
		for (const ibColumnSlot& slot : movementFields)
			projection.push_back({ ibCol(aG, slot.m_name), slot.m_name });
		for (const ibString& name : published) {
			const ibQueryExprPtr one = ibBinOp(ibQueryBinOp::Ne, ibCol(aG, name), ibRegTypedZero());
			anyFigure = anyFigure ? ibBinOp(ibQueryBinOp::Or, anyFigure, one) : one;
			projection.push_back({ ibCol(aG, name), name });
		}
		ibQueryRelPtr rows = ibSubquery(grid, aG);
		if (anyFigure)
			rows = ibFilter(rows, anyFigure);
		return ibSubquery(ibProject(rows, std::move(projection)), alias);
	}

	for (const auto res : m_reg->GetResourceArrayObject()) {
		if (res == nullptr)
			continue;
		const ibString base = res->GetName();
		const ibString turn = ibRegPhysicalOf(src, base + ibRegFigure::Turnover);
		const ibString rec  = ibRegPhysicalOf(src, base + ibRegFigure::Receipt);
		const ibString exp  = ibRegPhysicalOf(src, base + ibRegFigure::Expense);

		if (periodised) {
			// Rows are grouped by the period, so each figure of a period is a sum of that period's rows.
			// Only the two balances look outside their own row — backwards, along the periods, which is
			// exactly what a running form does.
			// ⚠ …AND THE MOVEMENTS ARE STILL CONDITIONED TO THE INTERVAL. The read carries the history
			// the balances are made of, the morning before an interval that starts at noon among it, and
			// a period's receipt summed over everything it holds would count that morning.
			r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::OpeningBalance), turn, ibString(), ibMaterializeAgg::RunningSumExcludingCurrent, ibMaterializeWhen::Always, true });
			r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::Receipt),        rec,  ibString(), ibMaterializeAgg::Value,                      ibMaterializeWhen::InRange, true });
			r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::Expense),        exp,  ibString(), ibMaterializeAgg::Value,                      ibMaterializeWhen::InRange, true });
			r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::Turnover),       turn, ibString(), ibMaterializeAgg::Value,                      ibMaterializeWhen::InRange, true });
			r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::ClosingBalance), turn, ibString(), ibMaterializeAgg::RunningSum,                 ibMaterializeWhen::Always, true });
			continue;
		}

		r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::OpeningBalance), turn, ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::BeforeFrom, true });
		r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::Receipt),        rec,  ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange,    true });
		r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::Expense),        exp,  ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange,    true });
		r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::Turnover),       turn, ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::InRange,    true });
		r.m_columns.push_back({ ibRegPhysicalOf(out, base + ibRegFigure::ClosingBalance), turn, ibString(), ibMaterializeAgg::Value, ibMaterializeWhen::UpToTo,     true });
	}

	return RenderMaterializedRead(r, alias);
}
