////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : information register metadata - SLICE: the reading and its virtual table
////////////////////////////////////////////////////////////////////////////
//
// ONE PLACE FOR THE SLICE. The reading is a clean function ON THE METAOBJECT (its own table and
// dimensions are what a slice is made of); the companion queryable publishes it to L3; and the
// manager keeps nothing of it - it builds the companion, reads it through the door and dresses the
// rows for a script (informationRegisterManager_impl.cpp).
//
// ⚠ AND THERE IS NO VIEW HERE, on purpose. A slice is "the record nearest a MOMENT", so the answer
// depends on the moment asked for - there is nothing to accumulate and nothing a materialised
// surface could hold. The accumulation register materialises because a SUM does not depend on the
// question; a slice does. The register table IS the source, and the slice is a query over it.
//

#include "informationRegister.h"
#include "informationRegisterManager.h"

#include "backend/system/value/valueMap.h"
#include "backend/system/value/valueTable.h"
#include "backend/appData.h"
#include "backend/session/session.h"
#include "backend/query/dataQueryBuilder.h"                  // L3 door — From(slice) + Select materialises the slice through L3
#include "backend/query/provider/database/dbTableProvider.h" // ibDbTableProvider::GetValueAttribute — the DB value-assembly
#include "backend/databaseLayer/databaseQueryBuilder.h"   // L2 — structured IR for the slice self-join (ComputeSlice)
#include "backend/query/provider/database/registerQueryLowering.h"  // ibRegFieldsOf / ibRegCompositeIR (shared lowering)

#include <functional>   // the condition split by what it names


// ibValueMetaObjectInformationRegister::ComputeSlice — THE one place the period-slice
// is computed, and it belongs to the REGISTER (it is the register's own table /
// dimensions / SQL knowledge): build the self-join query, run it, materialise the
// slice table (one row per dimension key). The slice companion queryable calls it
// through m_reg, so BOTH the runtime (the manager's Slice* / Get*) and the L3 door
// (ComputeRows, when it materialises a query) reach this one compute — no parallel
// paths. The period bound is the only difference: last = MAX / "<=", first = MIN / ">=".
// The recorder's IDENTITY field — the reference id, asked by ROLE. Not "the first value field":
// a reference spreads to _TYPE, _RTRef, _RRRef, and the one that identifies the row is the last of
// those. Empty when the register has no recorder.
static ibString RecorderIdField(const ibValueMetaObjectInformationRegister* meta)
{
	const ibValueMetaObjectAttributeBase* recorder = meta->HasRecorder() ? meta->GetRegisterRecorder() : nullptr;
	if (recorder == nullptr)
		return ibString();

	for (const ibColumnSlot& slot : DescribeColumnLayout(*recorder->GetQueryColumn()))
		if (slot.m_role == ibColumnRole::ReferenceId)
			return slot.m_name;
	return ibString();
}

// ⭐ WHERE THE SLICE STOPS — an instant, or an instant AND the document at it.
//
// A register SUBORDINATE TO A RECORDER can hold several records under one period for one key, so a
// date alone cannot say which of them the slice is taken before: three documents on one day are
// three different answers. The recorder separates them, compared after the period and in the same
// order the moment value compares by — one order, so the server and the runtime cannot disagree
// about which document came first.
//
// Without a recorder (an independent register) the period IS the key, and the plain comparison is
// the whole boundary.
static ibQueryExprPtr SliceBoundaryPredicate(const ibValueMetaObjectInformationRegister* meta,
                                             const ibMetaData* metaData,
                                             const ibValueMetaObjectAttributeBase* periodAttr,
                                             const ibRegBound& bound, bool last, ibQueryBinOp periodOp)
{
	// ⭐ NO MOMENT NAMED MEANS NO BOUNDARY — the whole register, sliced. `SliceLast` written without a
	// date is "the latest of each key, whenever that was", which is what the balance's own `Period`
	// argument already means when it is left out ("the reading runs to the last movement there is").
	// Compared against an empty date instead, every row failed the test and the slice came back
	// EMPTY — a register full of prices answering that it has none (measured 2026-09-05).
	if (bound.m_date.IsEmpty())
		return nullptr;

	// ⭐ A PERIOD KEPT TO THE PERIODICITY IS COMPARED AT IT (Max, 2026-09-15): a record is its day's whatever time it
	// holds, so the moment is carried to the period's edges rather than the column truncated (its index still serves).
	// A record at its period's start — every one written since — compares exactly as before.
	const ibTotalsPeriod grain = meta->GetPeriodicityUnit();
	const bool grained = grain != ibTotalsPeriod::Second && bound.m_date.GetType() == TYPE_DATE;
	auto periodIs = [&](ibQueryBinOp op) -> ibQueryExprPtr {   // the record's period `op` the moment
		auto compare = [&](ibQueryBinOp o, const ibValue& v) {
			return ibRegCompositeIR(periodAttr->GetQueryColumn(), metaData, v, o);
		};
		if (!grained)
			return compare(op, bound.m_date);
		const ibDateTime moment = bound.m_date.GetDate();
		const ibDateTime start = moment.BeginOfPeriod(grain);
		const ibValue next(start.BeginOfNextPeriod(grain));
		const ibValue edge = start == moment ? bound.m_date : next;   // the first period start not before the moment
		switch (op) {
		case ibQueryBinOp::Lt: return compare(ibQueryBinOp::Lt, edge);
		case ibQueryBinOp::Le: return compare(ibQueryBinOp::Lt, next);
		case ibQueryBinOp::Gt: return compare(ibQueryBinOp::Ge, next);
		case ibQueryBinOp::Ge: return compare(ibQueryBinOp::Ge, edge);
		default:   // equal: only a moment that starts a period is one
			return start == moment
				? ibBinOp(ibQueryBinOp::And, compare(ibQueryBinOp::Ge, edge), compare(ibQueryBinOp::Lt, next))
				: nullptr;
		}
	};

	const ibQueryExprPtr plain = periodIs(periodOp);
	if (!bound.HasRecorder() || !meta->HasRecorder() || meta->GetRegisterRecorder() == nullptr)
		return plain;

	// Strictly past the instant, OR inside it and no later than the document named.
	const ibQueryBinOp strictly = last ? ibQueryBinOp::Lt : ibQueryBinOp::Gt;
	const ibQueryBinOp within   = periodOp;   // carries the Including / Excluding side already

	const ibQueryExprPtr past = periodIs(strictly), at = periodIs(ibQueryBinOp::Eq);
	if (!at)
		return past;   // a moment inside a period: no record's period is that instant
	return ibBinOp(ibQueryBinOp::Or, past,
		ibBinOp(ibQueryBinOp::And, at,
			ibRegCompositeIR(meta->GetRegisterRecorder()->GetQueryColumn(), metaData, bound.m_recorder, within)));
}

// ⭐ THE SLICE AS A RELATION, whoever reads it: the derived table a query joins and folds on the server
// (ibSliceQueryable::GetSourceRelation), and the statement ComputeSlice reads into memory. One text, so the two roads
// cannot answer differently.
static ibQueryRelPtr BuildSliceIR(const ibValueMetaObjectInformationRegister* meta,
	const ibValue& cPeriod, const ibQueryPredicatePtr& cFilter, ibSliceEnd end)
{
	const ibMetaData* const metaData = meta->GetMetaData();

	// The condition arrives already a predicate — a script's Structure through ibRegFilterPredicate, a
	// query's written into the table's parameters (the consumed slot) — and it arrives WHOLE: NOT, OR, IN,
	// a walk through a reference. It is taken apart by WHAT IT NAMES, because that decides where it may
	// stand without changing what a slice is:
	//
	//   the KEYS ONLY   a condition on the dimensions narrows which keys are sliced and changes nothing
	//                   inside any of them — it goes under the slice, and a price asked for one item
	//                   reads that item's prices and no one else's;
	//   anything else   a resource, the recorder: filtered BEFORE the slice it would answer "the last
	//                   record that has this price" instead of "the last record, if it has this price" —
	//                   so it stands over the finished slice, where it means what it says.
	//
	// Each half is lowered by the door that writes every other WHERE (a walk is a correlated EXISTS).
	const std::shared_ptr<const ibBackendQueryable> registerTable = meta->GetQueryable();
	ibQueryPredicatePtr byKey, overSlice;
	{
		const std::function<bool(const std::shared_ptr<const ibBackendQueryColumn>&)> anyField =
			[](const std::shared_ptr<const ibBackendQueryColumn>&) { return true; };
		const std::function<bool(const std::shared_ptr<const ibBackendQueryColumn>&)> isKey = ibRegSelectsByDimensions(meta);
		std::function<void(const ibQueryPredicatePtr&)> split = [&](const ibQueryPredicatePtr& node) {
			if (!node)
				return;
			if (node->m_kind == ibQueryPredicateKind::And) {
				for (const ibQueryPredicatePtr& child : node->m_children)
					split(child);
				return;
			}
			if (ibRegConditionOnlyNames(node, isKey))
				byKey = ibRegBothConditions(byKey, node);
			else
				overSlice = ibRegBothConditions(overSlice, node);
		};
		split(ibRegConditionOn(registerTable, cFilter, anyField));
	}
	const auto lowered = [&](const ibQueryPredicatePtr& condition, const ibString& qualifier) {
		return ibDbTableProvider::BuildPredicateIR(registerTable, condition, qualifier);
	};

	// Build the slice query through L2 (structured IR, dialect-free) instead of
	// hand-concatenated SQL: an aggregate subquery finds the boundary period per
	// dimension key (agg over the period, GROUP BY the keys), self-joined back to the
	// register table for the full record, then the dimension filter. Values ride as
	// bound Const — the renderer binds them; no per-DBMS SQL, no manual positional bind.
	const ibString table = meta->GetPhysicalTableName();
	const ibValueMetaObjectAttributeBase* periodAttr = meta->GetRegisterPeriod();

	// Field-list + composite-predicate lowering are shared across register managers
	// (registerQueryLowering.h): ibRegFieldsOf / ibRegCompositeIR.

	// ⭐ BOTH HALVES FROM ONE FACT. The LAST slice looks backwards (`period <= moment`) and takes
	// the greatest period in each group; the FIRST looks forwards and takes the least. Written as
	// two strings passed in separately, the pair could disagree — and the chain that parsed them
	// defaulted silently, so a typo produced a wrong slice instead of a complaint.
	const bool last = (end == ibSliceEnd::Last);
	const ibString     aggregateFn = last ? ibT("MAX") : ibT("MIN");

	// ⭐⭐ A SLICE TAKES IN ITS DATE - what was set on that day holds on it - where a balance stands before it (ibReadBalanceBound):
	// a bare date, a moment naming a document, or a Boundary saying which side of that position is meant. One
	// function for every entrance (ibReadRegisterBound), so `SliceLast(date)` and
	// `SliceLast(Boundary(moment, Excluding))` differ only in what they mean, never in how they
	// are read.
	const ibRegBound bound = ibReadRegisterBound(cPeriod);

	// EXCLUDING opens the comparison rather than nudging the value — the same rule the register
	// cut follows, and for the same reason: moving the instant instead would guess at the grain
	// and still admit whatever was recorded within it.
	const ibQueryBinOp periodOp = last
		? (bound.m_excluding ? ibQueryBinOp::Lt : ibQueryBinOp::Le)
		: (bound.m_excluding ? ibQueryBinOp::Gt : ibQueryBinOp::Ge);

	// ⭐⭐ THE SLICE IS THE RECORD: every field of every attribute the reader below reads it by — the period, the
	// keys, the resources, the register's own attributes, and under a recorder its recorder, line and activity. Both
	// roads projected only what they ranked or joined by: a staff register's slice came back without its recorder,
	// and the reader raised on each field it did not find, three a row (2026-12-18); the aggregate road lost the
	// resources too.
	std::vector<ibString> recordFields;
	for (const auto object : meta->GetGenericAttributeArrayObject())
		for (const ibString& f : ibRegFieldsOf(object))
			recordFields.push_back(f);

	// ⭐⭐ THE BOUNDARY PER KEY, THEN ITS RECORD — aggregates, and not a ranking (ROW_NUMBER over the key). A reader's join
	// or condition on a key reaches into a GROUP BY and stops at a window: Firebird ranked the whole register again for
	// every row a slice was LEFT-joined to. Measured 2026-12-23, 160 000 records of 40 000 keys: joined to 800 rows 39 ms
	// against 0.8 s A ROW; whole 330 ms against 710. It is also what an engine without windows can read.

	// ACTIVE EXISTS ONLY WHERE THE REGISTER IS SUBORDINATE TO A RECORDER — it is contributed by
	// FillArrayObjectByPredefinedAttribute under that condition, so an INDEPENDENT register (the
	// default) has no such column. Asking for it anyway produced SQL naming a field the table
	// does not have; the exception was swallowed and the slice came back
	// EMPTY — which reads as "no data yet", not as "the query was wrong".
	const ibQueryExprPtr isActive = meta->HasRecorder()
		? ibRegCompositeIR(meta->GetRegisterActive()->GetQueryColumn(), metaData, ibValue(true), ibQueryBinOp::Eq) : nullptr;
	const ibQueryExprPtr withinBound = SliceBoundaryPredicate(meta, metaData, periodAttr, bound, last, periodOp);

	// Level 1 — boundary period per dimension key (aggregate subquery T1). The period
	// TYPE is grouped + projected bare; the period value is aggregated (MAX / MIN);
	// the dimensions are grouped + projected (the slice key).
	//
	// A register SUBORDINATE TO A RECORDER needs one more test after this one — see the tie
	// break below: the boundary period alone does not name a single row there.
	std::vector<ibQueryProjItem> l1proj;
	std::vector<ibQueryExprPtr>  groupKeys;
	const std::vector<ibString> periodFields = ibRegFieldsOf(periodAttr);
	for (size_t i = 0; i < periodFields.size(); ++i) {
		if (i == 0) {   // _TYPE tag: grouped + projected bare
			l1proj.push_back(ibQueryProjItem{ ibCol(periodFields[i]), ibString() });
			groupKeys.push_back(ibCol(periodFields[i]));
		}
		else {          // period value: aggregated (the boundary), NOT grouped
			l1proj.push_back(ibQueryProjItem{ ibFunc(aggregateFn, { ibCol(periodFields[i]) }), periodFields[i] });
		}
	}
	// ⭐⭐ THE SLICE IS KEYED BY THE DIMENSIONS. A RESOURCE IS WHAT IT ANSWERS WITH: joined to the GROUP BY it made the
	// boundary per (key, value), and `SliceLast` returned every record whose value ever changed instead of the last one per
	// key — three currencies, seven rows (measured 2026-09-05).
	auto addKeyCols = [&](const ibValueMetaObjectAttributeBase* a) {
		for (const ibString& f : ibRegFieldsOf(a)) {
			l1proj.push_back(ibQueryProjItem{ ibCol(f), ibString() });
			groupKeys.push_back(ibCol(f));
		}
	};
	for (const auto object : meta->GetDimensionArrayObject()) addKeyCols(object);

	ibDatabaseQueryBuilder l1;
	l1.From(table).Where(isActive).Where(withinBound).Project(l1proj);
	// The key half of the condition narrows the keys a boundary is looked for (see the split above).
	if (byKey)
		l1.Where(lowered(byKey, table));
	for (const ibQueryExprPtr& gk : groupKeys) l1.GroupBy(gk);

	// Level 2 — the boundary joined back to the table for the full record, on the period and the dimensions. Joining on
	// the resources as well would ask the table for the row that already matched itself.
	std::vector<ibString> keyFields = ibRegFieldsOf(periodAttr);
	for (const auto object : meta->GetDimensionArrayObject())
		for (const ibString& f : ibRegFieldsOf(object))
			keyFields.push_back(f);
	const auto sameKey = [&keyFields](const ibString& one, const ibString& other) {
		ibQueryExprPtr same;
		for (const ibString& f : keyFields) {
			const ibQueryExprPtr eq = ibBinOp(ibQueryBinOp::Eq, ibCol(one, f), ibCol(other, f));
			same = same ? ibBinOp(ibQueryBinOp::And, same, eq) : eq;
		}
		return same;
	};

	// The rows a record is chosen among. An independent register's key IS the period and the dimensions: the boundary has
	// named its row. A recorder's may hold others at that period, and what the first level passed over is passed over here
	// too — a record not active, one of a document past the document the moment names.
	const auto candidates = [&](const ibString& alias) -> ibQueryRelPtr {
		if (!meta->HasRecorder())
			return ibScan(table, alias);
		std::vector<ibQueryProjItem> record;
		for (const ibString& f : recordFields)
			record.push_back(ibQueryProjItem{ ibCol(f), f });
		ibDatabaseQueryBuilder rows;
		rows.From(table).Where(isActive).Where(withinBound).Project(record);
		return ibSubquery(rows.Build().m_root, alias);
	};

	std::vector<ibQueryProjItem> l2proj;
	for (const ibString& f : recordFields)
		l2proj.push_back(ibQueryProjItem{ ibCol(ibT("T2"), f), f });

	ibDatabaseQueryBuilder l2;
	l2.From(ibSubquery(l1.Build().m_root, ibT("T1")))
	  .Join(candidates(ibT("T2")), sameKey(ibT("T1"), ibT("T2")), ibQueryJoinType::Inner)
	  .Project(l2proj);

	// ⭐⭐ THE PERIOD DOES NOT PICK A ROW WHEN THE REGISTER IS SUBORDINATE TO A RECORDER.
	//
	// There the key is recorder + line, so several records can sit under one period for one
	// dimension set — three documents on one day are three different answers, and MAX(period)
	// has nothing to choose between them. It would return whichever the engine happened to join
	// first: never an error, never the same one twice, and wrong in a way nobody would question.
	//
	// So the record taken is the one NO OTHER STANDS PAST: by the recorder, in the direction the slice reads (the greatest
	// for a last slice, the least for a first) as a moment compares references: by the type, then by the reference id —
	// and by the line within one document.
	if (const ibString recorderId = RecorderIdField(meta); !recorderId.IsEmpty()) {
		const ibQueryBinOp past = last ? ibQueryBinOp::Gt : ibQueryBinOp::Lt;
		const ibString line = ibRegValueField(meta->GetRegisterLineNumber());
		const ibString recorderType = ibRegFieldOfRole(meta->GetRegisterRecorder()->GetQueryColumn(), ibColumnRole::ReferenceType);
		const auto compare = [](ibQueryBinOp op, const ibString& f) {
			return ibBinOp(op, ibCol(ibT("R"), f), ibCol(ibT("T2"), f));
		};
		// ⚠ THE ORDER OF THE TWO IS A CASE AND NOT AN OR. An OR of comparisons on the recorder is something an index can
		// serve, and Firebird took the one it can — the register's (period, recorder) — reading the whole day's records for
		// each of them instead of the few of one key: 62 800 records did not answer in a minute, and answer in 0.4 s so
		// (measured 2026-12-23).
		// It answers with the line — a field, which types itself where a constant is a bare parameter Firebird refuses.
		const ibQueryExprPtr itsLine = ibCol(ibT("R"), line);
		const ibQueryExprPtr ofOneType = compare(ibQueryBinOp::Eq, recorderType);
		ibDatabaseQueryBuilder other;
		other.From(candidates(ibT("R")))
		     .Where(sameKey(ibT("R"), ibT("T2")))
		     .Where(ibIsNull(ibCase({
		            { compare(past, recorderType), itsLine },
		            { ibBinOp(ibQueryBinOp::And, ofOneType, compare(past, recorderId)), itsLine },
		            { ibBinOp(ibQueryBinOp::And, compare(ibQueryBinOp::Eq, recorderId), compare(past, line)), itsLine } }),
		            /*negated*/ true))
		     .Project({ ibQueryProjItem{ ibCol(ibT("R"), recorderId), ibString() } });
		l2.Where(ibExists(other.Build().m_root, /*negated*/ true));
	}

	// Level 3 — the rest of the condition over the joined slice: SELECT * FROM (l2) AS lastTable WHERE ….
	ibDatabaseQueryBuilder l3;
	l3.From(ibSubquery(l2.Build().m_root, ibT("lastTable")));
	if (overSlice)
		l3.Where(lowered(overSlice, ibT("lastTable")));

	return l3.Build().m_root;
}

ibQueryRamTable ibValueMetaObjectInformationRegister::ComputeSlice(
	const ibValue& cPeriod, const ibQueryPredicatePtr& cFilter, ibSliceEnd end) const
{
	const ibValueMetaObjectInformationRegister* meta = this;

	ibRequireOpenBase();

	// L3's own table (no runtime ibValueModelTable) — keyed by the application's metaId (a package's attribute of the
	// register beside the register's own); the script egress (ibRegSelectionToTable) rebuilds the runtime table from
	// the selection + the slice's columns.
	ibQueryRamTable retTable;
	for (const auto object : meta->GetGenericAttributeArrayObject())
		retTable.AddColumn(object->GetAppMetaId(), object->GetName(), object->GetTypeDesc());

	// A slice is cut by a period, so a register that keeps none — neither its own nor a recorder's — has no slice.
	if (meta->HasPeriod() || meta->HasRecorder()) {
		// Run through L2 (session holder) + materialise the slice table BY metaId — the
		// columns read back the same way the door / record form read them.
		//
		// 🛑 NOT WRAPPED IN `catch (...) {}` ANY MORE. It was, and the comment ninety lines up says
		// what that cost: a query naming a column the table does not have raised, the catch ate it,
		// and the slice came back EMPTY — which reads as "no data yet", not as "the query was wrong".
		// With two roads to this answer the silence would be worse still, since the one that broke
		// would be the one nobody looked at. A slice that cannot be computed is an error, and the
		// caller is entitled to hear which.
		// One buffer for every row, laid down whole (AppendRow, #646); a value that could not be read is not a cell.
		std::vector<ibQueryId> ids;
		std::vector<ibValue> cells;
		ibQueryIR sliceIr;
		sliceIr.m_root = BuildSliceIR(meta, cPeriod, cFilter, end);
		ibQueryResult rs = ibDatabaseQueryBuilder().ExecuteIR(sliceIr);
		while (rs.Next()) {
			ids.clear();
			cells.clear();
			for (const auto object : meta->GetGenericAttributeArrayObject()) {
				ibValue retValue;
				if (ibDbTableProvider::GetValueAttribute(object, retValue, rs)) {
					ids.push_back(object->GetAppMetaId());
					cells.push_back(std::move(retValue));
				}
			}
			retTable.AppendRow(ids, cells);
		}
	}

	return retTable;
}

//********************************************************************************************
//*    Slice companion queryable — a self-contained relation L3 reads / joins                *
//********************************************************************************************
// ComputeRows is the door's read hook for a computed (RAM) source: it builds the slice
// table from the filters baked into THIS instance's ctor (period + dimension filter)
// through the register's own compute (m_reg->ComputeSlice). Both the runtime (the
// manager's Slice* / Get*, which construct a configured slice and From() it) and a
// materialised query / JOIN reach that one place. All navigation forwards to the register.

// ⭐ A SLICE STANDS ON THE SERVER, as a balance does: a relation inside the statement that reads it. Read into memory it
// was carried out of the database whole and joined there — a department's rates, 800 rows of a LEFT JOIN, took 4.5 s
// over 40 000 employees (measured 2026-12-23).
bool ibSliceQueryable::CanReadOnServer() const
{
	return m_reg != nullptr && db_query != nullptr && (m_reg->HasPeriod() || m_reg->HasRecorder());
}

ibQueryRelPtr ibSliceQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;
	return ibSubquery(BuildSliceIR(m_reg, m_period, m_filter, End()), alias);
}

ibQueryRamTable ibSliceQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	// The slice's own scoping (period + dimension filter) rode in the ctor; build the
	// table from it. Extra door conditions (a further Where on the slice) compose on
	// top once the post-filter / JOIN-over-computed node lands — the manager path
	// passes none.
	return m_reg->ComputeSlice(m_period, m_filter, End());
}

// (The eight navigation methods forward to the register's own queryable — now shared in
// the ibComputedRegisterQueryable base; a slice returns the register's real records.)
