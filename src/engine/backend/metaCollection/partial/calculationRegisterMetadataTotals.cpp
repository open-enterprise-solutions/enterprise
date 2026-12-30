////////////////////////////////////////////////////////////////////////////
//	Description : calculation register metadata - the READINGS and their virtual tables
////////////////////////////////////////////////////////////////////////////
//
// ONE PLACE FOR THE READINGS, as the accumulation and accounting registers have one for their totals. Nothing is
// kept beside the records (calculationRegister.h, "The fact — a reading of the records"); what is here READS them:
// the fact, a relation over the records and the chart's Displacing section, and the companion that publishes it
// to L3 as `<Register>.ActualActionPeriod`; the base (GetBase), and the same reading as `<Register>.Base<BaseRegister>`.
//

#include "calculationRegister.h"
#include "chartOfCalculationTypes.h"                                // the Displacing section the fact reads

#include "backend/calculation/calculation.h"                         // ibScheduleSeries — a schedule summed over any days
#include "backend/databaseLayer/databaseQueryBuilder.h"             // L2 — the readings' relations
#include "backend/query/columnLayout.h"                             // ColumnFieldNames
#include "backend/query/provider/database/registerQueryLowering.h"  // ibRegFieldsOf / ibRegCompositeIR / the surface cache
#include "backend/metaCollection/dimension/metaDimensionObject.h"    // a position's dimensions
#include "backend/metaCollection/resource/metaResourceObject.h"      // its figures
#include "backend/metaCollection/partial/reference/reference.h"      // the base: a Base row's owner, as the type it is
#include "backend/query/provider/database/dbTableProvider.h"         // the base: a field's value off a row (GetValueAttribute)
#include "backend/system/value/valueArray.h"                         // the base: GetBase's arguments
#include "backend/system/value/valueMap.h"
#include "backend/query/queryRamTable.h"                             // the base: the table GetBase answers, filled fast
#include "backend/query/tempColumn.h"                                // ibTempColumn — the columns a reading adds to a record's own
#include "backend/metaData.h"                                        // the schedule data: the schedule register, by its id
#include "backend/backend_exception.h"                               // ibBackendAccessException — a base register its reader may not read

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>

// The names the fact publishes beside a record's own — what a query writes.
namespace ibCalcFactColumn {
	inline constexpr const ibChar* PositionStart  = ibT("PositionStart");
	inline constexpr const ibChar* PositionEnd    = ibT("PositionEnd");
}

static const ibChar* const ibCalcFactName = ibT("ActualActionPeriod");

// ============================================================================
// The records and the Displacing section by physical names
// ============================================================================

namespace {

// The schedule register a register is bound to, or none.
const ibValueMetaObjectRegisterData* ibCalcScheduleRegister(const ibValueMetaObjectCalculationRegister* reg)
{
	const ibCalcScheduleDescription& scheduleDesc = reg->GetScheduleDesc();
	const ibMetaData* metaData = reg->GetMetaData();
	if (!scheduleDesc.IsOk() || metaData == nullptr)
		return nullptr;
	const ibValueMetaObjectRegisterData* schedule = metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(scheduleDesc.GetRegister());
	return schedule != nullptr && !schedule->IsDeleted() ? schedule : nullptr;
}

// What a schedule is linked through: a field of the record, and the schedule's dimension it answers for.
std::vector<std::pair<const ibValueMetaObjectAttributeBase*, const ibValueMetaObjectAttributeBase*>> ibCalcScheduleLinks(
	const ibValueMetaObjectCalculationRegister* reg, const ibValueMetaObjectRegisterData* schedule)
{
	std::vector<std::pair<const ibValueMetaObjectAttributeBase*, const ibValueMetaObjectAttributeBase*>> links;
	for (const ibCalcScheduleLink& link : reg->GetScheduleDesc().GetLinks()) {
		const ibValueMetaObjectAttributeBase* field = reg->FindAnyAttributeObjectByFilter(link.m_field);
		const ibValueMetaObjectAttributeBase* dimension = schedule->FindAnyAttributeObjectByFilter(link.m_dimension);
		if (field != nullptr && dimension != nullptr)
			links.push_back({ field, dimension });
	}
	return links;
}

} // namespace

ibCalcViewSpec ibCalcViewSpecOf(const ibValueMetaObjectCalculationRegister* reg)
{
	ibCalcViewSpec v;
	if (reg == nullptr || !reg->IsUseActionPeriod())
		return v;
	const auto fieldsOf = [](const ibValueMetaObjectAttributeBase* attribute, std::vector<ibString>& out) {
		for (const ibString& field : ibRegFieldsOf(attribute))
			out.push_back(field);
	};

	for (const ibValueMetaObjectDimension* dimension : reg->GetDimensionArrayObject())
		fieldsOf(dimension, v.m_dimensions);
	fieldsOf(reg->GetCalculationType(), v.m_type);
	fieldsOf(reg->GetActionPeriod(), v.m_actionPeriod);
	v.m_start = ibRegFieldOfRole(reg->GetActionPeriodStart()->GetQueryColumn(), ibColumnRole::Date);
	v.m_end = ibRegFieldOfRole(reg->GetActionPeriodEnd()->GetQueryColumn(), ibColumnRole::Date);
	for (const ibColumnSlot& slot : DescribeColumnLayout(*reg->GetActionPeriodStart()->GetQueryColumn()))
		if (slot.m_role == ibColumnRole::Date) {
			v.m_dayType = slot.m_type;
			v.m_typedDays = true;
		}
	for (const ibValueMetaObjectResource* resource : reg->GetResourceArrayObject())
		v.m_resources.push_back(ibRegValueField(resource));

	v.m_period = ibRegValueField(reg->GetRegistrationPeriod());
	const std::shared_ptr<const ibBackendQueryColumn> type = reg->GetCalculationType()->GetQueryColumn();
	v.m_typeId = ibRegFieldOfRole(type, ibColumnRole::ReferenceId);

	// The section is an ordinary query source — what `ChartOfCalculationTypes.<chart>.Displacing` names — so its
	// fields are asked of it: the owner as a query names it (`Ref`), the displacer type as its own attribute.
	const ibValueMetaObjectChartOfCalculationTypes* chart = reg->GetChartOfCalculationTypes();
	const ibValueMetaObjectCalculationTypeRelationTable* displacing = chart != nullptr ? chart->GetDisplacingTable() : nullptr;
	const std::shared_ptr<const ibBackendQueryColumn> owner = displacing != nullptr && displacing->IsAllowed() && displacing->GetCalculationType() != nullptr
		? displacing->GetQueryable()->ResolveColumnByName(ibT("Ref")) : nullptr;
	if (const ibBackendColumnRawDB* rawOwner = owner != nullptr ? owner->AsRawColumn() : nullptr) {
		const std::shared_ptr<const ibBackendQueryColumn> named = displacing->GetCalculationType()->GetQueryColumn();
		for (const ibColumnRole role : { ibColumnRole::ReferenceType, ibColumnRole::ReferenceId }) {
			const ibString held = ibRegFieldOfRole(type, role), names = ibRegFieldOfRole(named, role);
			if (!held.IsEmpty() && !names.IsEmpty())
				v.m_named.emplace_back(held, names);
		}
		// No pair to join the type by, no displacement: joined on nothing, any two overlapping records would
		// displace each other (the recalculation skips a section it cannot pair the same way).
		if (!v.m_named.empty()) {
			v.m_displacing = displacing->GetPhysicalTableName();
			v.m_owner = rawOwner->GetPhysicalName();
			v.m_namedId = ibRegFieldOfRole(named, ibColumnRole::ReferenceId);
		}
	}

	v.m_records = reg->GetPhysicalTableName();
	fieldsOf(reg->GetRegisterRecorder(), v.m_recordKey);
	fieldsOf(reg->GetRegisterLineNumber(), v.m_recordKey);
	if (reg->IsUseBasePeriod()) {
		fieldsOf(reg->GetBasePeriodStart(), v.m_recordFields);
		fieldsOf(reg->GetBasePeriodEnd(), v.m_recordFields);
	}
	v.m_active = ibRegValueField(reg->GetRegisterActive());
	v.m_storno = ibRegValueField(reg->GetStorno());
	v.m_recordFields.push_back(v.m_active);
	v.m_recordFields.push_back(v.m_storno);
	// …and what the schedule is found by: an attribute may be, and the pieces are summed over the schedule by it.
	if (const ibValueMetaObjectRegisterData* schedule = ibCalcScheduleRegister(reg))
		for (const auto& link : ibCalcScheduleLinks(reg, schedule))
			fieldsOf(link.first, v.m_recordFields);
	return v;
}

// ============================================================================
// The fact, as a relation over the records and the Displacing section
// ============================================================================

namespace {

const ibChar* const kFrom  = ibT("ib_from");    // a span of the fact's walk: its first day...
const ibChar* const kTo    = ibT("ib_to");      // ...and the day after its last
const ibChar* const kReach = ibT("ib_reach");   // how far the spans before it reach

ibQueryExprPtr Day(const ibString& q, const ibString& field)
{
	return ibPeriodTrunc(ibCol(q, field), ibTotalsPeriod::Day);
}

// A number in a SELECT list, typed. Bare, a constant binds as a parameter with no type of its own there,
// and Firebird refuses the statement ("Data type unknown").
ibQueryExprPtr Int(int value)
{
	return ibCast(ibConst(ibValue(value)), ibTypeInteger());
}

ibQueryExprPtr DayAfter(ibQueryExprPtr day)  { return ibDateAdd(std::move(day), ibTotalsPeriod::Day, Int(1)); }
ibQueryExprPtr DayBefore(ibQueryExprPtr day) { return ibDateAdd(std::move(day), ibTotalsPeriod::Day, Int(-1)); }

// A computed day, as the register stores its days (ibCalcViewSpec::m_dayType) — what a reading hands out.
ibQueryExprPtr Stored(const ibCalcViewSpec& v, ibQueryExprPtr day)
{
	return v.m_typedDays ? ibCast(std::move(day), v.m_dayType) : day;
}

ibQueryExprPtr And(const ibQueryExprPtr& a, const ibQueryExprPtr& b)
{
	return !a ? b : !b ? a : ibBinOp(ibQueryBinOp::And, a, b);
}

ibQueryExprPtr Eq(const ibQueryExprPtr& a, const ibQueryExprPtr& b) { return ibBinOp(ibQueryBinOp::Eq, a, b); }

// The same fields of two tables, equal field by field.
ibQueryExprPtr SameFields(const ibString& l, const std::vector<ibString>& fields, const ibString& r)
{
	ibQueryExprPtr out;
	for (const ibString& f : fields)
		out = And(out, Eq(ibCol(l, f), ibCol(r, f)));
	return out;
}

ibQueryExprPtr Narrowed(const ibCalcNarrowing& narrowing, const ibString& alias, bool subject)
{
	return narrowing ? narrowing(alias, subject) : nullptr;
}

// A position's fields, in their order.
std::vector<ibString> PositionFields(const ibCalcViewSpec& v)
{
	std::vector<ibString> out = v.m_dimensions;
	out.insert(out.end(), v.m_type.begin(), v.m_type.end());
	out.insert(out.end(), v.m_actionPeriod.begin(), v.m_actionPeriod.end());
	out.push_back(v.m_start);
	out.push_back(v.m_end);
	return out;
}

void Carry(std::vector<ibQueryProjItem>& out, const std::vector<ibString>& fields, const ibString& q)
{
	for (const ibString& f : fields)
		out.push_back(ibQueryProjItem{ ibCol(q, f), f });
}

// Active — an inactive record exists and counts for nothing.
ibQueryExprPtr Counts(const ibCalcViewSpec& v, const ibString& q)
{
	return ibBinOp(ibQueryBinOp::Ne, ibCol(q, v.m_active), Int(0));
}

ibQueryExprPtr WithDays(const ibCalcViewSpec& v, const ibString& q)
{
	return ibBinOp(ibQueryBinOp::Le, Day(q, v.m_start), Day(q, v.m_end));
}

// ---- the records and their displacers ------------------------------------------------------------------

// A record's fields, once each, in order: what a record is (the recorder, the line), its position, its
// registration and the rest it carries, its figures.
std::vector<ibString> RecordFields(const ibCalcViewSpec& v)
{
	std::vector<ibString> all = v.m_recordKey;
	const std::vector<ibString> position = PositionFields(v);
	all.insert(all.end(), position.begin(), position.end());
	all.push_back(v.m_period);
	all.insert(all.end(), v.m_recordFields.begin(), v.m_recordFields.end());
	all.insert(all.end(), v.m_resources.begin(), v.m_resources.end());
	std::vector<ibString> out;
	std::set<ibString> seen;
	for (const ibString& f : all)
		if (!f.IsEmpty() && seen.insert(f).second)
			out.push_back(f);
	return out;
}

// The records a fact is of: every active one with days, stornos included, narrowed as the subject.
ibQueryRelPtr Records(const ibCalcViewSpec& v, const ibCalcNarrowing& narrowing)
{
	std::vector<ibQueryProjItem> proj;
	Carry(proj, RecordFields(v), ibT("b"));
	return ibProject(ibFilter(ibScan(v.m_records, ibT("b")), And(And(Counts(v, ibT("b")), WithDays(v, ibT("b"))),
		Narrowed(narrowing, ibT("b"), /*subject*/ true))), proj);
}

// Every record `x` with every displacer in force over its days: the Displacing rows `r` owned by x's type — a row
// naming its owner left out — and the active records `y` of the types they name, for the same dimension values,
// whose action period meets x's; grouped by the displacer's position, in force while its records outnumber its
// stornos. Found through the records' lookup index (the dimensions and the type) from each x — the types a section
// names are the rare ones, a leave or an absence, so the few records of them are what is read. `x` is the fact's
// subject; `y` never is — narrowed by the dimensions alone.
ibQueryRelPtr Pairs(const ibCalcViewSpec& v, const ibCalcNarrowing& narrowing)
{
	const std::vector<ibString> carried = RecordFields(v);
	const ibQueryExprPtr owned = And(Eq(ibCol(ibT("r"), v.m_owner), ibCol(ibT("x"), v.m_typeId)),
		ibBinOp(ibQueryBinOp::Ne, ibCol(ibT("r"), v.m_namedId), ibCol(ibT("r"), v.m_owner)));
	ibQueryExprPtr on = SameFields(ibT("y"), v.m_dimensions, ibT("x"));
	for (const std::pair<ibString, ibString>& named : v.m_named)
		on = And(on, Eq(ibCol(ibT("y"), named.first), ibCol(ibT("r"), named.second)));
	on = And(on, And(ibBinOp(ibQueryBinOp::Le, Day(ibT("y"), v.m_start), Day(ibT("x"), v.m_end)),
		ibBinOp(ibQueryBinOp::Ge, Day(ibT("y"), v.m_end), Day(ibT("x"), v.m_start))));
	const ibQueryRelPtr joined = ibJoin(ibJoin(ibSubquery(Records(v, narrowing), ibT("x")), ibScan(v.m_displacing, ibT("r")), owned),
		ibScan(v.m_records, ibT("y")), on);

	std::vector<ibString> displacer = v.m_type;
	displacer.insert(displacer.end(), v.m_actionPeriod.begin(), v.m_actionPeriod.end());
	displacer.push_back(v.m_start);
	displacer.push_back(v.m_end);
	std::vector<ibQueryProjItem> proj;
	std::vector<ibQueryExprPtr> group;
	for (const ibString& f : carried) {
		proj.push_back(ibQueryProjItem{ ibCol(ibT("x"), f), f });
		group.push_back(ibCol(ibT("x"), f));
	}
	for (const ibString& f : displacer) {
		proj.push_back(ibQueryProjItem{ ibCol(ibT("y"), f), ibCalcDisplacerTypePrefix + f });
		group.push_back(ibCol(ibT("y"), f));
	}
	// A record counts one and a storno takes one away: the storno nets out the way an accounting reversal does.
	const ibQueryExprPtr counted = ibCase({ { ibBinOp(ibQueryBinOp::Ne, ibCol(ibT("y"), v.m_storno), Int(0)), Int(-1) } }, Int(1));
	return ibSubquery(ibAggregate(ibFilter(joined, And(And(Counts(v, ibT("y")), WithDays(v, ibT("y"))),
		Narrowed(narrowing, ibT("y"), /*subject*/ false))),
		proj, group, ibBinOp(ibQueryBinOp::Gt, ibFunc(ibT("SUM"), { counted }), Int(0))), ibT("x"));
}

// ⭐⭐ IS THERE ANYTHING TO MEET AT ALL — the same meeting `Pairs` joins by, said as a condition about ONE record:
// a Displacing row owned by its type, an active record of the type that row names, the same dimension values, an
// action period that overlaps its own. A record no such record meets loses no day, so its pieces are its action
// period and the walk has nothing to work out for it.
//
// It is what makes the walk affordable on a real month: a payroll registers a salary for every employee and a leave
// for a few, and the types a Displacing section names are the rare ones. Asked for every salary, the walk sorted
// two marks per record plus the pairs — 40 028 records of which some six thousand could lose anything (a July of
// 40 000 employees, 2026-09-17).
//
// ⚠ CONSERVATIVE, and deliberately: the netting of a storno against its record (the `Pairs` HAVING) is not repeated
// here, so a displacer a storno takes back still counts as something to meet. Such a record goes through the walk,
// which works out that it keeps its days — one record read for nothing, never a day lost that was not.
ibQueryExprPtr MeetsDisplacer(const ibCalcViewSpec& v, const ibCalcNarrowing& narrowing, const ibString& alias)
{
	if (v.m_displacing.IsEmpty())
		return nullptr;
	const ibString row = ibT("dx"), other = ibT("dy");   // own aliases: the condition is read inside other queries
	const ibQueryExprPtr owned = And(Eq(ibCol(row, v.m_owner), ibCol(alias, v.m_typeId)),
		ibBinOp(ibQueryBinOp::Ne, ibCol(row, v.m_namedId), ibCol(row, v.m_owner)));
	ibQueryExprPtr on = SameFields(other, v.m_dimensions, alias);
	for (const std::pair<ibString, ibString>& named : v.m_named)
		on = And(on, Eq(ibCol(other, named.first), ibCol(row, named.second)));
	on = And(on, And(ibBinOp(ibQueryBinOp::Le, Day(other, v.m_start), Day(alias, v.m_end)),
		ibBinOp(ibQueryBinOp::Ge, Day(other, v.m_end), Day(alias, v.m_start))));

	const ibQueryRelPtr met = ibFilter(ibJoin(ibScan(v.m_displacing, row), ibScan(v.m_records, other), on),
		And(owned, And(And(Counts(v, other), WithDays(v, other)), Narrowed(narrowing, other, /*subject*/ false))));
	return ibExists(ibProject(met, { ibQueryProjItem{ Int(1), ibT("ib_met") } }));
}

// A displacer's day, as the pairs carry it (under the prefix).
ibQueryExprPtr DisplacerDay(const ibString& field) { return Day(ibT("x"), ibCalcDisplacerTypePrefix + field); }

// The days the displacer takes of `x` — the later of the two starts, the earlier of the two ends.
ibQueryExprPtr TakenFirst(const ibCalcViewSpec& v)
{
	return ibCase({ { ibBinOp(ibQueryBinOp::Gt, DisplacerDay(v.m_start), Day(ibT("x"), v.m_start)), DisplacerDay(v.m_start) } },
		Day(ibT("x"), v.m_start));
}

ibQueryExprPtr TakenLast(const ibCalcViewSpec& v)
{
	return ibCase({ { ibBinOp(ibQueryBinOp::Lt, DisplacerDay(v.m_end), Day(ibT("x"), v.m_end)), DisplacerDay(v.m_end) } },
		Day(ibT("x"), v.m_end));
}

// ---- the fact ------------------------------------------------------------------------------------------

// The pieces, by a walk over spans in order of their starts, one record at a time: the record's own first day
// and the day after its last, as spans of no length, and every span its displacers take. A piece is the gap
// before a span that begins past everything the spans before it reach — the first day's marker has nothing
// before it and opens none, and adjacent spans leave no gap.
ibQueryRelPtr FactView(const ibCalcViewSpec& v, const ibCalcNarrowing& narrowing)
{
	const std::vector<ibString> carried = RecordFields(v);

	// ⚠ A record with no days walks nothing (Records keeps only records with days): its end's marker would stand
	// BEFORE its start's, and the gap between them read as a piece of a record in force on no day.
	std::vector<ibQueryProjItem> opens, closes;
	Carry(opens, carried, ibT("b"));
	opens.push_back(ibQueryProjItem{ Day(ibT("b"), v.m_start), kFrom });
	opens.push_back(ibQueryProjItem{ Day(ibT("b"), v.m_start), kTo });
	Carry(closes, carried, ibT("b"));
	closes.push_back(ibQueryProjItem{ DayAfter(Day(ibT("b"), v.m_end)), kFrom });
	closes.push_back(ibQueryProjItem{ DayAfter(Day(ibT("b"), v.m_end)), kTo });
	std::vector<ibQueryProjItem> taken;
	Carry(taken, carried, ibT("x"));
	taken.push_back(ibQueryProjItem{ TakenFirst(v), kFrom });
	taken.push_back(ibQueryProjItem{ DayAfter(TakenLast(v)), kTo });
	ibQueryRelPtr spans = ibUnionAll(ibProject(ibSubquery(Records(v, narrowing), ibT("b")), opens),
		ibProject(ibSubquery(Records(v, narrowing), ibT("b")), closes));
	if (!v.m_displacing.IsEmpty())
		spans = ibUnionAll(spans, ibProject(Pairs(v, narrowing), taken));

	std::vector<ibQueryExprPtr> record;   // what the walk goes one of at a time
	for (const ibString& f : v.m_recordKey)
		record.push_back(ibCol(ibT("w"), f));
	std::vector<ibQueryProjItem> walked;
	Carry(walked, carried, ibT("w"));
	walked.push_back(ibQueryProjItem{ ibCol(ibT("w"), kFrom), kFrom });
	walked.push_back(ibQueryProjItem{ ibWindowed(ibFunc(ibT("MAX"), { ibCol(ibT("w"), kTo) }),
		{ record, { ibQuerySortKey{ ibCol(ibT("w"), kFrom), ibQuerySortDir::Asc }, ibQuerySortKey{ ibCol(ibT("w"), kTo), ibQuerySortDir::Asc } },
		  ibQueryFrame::RowsBeforeCurrent }), kReach });
	const ibQueryRelPtr walk = ibProject(ibSubquery(spans, ibT("w")), walked);

	std::vector<ibQueryProjItem> pieces;
	for (const ibString& f : carried) {
		if (f == v.m_start)
			pieces.push_back(ibQueryProjItem{ Stored(v, ibCol(ibT("g"), kReach)), f });
		else if (f == v.m_end)
			pieces.push_back(ibQueryProjItem{ Stored(v, DayBefore(ibCol(ibT("g"), kFrom))), f });
		else
			pieces.push_back(ibQueryProjItem{ ibCol(ibT("g"), f), f });
	}
	pieces.push_back(ibQueryProjItem{ ibCol(ibT("g"), v.m_start), ibCalcPositionFirst });
	pieces.push_back(ibQueryProjItem{ ibCol(ibT("g"), v.m_end), ibCalcPositionLast });
	return ibProject(ibFilter(ibSubquery(walk, ibT("g")), ibBinOp(ibQueryBinOp::Gt, ibCol(ibT("g"), kFrom), ibCol(ibT("g"), kReach))),
		pieces);
}

} // namespace

ibQueryRelPtr ibCalcFactRelation(const ibCalcViewSpec& spec, const ibCalcNarrowing& narrowing)
{
	if (spec.m_records.IsEmpty())
		return nullptr;
	return FactView(spec, narrowing);
}

// ============================================================================
// The shape the fact publishes
// ============================================================================

namespace {

// A record, as the register lays one out (Max, 2026-09-14): the registration, the recorder and the line first, the
// position, the base period, Active, Storno, the dimensions. Every reading of the records publishes these first —
// the fact, the schedule data, the base. A period the register keeps none of is no column of its table, and none here.
std::vector<const ibValueMetaObjectAttributeBase*> ibCalcRecordLayout(const ibValueMetaObjectCalculationRegister* reg)
{
	std::vector<const ibValueMetaObjectAttributeBase*> record = { reg->GetRegistrationPeriod(), reg->GetRegisterRecorder(),
		reg->GetRegisterLineNumber(), reg->GetCalculationType() };
	if (reg->IsUseActionPeriod()) {
		record.push_back(reg->GetActionPeriod());
		record.push_back(reg->GetActionPeriodStart());
		record.push_back(reg->GetActionPeriodEnd());
	}
	if (reg->IsUseBasePeriod()) {
		record.push_back(reg->GetBasePeriodStart());
		record.push_back(reg->GetBasePeriodEnd());
	}
	record.push_back(reg->GetRegisterActive());
	record.push_back(reg->GetStorno());
	for (const ibValueMetaObjectDimension* dimension : reg->GetDimensionArrayObject())
		record.push_back(dimension);
	return record;
}

// A record's own columns: the record as the register lays it out (ibCalcRecordLayout), its resources, its attributes —
// what the schedule data and the base publish of it.
std::vector<const ibValueMetaObjectAttributeBase*> ibCalcRecordAttributes(const ibValueMetaObjectCalculationRegister* reg)
{
	std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordLayout(reg);
	for (const ibValueMetaObjectResource* resource : reg->GetResourceArrayObject())
		record.push_back(resource);
	for (const ibValueMetaObjectAttributeBase* attribute : reg->GetAttributeArrayObject())
		record.push_back(attribute);
	return record;
}

} // namespace

// ⭐ A RECORD'S OWN COLUMNS ARE THE REGISTER'S ATTRIBUTES, published as themselves (ibRegAttributeColumn): the same
// names, types and ids as on the register, laid out as the register lays a record out (ibCalcRecordLayout), then
// the resources — so the fact is interchangeable with the register as a source. What it adds is numbered as a
// derived column.
std::shared_ptr<const ibBackendQueryable> ibValueMetaObjectCalculationRegister::GetFactSurface() const
{
	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordLayout(this);
	const std::vector<ibValueMetaObjectResource*> resources = GetResourceArrayObject();

	// Keyed by what it was built from — asked before the attributes were read, a surface would otherwise stay
	// empty for the session (ibRegSurfaceCache).
	ibString shape;
	for (const ibValueMetaObjectAttributeBase* attribute : record)
		ibRegSignAttribute(shape, attribute);
	for (const ibValueMetaObjectResource* resource : resources)
		ibRegSignAttribute(shape, resource);

	return m_surfaces.Obtain(ibCalcFactName, shape, GetPhysicalTableName() + ibT("_") + ibCalcFactName, GetMetaData(),
		[&](std::vector<ibTempColumn>& columns)
	{
		for (const ibValueMetaObjectAttributeBase* attribute : record)
			columns.push_back(ibRegAttributeColumn(attribute));
		for (const ibValueMetaObjectResource* resource : resources)
			columns.push_back(ibRegAttributeColumn(resource));
		// The two positions are positions OF the action period's start — numbered over it (ibRegDerivedColumnId).
		const ibTypeDescription& day = GetActionPeriodStart()->GetTypeDesc();
		const ibQueryId dayId = GetActionPeriodStart()->GetColumnId();
		columns.push_back(ibTempColumn(ibCalcFactColumn::PositionStart, ibCalcPositionFirst, day, ibRegDerivedColumnId(dayId, 1),
			GetMetaData(), _("Position start"), ibBackendQueryColumn::Kind::Computed).StandsFor(GetActionPeriodStart()->GetQueryColumn()));
		columns.push_back(ibTempColumn(ibCalcFactColumn::PositionEnd, ibCalcPositionLast, day, ibRegDerivedColumnId(dayId, 2),
			GetMetaData(), _("Position end"), ibBackendQueryColumn::Kind::Computed).StandsFor(GetActionPeriodStart()->GetQueryColumn()));
	});
}

// ============================================================================
// The companion
// ============================================================================

// A piece of a record: the record, and where the piece begins.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcFactQueryable::GetPrimaryKeyColumns() const
{
	const std::vector<ibString> names = { m_reg->GetRegisterRecorder()->GetName(), m_reg->GetRegisterLineNumber()->GetName(),
		m_reg->GetActionPeriodStart()->GetName() };
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	const std::shared_ptr<const ibBackendQueryable> surface = NavigationSource();
	for (const ibString& name : names)
		if (std::shared_ptr<const ibBackendQueryColumn> column = surface != nullptr ? surface->ResolveColumnByName(name) : nullptr)
			out.push_back(column);
	return out;
}

namespace {

// ⭐⭐ WHAT A READING OF THE RECORDS NARROWS ITS TABLES BY — the fact, the schedule data and the base alike, from the
// same arguments (ibCalcViewArg) and the WHERE around the reading (`extra`). The reading's conditions on the subject's own
// fields — whichever way they were written — become the narrowing of the tables the relation reads: a dimension
// narrows every one of them by equality, the rest of the subject the subject alone (calculationRegister.h says
// why), a date by a range as well. A narrowing only ever keeps MORE than the condition: each reading applies the
// whole condition itself afterwards. `pieces` says whether the reading's two action days are a piece's (the fact)
// or the record's own (the schedule data).
ibCalcNarrowing ibCalcNarrowingOf(const ibValueMetaObjectCalculationRegister* reg, bool pieces,
	const std::vector<ibQueryCondition>& extra, const ibQueryPredicatePtr& condition,
	const ibValue& moment, const ibValue& actionFrom, const ibValue& actionTo)
{
	// A condition reaches here on the SURFACE's column, which carries the attribute's own id. What it may narrow,
	// and how:
	//   Everywhere — a dimension: every table, by equality;
	//   Subject    — the rest of the record's own: the records alone, by equality — and a DATE of its own by a
	//                range too, as written (the month; the registration);
	//   PieceStart / PieceEnd — the fact's two days, a PIECE's bounds and not the record's: a range on them
	//                narrows the record by what it implies, a piece lying inside its record — a piece beginning
	//                by X is of a record beginning by X, a piece ending from X of a record ending from X, a piece
	//                beginning from X of a record ending from X, a piece ending by X of a record beginning by X.
	//                Where the two days are the record's own (`pieces` false), they are the subject's, as its month is.
	enum class Reach { Everywhere, Subject, PieceStart, PieceEnd };
	struct Narrows { const ibValueMetaObjectAttributeBase* m_attribute; Reach m_reach; bool m_dated; };
	std::map<ibQueryId, Narrows> narrows;
	for (const ibValueMetaObjectDimension* dimension : reg->GetDimensionArrayObject())
		narrows[dimension->GetColumnId()] = { dimension, Reach::Everywhere, false };
	narrows[reg->GetCalculationType()->GetColumnId()] = { reg->GetCalculationType(), Reach::Subject, false };
	narrows[reg->GetActionPeriod()->GetColumnId()] = { reg->GetActionPeriod(), Reach::Subject, true };
	narrows[reg->GetActionPeriodStart()->GetColumnId()] = { reg->GetActionPeriodStart(), pieces ? Reach::PieceStart : Reach::Subject, true };
	narrows[reg->GetActionPeriodEnd()->GetColumnId()] = { reg->GetActionPeriodEnd(), pieces ? Reach::PieceEnd : Reach::Subject, true };
	// …and what makes a row a record's: a payroll asks for its own records' days by the recorder.
	narrows[reg->GetRegisterRecorder()->GetColumnId()] = { reg->GetRegisterRecorder(), Reach::Subject, false };
	narrows[reg->GetRegisterLineNumber()->GetColumnId()] = { reg->GetRegisterLineNumber(), Reach::Subject, false };
	narrows[reg->GetRegistrationPeriod()->GetColumnId()] = { reg->GetRegistrationPeriod(), Reach::Subject, true };

	struct Term { std::shared_ptr<const ibBackendQueryColumn> m_col; ibValue m_value; ibQueryBinOp m_op; bool m_everywhere; };
	std::vector<Term> terms;
	const auto binOp = [](ibQueryFilterOp op, ibQueryBinOp& as) {
		switch (op) {
		case ibQueryFilterOp::Equal:        as = ibQueryBinOp::Eq; return true;
		case ibQueryFilterOp::Less:         as = ibQueryBinOp::Lt; return true;
		case ibQueryFilterOp::LessEqual:    as = ibQueryBinOp::Le; return true;
		case ibQueryFilterOp::Greater:      as = ibQueryBinOp::Gt; return true;
		case ibQueryFilterOp::GreaterEqual: as = ibQueryBinOp::Ge; return true;
		default:                            return false;
		}
	};
	const std::shared_ptr<const ibBackendQueryColumn> recordStart = reg->GetActionPeriodStart()->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> recordEnd = reg->GetActionPeriodEnd()->GetQueryColumn();

	// FOR WHICH DAYS OF ACTION (ibCalcViewArg): the subject's own action period meets them — it ends on
	// BeginOfActionPeriod or later and begins on EndOfActionPeriod or earlier.
	const auto dated = [](const ibValue& v) { return v.GetType() == TYPE_DATE; };
	if (dated(actionFrom))
		terms.push_back({ recordEnd, actionFrom, ibQueryBinOp::Ge, false });
	if (dated(actionTo))
		terms.push_back({ recordStart, actionTo, ibQueryBinOp::Le, false });

	// What narrows the tables: the conditions of the WHERE around the reading (`extra`), and the plain AND of the
	// one written into its parentheses — the whole of which the reading applies itself afterwards.
	std::vector<ibQueryCondition> narrowedBy = extra;
	std::function<void(const ibQueryPredicatePtr&)> conjuncts = [&](const ibQueryPredicatePtr& node) {
		if (!node)
			return;
		if (node->m_kind == ibQueryPredicateKind::And)
			for (const ibQueryPredicatePtr& child : node->m_children)
				conjuncts(child);
		else if (node->m_kind == ibQueryPredicateKind::Leaf)
			narrowedBy.push_back(node->m_leaf);
	};
	conjuncts(condition);

	for (const ibQueryCondition& c : narrowedBy) {
		ibQueryBinOp op;
		if (c.m_col == nullptr || !c.m_path.empty() || c.m_expr || c.m_semiJoin || !binOp(c.m_op, op))
			continue;
		const auto found = narrows.find(c.m_col->GetColumnId());
		if (found == narrows.end())
			continue;
		const Narrows& n = found->second;
		if (op != ibQueryBinOp::Eq && !n.m_dated)
			continue;   // a range on a reference or a number says nothing an index could ride
		const bool byStart = op == ibQueryBinOp::Lt || op == ibQueryBinOp::Le;   // "by X"; else "from X"
		switch (n.m_reach) {
		case Reach::Everywhere:
		case Reach::Subject:
			terms.push_back({ n.m_attribute->GetQueryColumn(), c.m_value, op, n.m_reach == Reach::Everywhere });
			break;
		case Reach::PieceStart:
		case Reach::PieceEnd:
			if (op == ibQueryBinOp::Eq) {   // the piece holds X: the record begins by X and ends from X
				terms.push_back({ recordStart, c.m_value, ibQueryBinOp::Le, false });
				terms.push_back({ recordEnd, c.m_value, ibQueryBinOp::Ge, false });
			}
			else
				terms.push_back({ byStart ? recordStart : recordEnd, c.m_value, op, false });
			break;
		}
	}
	// ⭐ THE PERIOD IS A BOUNDARY OF EVERY TABLE READ: what was registered before the next period — the subject and
	// its displacers alike, the registration period under the register's field name.
	ibQueryExprPtr before;
	if (dated(moment))
		before = ibConst(ibValue(moment.GetDate().BeginOfNextPeriod(reg->GetPeriodicityUnit())));

	if (terms.empty() && !before)
		return nullptr;
	const ibMetaData* metaData = reg->GetMetaData();
	// The registration period's field — the register's own, kept whether or not its records keep action periods (a
	// base is read for those that do not).
	const ibString period = ibRegValueField(reg->GetRegistrationPeriod());
	return [terms, before, period, metaData](const ibString& alias, bool subject) {
		ibQueryExprPtr all;
		if (before)
			all = ibBinOp(ibQueryBinOp::Lt, ibCol(alias, period), before);
		for (const Term& one : terms)
			if (one.m_everywhere || subject)
				if (const ibQueryExprPtr term = ibRegCompositeIR(one.m_col, metaData, one.m_value, one.m_op, alias))
					all = all ? ibBinOp(ibQueryBinOp::And, all, term) : term;
		return all;
	};
}

} // namespace

// ⭐⭐ THE ROWS, FROM THE DATABASE, NARROWED INSIDE (ibCalcNarrowingOf). A payroll asking for one employee, for one
// type in one month, or for what is in force between two days has the database walk those and no others; the
// provider applies every condition over the rows afterwards.
ibQueryRamTable ibCalcFactQueryable::ComputeRows(const std::vector<ibQueryCondition>& extra) const
{
	ibQueryRamTable out;
	const std::shared_ptr<const ibBackendQueryable> surface = NavigationSource();
	if (surface == nullptr)
		return out;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns = surface->GetQueryColumns();
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
		out.AddColumn(column->GetColumnId(), column->GetName(), column->GetTypeDesc());
	if (!m_reg->IsUseActionPeriod())
		return out;

	const ibCalcViewSpec spec = ibCalcViewSpecOf(m_reg);
	const ibMetaData* metaData = m_reg->GetMetaData();
	const ibCalcNarrowing narrowing = ibCalcNarrowingOf(m_reg, /*pieces*/ true, extra, m_condition, m_moment, m_actionFrom, m_actionTo);
	const ibQueryRelPtr relation = ibCalcFactRelation(spec, narrowing);
	if (!relation)
		return out;

	// Every field the published columns read, once each.
	std::vector<ibQueryProjItem> proj;
	std::set<ibString> projected;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
		for (const ibString& field : ColumnFieldNames(*column))
			if (projected.insert(field).second)
				proj.push_back(ibQueryProjItem{ ibCol(ibT("v"), field), field });

	ibDatabaseQueryBuilder q;
	q.From(ibSubquery(relation, ibT("v")));
	q.Project(proj);
	// ⭐ THE CONDITION OF THE PARENTHESES, WHOLE, OVER THE PIECES. The narrowing above rides what an index can —
	// the plain AND, by what it implies of a record; this is what the author wrote, on the columns the table
	// shows (a piece's own days among them), NOT and OR and a walk included. It cannot be left to the WHERE
	// around the table: nothing puts it there any more.
	if (m_condition)
		if (const ibQueryExprPtr exact = ibDbTableProvider::BuildPredicateIR(surface,
				ibRegConditionOn(surface, m_condition, [](const std::shared_ptr<const ibBackendQueryColumn>&) { return true; }), ibT("v")))
			q.Where(exact);
	// One buffer for every row, laid down whole (AppendRow, #646).
	std::vector<ibQueryId> ids;
	ids.reserve(columns.size());
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
		ids.push_back(column->GetColumnId());
	std::vector<ibValue> cells;
	ibQueryResult rs = q.Execute();
	while (rs.Next()) {
		cells.clear();
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
			column->ReadValue(column->GetPhysicalName(), metaData, cells.emplace_back(), rs);
		out.AppendRow(ids, cells);
	}
	return out;
}

// ============================================================================
// The source
// ============================================================================

ibString ibCalcFactSourceDescriptor::GetNamespace() const
{
	return ibValue::GetNameObjectFromId(m_meta->GetClassType());
}

ibString ibCalcFactSourceDescriptor::GetName() const
{
	return m_meta->GetName() + ibT(".") + ibCalcFactName;
}

std::shared_ptr<const ibBackendQueryable> ibCalcFactSourceDescriptor::GetOwnerQueryable() const
{
	return m_meta->GetQueryable();
}

// What a query's condition is resolved against: the surface the reading publishes — `ActionPeriodStart` there is a
// PIECE's first day, and the condition means what the table shows.
std::shared_ptr<const ibBackendQueryable> ibCalcFactSourceDescriptor::GetConditionScope() const
{
	return m_meta != nullptr ? m_meta->GetFactSurface() : nullptr;
}

// This call's own reading — its period and its condition are what it is; the asker holds it (queryableFactory.h).
std::shared_ptr<const ibBackendQueryable> ibCalcFactSourceDescriptor::CreateQueryable(ibValue** paParams, long lSizeArray,
	const std::vector<ibQueryPredicatePtr>& conditions, const ibQueryReadColumns& /*read*/)
{
	if (!m_meta->IsUseActionPeriod())
		return nullptr;
	return std::make_shared<ibCalcFactQueryable>(m_meta,
		ibRegArg(paParams, lSizeArray, ibCalcViewArg::Period),
		ibRegArg(paParams, lSizeArray, ibCalcViewArg::BeginOfActionPeriod), ibRegArg(paParams, lSizeArray, ibCalcViewArg::EndOfActionPeriod),
		ibRegConsumedCondition(conditions, ibCalcViewArg::Condition));
}

// FOUR ARGUMENTS, ALL OPTIONAL — AS OF WHICH MOMENT OF REGISTRATION (Period), FOR WHICH DAYS OF ACTION, THEN THE CONDITION
// (ibCalcViewArg): `ActualActionPeriod(, &MonthStart, &MonthEnd, Employee = &Employee)`. Each time is typed by the
// register's own attribute of that period. The condition is CONSUMED: the reading narrows every table it reads by
// what the condition says of the records, and applies the whole of it over the pieces (ComputeRows).
void ibCalcFactSourceDescriptor::DescribeParameters(std::vector<ibQuerySourceParameter>& out) const
{
	const auto time = [&out](const ibChar* name, const ibValueMetaObjectAttributeBase* typedBy, const ibString& description) {
		ibQuerySourceParameter parameter;
		parameter.m_name = name;
		parameter.m_description = description;
		if (typedBy != nullptr)
			parameter.m_type = typedBy->GetTypeDesc();
		out.push_back(parameter);
	};
	time(ibT("Period"), m_meta != nullptr ? m_meta->GetRegistrationPeriod() : nullptr,
		_("AS OF WHICH REGISTRATION PERIOD - a moment: the records registered up to the end of the period it falls in, "
		  "in the register's periodicity, so a month reads as it stood when it closed and a correction registered later "
		  "is not in it. Left out, every period is read."));
	time(ibT("BeginOfActionPeriod"), m_meta != nullptr ? m_meta->GetActionPeriodStart() : nullptr,
		_("FOR WHICH DAYS OF ACTION, from - what is in force on this day or later. Left out, from the first."));
	time(ibT("EndOfActionPeriod"), m_meta != nullptr ? m_meta->GetActionPeriodEnd() : nullptr,
		_("FOR WHICH DAYS OF ACTION, to - what is in force on this day or earlier. Left out, to the last."));
	ibAppendRegisterConditionParameter(out);
}

// WHAT THE SURFACE PUBLISHES IS WHAT IS SHOWN — the accumulation register's rule (ibRegisterViewColumns). A record's
// column says what it is itself (ibRegAttributeColumn: the caption, the stored type, the attribute it stands for), so
// no attribute is swapped in by id: the swap only took away what the surface knows — a section's own name with it.
static std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcSurfaceColumns(const std::shared_ptr<const ibBackendQueryable>& surface)
{
	return surface != nullptr ? surface->GetQueryColumns() : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcFactSourceDescriptor::GetQueryColumns(const std::vector<ibValue>& /*args*/) const
{
	return ibCalcSurfaceColumns(m_meta->GetFactSurface());
}

// What the reading can narrow inside (ComputeRows): the dimensions — every table — and a record's type, month and
// recorder — the records it produces. Any other condition is correct in the WHERE, applied over the rows once computed.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcFactSourceDescriptor::GetConditionColumns(const ibString& /*slot*/) const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	for (const ibValueMetaObjectDimension* dimension : m_meta->GetDimensionArrayObject())
		out.push_back(dimension->GetQueryColumn());
	for (const ibValueMetaObjectAttributeBase* part : { static_cast<const ibValueMetaObjectAttributeBase*>(m_meta->GetCalculationType()),
			static_cast<const ibValueMetaObjectAttributeBase*>(m_meta->GetActionPeriod()),
			static_cast<const ibValueMetaObjectAttributeBase*>(m_meta->GetRegisterRecorder()) })
		if (part != nullptr)
			out.push_back(part->GetQueryColumn());
	return out;
}

// ============================================================================
// The base — GetBase
// ============================================================================

namespace {

// Each item of a comma-separated list, trimmed; empty items dropped. The engine's string, as the argument holds it: a
// copy of it is a count, and nothing is made a wxString on the way (a name meeting a metadata name asks IsSameAs).
std::vector<ibString> ibCalcBaseItemsOf(const ibString& list)
{
	std::vector<ibString> out;
	for (size_t from = 0;;) {
		const size_t comma = list.find(ibT(','), from);
		const ibString item = list.Mid(from, comma == ibString::npos ? ibString::npos : comma - from).TrimAll();
		if (!item.IsEmpty())
			out.push_back(item);
		if (comma == ibString::npos)
			return out;
		from = comma + 1;
	}
}

// "Register.Field": the register named — one this register takes a base from — and the field's name after the dot.
const ibValueMetaObjectCalculationRegister* ibCalcBaseRegisterOf(const ibValueMetaObjectCalculationRegister* reg,
	const ibString& path, ibString& field)
{
	const int dot = path.Find(ibT('.'));
	if (dot == ibNOT_FOUND)
		ibBackendRuntimeException::Error(_("GetBase: '%s' is not written as 'Register.Field'"), path);
	const ibString name = path.Left(dot);
	field = path.Mid(dot + 1);
	for (const ibValueMetaObjectCalculationRegister* related : reg->GetRelatedRegisters())
		if (name.IsSameAs(related->GetName(), false))
			return related;
	ibBackendRuntimeException::Error(_("GetBase: '%s' is not a register '%s' takes a base from"), name, reg->GetName());
	return nullptr;
}

template <typename T, typename List>
T* ibCalcNamed(const List& list, const ibString& name)
{
	for (T* one : list)
		if (one != nullptr && name.IsSameAs(one->GetName(), false))
			return one;
	return nullptr;
}

} // namespace

ibCalcBaseAsked ibCalcBaseAskedOf(const ibValueMetaObjectCalculationRegister* reg, const ibValue& resources,
	const ibValue& dimensions, const ibValue& sections)
{
	ibCalcBaseAsked asked;

	ibValueArray* figures = nullptr;
	if (!resources.ConvertToValue(figures) || figures == nullptr)
		ibBackendRuntimeException::Error(_("GetBase: the resources are an array of strings 'Register.Resource'"));
	for (unsigned int i = 0; i < figures->Count(); ++i) {
		ibValue item;
		figures->GetAt(ibValue(static_cast<int>(i)), item);
		ibCalcBaseAsked::ibFigure figure;
		for (const ibString& path : ibCalcBaseItemsOf(item.GetString())) {
			ibString name;
			const ibValueMetaObjectCalculationRegister* base = ibCalcBaseRegisterOf(reg, path, name);
			const ibValueMetaObjectResource* resource = ibCalcNamed<ibValueMetaObjectResource>(base->GetResourceArrayObject(), name);
			if (resource == nullptr)
				ibBackendRuntimeException::Error(_("GetBase: register '%s' has no resource '%s'"), base->GetName(), name);
			if (figure.m_name.IsEmpty())
				figure.m_name = resource->GetName();
			figure.m_resources.push_back({ base, resource });
		}
		if (!figure.m_resources.empty())
			asked.m_figures.push_back(std::move(figure));
	}

	ibValueStructure* pairs = nullptr;
	if (!dimensions.ConvertToValue(pairs) || pairs == nullptr)
		ibBackendRuntimeException::Error(_("GetBase: the dimensions are a structure of this register's dimensions"));
	for (long key = 0; key < pairs->GetNProps(); ++key) {
		ibCalcBaseAsked::ibPairing pairing;
		const ibString& own = pairs->GetPropName(key);
		pairing.m_own = ibCalcNamed<ibValueMetaObjectDimension>(reg->GetDimensionArrayObject(), own);
		if (pairing.m_own == nullptr)
			ibBackendRuntimeException::Error(_("GetBase: '%s' is not a dimension of '%s'"), own, reg->GetName());
		ibValue value;
		pairs->GetPropVal(key, value);
		for (const ibString& path : ibCalcBaseItemsOf(value.GetString())) {
			ibString name;
			const ibValueMetaObjectCalculationRegister* base = ibCalcBaseRegisterOf(reg, path, name);
			const ibValueMetaObjectDimension* dimension = ibCalcNamed<ibValueMetaObjectDimension>(base->GetDimensionArrayObject(), name);
			if (dimension == nullptr)
				ibBackendRuntimeException::Error(_("GetBase: register '%s' has no dimension '%s'"), base->GetName(), name);
			pairing.m_base.push_back({ base, dimension });
		}
		asked.m_dimensions.push_back(std::move(pairing));
	}

	ibValueArray* breakdown = nullptr;
	if (sections.ConvertToValue(breakdown) && breakdown != nullptr) {
		for (unsigned int i = 0; i < breakdown->Count(); ++i) {
			ibValue item;
			breakdown->GetAt(ibValue(static_cast<int>(i)), item);
			ibString name;
			const ibValueMetaObjectCalculationRegister* base = ibCalcBaseRegisterOf(reg, item.GetString().TrimAll(), name);
			const ibValueMetaObjectAttributeBase* field = ibCalcNamed<ibValueMetaObjectAttributeBase>(base->GetGenericAttributeArrayObject(), name);
			if (field == nullptr)
				ibBackendRuntimeException::Error(_("GetBase: register '%s' has no field '%s'"), base->GetName(), name);
			asked.m_sections.push_back({ base, field });
		}
	}
	return asked;
}

// ⭐ ONE RULE FOR WHAT A RECORD ASKS WITH, whoever holds it — the line in a set, a record read for the manager or the
// Base table. A register keeping no base period has no such columns, and its records ask over the period they are
// registered in (ibCalcReadBase).
ibCalcBaseRecord ibCalcBaseRecordOf(const ibValueMetaObjectCalculationRegister* reg, const ibCalcBaseAsked& asked,
	const std::function<ibValue(const ibValueMetaObjectAttributeBase*)>& valueOf)
{
	ibCalcBaseRecord record;
	record.m_line = valueOf(reg->GetRegisterLineNumber());
	record.m_type = valueOf(reg->GetCalculationType());
	if (reg->IsUseBasePeriod()) {
		record.m_from = valueOf(reg->GetBasePeriodStart()).GetDate();
		record.m_to = valueOf(reg->GetBasePeriodEnd()).GetDate();
	}
	record.m_registration = valueOf(reg->GetRegistrationPeriod()).GetDate();
	for (const ibCalcBaseAsked::ibPairing& pairing : asked.m_dimensions)
		record.m_dimensions.push_back(valueOf(pairing.m_own));
	return record;
}

namespace {

// A condition on a record's own columns, as the WHERE of a read of the records under `alias` — NOT and OR and a walk
// included. A column that is none of the record's (a sum, a section) is refused.
ibQueryExprPtr ibCalcConditionOn(const ibValueMetaObjectRegisterData* reg, const ibQueryPredicatePtr& condition, const ibString& alias)
{
	return ibDbTableProvider::BuildPredicateIR(reg->GetQueryable(),
		ibRegConditionOn(reg->GetQueryable(), condition,
			[reg](const std::shared_ptr<const ibBackendQueryColumn>& column) { return reg->FindAnyAttributeObjectByFilter(column->GetColumnId()) != nullptr; }),
		alias);
}

// ⭐ A READ IS NARROWED BY THE VALUES IT IS ASKED ABOUT. A column every row of the question holds one value of is an
// equality. …AND THE ONE THEY HOLD THE MOST VALUES OF CUTS THE READ INTO PORTIONS, a statement each, that name the
// values they read: the register's index by its dimensions answers them. A department's base read the whole
// company's records — 700 000 for the 800 people asking (measured 2026-12-23). Past kNamedValues the people
// asking are most of the table, and one reading of it whole is less than so many.
struct ibCalcPortions {
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>> m_fixed;
	std::vector<ibQueryPredicatePtr> m_portions;   // never empty; null — the table whole
};
ibCalcPortions ibCalcPortionsOf(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& columns, size_t rows,
	const std::function<const ibValue&(size_t row, size_t column)>& valueOf)
{
	static constexpr size_t kPortion = 500, kNamedValues = 10000;
	ibCalcPortions out;
	std::vector<ibValue> spread;   // the values of the column that has the most, each once
	std::shared_ptr<const ibBackendQueryColumn> spreadColumn;
	for (size_t c = 0; c < columns.size(); ++c) {
		std::unordered_set<ibValue, ibValueHash, ibValueEqual> met;
		std::vector<ibValue> values;
		for (size_t row = 0; row < rows; ++row)
			if (met.insert(valueOf(row, c)).second)
				values.push_back(valueOf(row, c));
		if (values.size() == 1)
			out.m_fixed.push_back({ columns[c], values.front() });
		else if (values.size() > spread.size()) {
			spread = std::move(values);
			spreadColumn = columns[c];
		}
	}
	for (size_t at = 0; at < spread.size() && spread.size() <= kNamedValues; at += kPortion) {
		ibQueryCondition values;
		values.m_col = spreadColumn;
		values.m_op = ibQueryFilterOp::In;
		values.m_values.assign(spread.begin() + at, spread.begin() + (std::min)(at + kPortion, spread.size()));
		out.m_portions.push_back(ibQueryPredicate::Leaf(values));
	}
	if (out.m_portions.empty())
		out.m_portions.push_back(nullptr);
	return out;
}

// What the schedule's value comes to by day, a series a key — a key being the values of the record's linked fields, in
// the order of ibCalcScheduleLinks. Read for the keys asked about and over the days [from, to] they span.
using ibCalcScheduleOfKeys = std::unordered_map<std::vector<ibValue>, ibScheduleSeries, ibValueSeqHash, ibValueSeqEqual>;
ibCalcScheduleOfKeys ibCalcReadSchedule(const ibValueMetaObjectCalculationRegister* reg, const std::vector<std::vector<ibValue>>& keys,
	const ibDateTime& from, const ibDateTime& to)
{
	ibCalcScheduleOfKeys series;
	const ibValueMetaObjectRegisterData* schedule = ibCalcScheduleRegister(reg);
	const ibValueMetaObjectAttributeBase* date = schedule != nullptr ? schedule->FindAnyAttributeObjectByFilter(reg->GetScheduleDesc().GetDate()) : nullptr;
	const ibValueMetaObjectAttributeBase* value = schedule != nullptr ? schedule->FindAnyAttributeObjectByFilter(reg->GetScheduleDesc().GetValue()) : nullptr;
	if (keys.empty() || date == nullptr || value == nullptr)
		return series;

	const ibString s = ibT("s");
	const auto links = ibCalcScheduleLinks(reg, schedule);
	const ibString day = ibRegFieldOfRole(date->GetQueryColumn(), ibColumnRole::Date), figure = ibRegValueField(value);
	std::vector<ibQueryProjItem> proj{ ibQueryProjItem{ ibCol(s, day), day }, ibQueryProjItem{ ibCol(s, figure), figure } };
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns;
	for (const auto& link : links) {
		columns.push_back(link.second->GetQueryColumn());
		for (const ibString& field : ibRegFieldsOf(link.second))
			proj.push_back(ibQueryProjItem{ ibCol(s, field), field });
	}

	const ibCalcPortions portions = ibCalcPortionsOf(columns, keys.size(), [&keys](size_t row, size_t column) -> const ibValue& { return keys[row][column]; });
	for (const ibQueryPredicatePtr& portion : portions.m_portions) {
		ibDatabaseQueryBuilder q;
		q.From(ibScan(schedule->GetPhysicalTableName(), s));
		q.Project(proj);
		for (const auto& one : portions.m_fixed)
			q.Where(ibRegCompositeIR(one.first, reg->GetMetaData(), one.second, ibQueryBinOp::Eq, s));
		if (portion)
			q.Where(ibCalcConditionOn(schedule, portion, s));
		// the date's type tag beside its value: without it the range bounds nothing in the index (ScheduleData, below)
		q.Where(ibRegCompositeIR(date->GetQueryColumn(), reg->GetMetaData(), ibValue(from), ibQueryBinOp::Ge, s));
		q.Where(ibBinOp(ibQueryBinOp::Lt, ibCol(s, day), ibConst(ibValue(to.AddDays(1)))));
		q.OrderBy(day);   // a series takes its days in ascending order
		ibQueryResult rs = q.Execute();
		while (rs.Next()) {
			std::vector<ibValue> key(links.size());
			for (size_t l = 0; l < links.size(); ++l)
				ibDbTableProvider::GetValueAttribute(links[l].second, key[l], rs);
			series.try_emplace(key, 1).first->second.Add(rs.GetResultDate(day).GetDays(), 0, rs.GetResultNumber(figure));
		}
	}
	return series;
}

// ⭐ EACH SIDE READ ONCE, MATCHED HERE. The records asking come in hand (a record's GetBase: the one being written;
// the manager's: the recorder's, read by it); the base registers' records are read once for the span of their base
// periods — narrowed by the types they take their base from and by every paired dimension they agree on, so one
// record reads one employee, in portions by the one they differ in most — and meet the records here, by (type,
// paired values). A join into the fact has no index to ride (the records by the recorder
// were looked up per piece: 97 s where two reads took 20, 2026-09-14). The division stays here, in exact decimals: a
// NUMERIC divided in SQL keeps the scale of its operands and cuts at the cent on every piece.
//
// Said a row at a time — the record's place among `records`, its section values, a sum a figure each: one row a
// record, or a record and a section, in the records' order. GetBase lays the rows out as a value table (below), the
// Base table as its own rows (ibCalcBaseQueryable::ComputeRows).
//
// `allowed` — the condition a base record is summed under, on the base register's columns; null — every one.
void ibCalcReadBase(const ibValueMetaObjectCalculationRegister* reg, const ibCalcBaseAsked& asked,
	const std::vector<ibCalcBaseRecord>& records, const ibQueryPredicatePtr& allowed,
	const std::function<void(size_t record, const std::vector<ibValue>& sections, const std::vector<ibNumber>& figures)>& row)
{
	// What each record gathers: its breakdowns (the section values, in the order first met) and a sum a figure each.
	struct ibGathered {
		std::unordered_map<std::vector<ibValue>, size_t, ibValueSeqHash, ibValueSeqEqual> m_at;
		std::vector<std::pair<std::vector<ibValue>, std::vector<ibNumber>>> m_rows;
		std::vector<ibNumber>& Row(const std::vector<ibValue>& sections, size_t figures) {
			const auto [found, inserted] = m_at.try_emplace(sections, m_rows.size());
			if (!inserted)
				return m_rows[found->second].second;
			return m_rows.emplace_back(sections, std::vector<ibNumber>(figures, ibNumber(0))).second;
		}
	};
	std::vector<ibGathered> gathered(records.size());

	const ibValueMetaObjectChartOfCalculationTypes* chart = reg->GetChartOfCalculationTypes();
	const ibValueMetaObjectCalculationTypeRelationTable* feeds = chart != nullptr ? chart->GetBaseTable() : nullptr;
	const ibBaseDependence dependence = chart != nullptr ? chart->GetBaseDependence() : ibBaseDependence::eBaseNone;
	if (dependence == ibBaseDependence::eBaseNone)
		ibBackendException::Error(_("Register '%s': its chart of calculation types takes no base - set the chart's 'Base dependence'"),
			reg->GetSynonym());

	// The records' base periods as days, and the span of them all. An empty base period (the year-1 date the
	// storage keeps for "none") is no span: that record takes no base. ⭐ A REGISTER KEEPING NO BASE PERIOD takes the
	// base over the period a record is registered in, at the register's periodicity (Max, 2026-09-14) — the month of
	// a monthly register, the same time the recalculation meets records by when neither keeps a period.
	const bool ownBasePeriod = reg->IsUseBasePeriod();
	const ibTotalsPeriod unit = reg->GetPeriodicityUnit();
	std::vector<std::pair<long long, long long>> spans(records.size(), { 0, -1 });
	ibDateTime windowFrom, windowTo;   // the empty date is "no window yet"
	for (size_t i = 0; i < records.size(); ++i) {
		ibDateTime from = records[i].m_from, to = records[i].m_to;
		if (!ownBasePeriod && !records[i].m_registration.IsEmpty()) {
			from = records[i].m_registration.BeginOfPeriod(unit);
			to = from.BeginOfNextPeriod(unit).AddDays(-1);
		}
		if (from < ibDateTime(2, 1, 1) || to < from)   // a date in year 1 is not set
			continue;
		// A calendar day as a number: the date's day count, whatever any clock did in between.
		spans[i] = { from.GetDays(), to.GetDays() };
		if (windowFrom.IsEmpty() || from < windowFrom) windowFrom = from;
		if (windowTo.IsEmpty() || to > windowTo) windowTo = to;
	}

	if (feeds != nullptr && feeds->IsAllowed() && feeds->GetCalculationType() != nullptr && !windowFrom.IsEmpty()) {
		// ---- which types a type takes its base from: the Base rows it owns ----------------------------------------
		std::unordered_map<std::vector<ibValue>, std::vector<ibValue>, ibValueSeqHash, ibValueSeqEqual> namedBy;
		{
			ibDatabaseQueryBuilder q;
			q.From(ibScan(feeds->GetPhysicalTableName(), ibT("r")));
			std::vector<ibQueryProjItem> proj{ ibQueryProjItem{ ibCol(ibT("r"), ibOwnerRefField()), ibOwnerRefField() } };
			for (const ibString& field : ibRegFieldsOf(feeds->GetCalculationType()))
				proj.push_back(ibQueryProjItem{ ibCol(ibT("r"), field), field });
			q.Project(proj);
			ibQueryResult rs = q.Execute();
			while (rs.Next()) {
				ibMemoryBuffer bytes;
				rs.GetResultBlob(ibOwnerRefField(), bytes);
				if (bytes.GetDataLen() < sizeof(ibReference))
					continue;
				const ibReference* key = static_cast<const ibReference*>(bytes.GetData());
				const ibValue owner(ibValueReferenceDataObject::Create(chart, ibGuid(key->m_guid)));
				ibValue named;
				ibDbTableProvider::GetValueAttribute(feeds->GetCalculationType(), named, rs);
				namedBy[{ owner }].push_back(named);
			}
		}

		// ---- each base register named, read once ---------------------------------------------------------------
		std::vector<const ibValueMetaObjectCalculationRegister*> bases;
		for (const ibCalcBaseAsked::ibFigure& figure : asked.m_figures)
			for (const auto& resource : figure.m_resources)
				if (std::find(bases.begin(), bases.end(), resource.first) == bases.end())
					bases.push_back(resource.first);

		// The types any of the records takes its base from: a base record of another type is nobody's here and is not
		// read, and records that take from none read nothing at all.
		std::unordered_set<ibValue, ibValueHash, ibValueEqual> asks, feeding;
		std::vector<ibValue> feedingTypes;   // …in the order met
		for (const ibCalcBaseRecord& record : records) {
			if (!asks.insert(record.m_type).second)
				continue;
			const auto takes = namedBy.find({ record.m_type });
			if (takes != namedBy.end())
				for (const ibValue& type : takes->second)
					if (feeding.insert(type).second)
						feedingTypes.push_back(type);
		}
		if (feedingTypes.empty())
			bases.clear();

		for (const ibValueMetaObjectCalculationRegister* base : bases) {
			// ⭐ A BRANCH A TYPE, never one list of them. The index is (the dimensions, the type, the day) and Firebird goes
			// into an index by ONE list: with the people one and the types another it stopped at the person and read every
			// record they ever had. "This type OR that one" is an entrance each, the people and the days led into every one
			// of them - 72 ms against 18 for 500 people and two types (2026-12-23). A bonus is taken of several types, always.
			ibQueryPredicatePtr types;
			for (const ibValue& type : feedingTypes) {
				ibQueryCondition ofType;
				ofType.m_col = base->GetCalculationType()->GetQueryColumn();
				ofType.m_op = ibQueryFilterOp::Equal;
				ofType.m_value = type;
				const ibQueryPredicatePtr one = ibQueryPredicate::Leaf(ofType);
				types = types ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, types, one) : one;
			}
			const bool byAction = dependence == ibBaseDependence::eBaseByActionPeriod;
			if (byAction && !base->IsUseActionPeriod())
				ibBackendException::Error(_("Register '%s' takes its base by action period, but the base register '%s' keeps no action periods"),
					reg->GetSynonym(), base->GetSynonym());

			// This register's pairings as they reach this base register, its sections, its resources a figure.
			std::vector<std::pair<size_t, const ibValueMetaObjectDimension*>> paired;   // (the pairing, its dimension here)
			for (size_t p = 0; p < asked.m_dimensions.size(); ++p)
				for (const auto& one : asked.m_dimensions[p].m_base)
					if (one.first == base)
						paired.push_back({ p, one.second });
			std::vector<const ibValueMetaObjectAttributeBase*> sectionFields(asked.m_sections.size(), nullptr);
			for (size_t s = 0; s < asked.m_sections.size(); ++s)
				if (asked.m_sections[s].first == base)
					sectionFields[s] = asked.m_sections[s].second;
			// By action period the rows are the fact's, and the fact carries a record's standard fields, dimensions and
			// resources — not its other attributes (a long string among them could not even be grouped). Said, rather
			// than left to the database as an unknown column.
			if (byAction) {
				const std::vector<ibString> carried = RecordFields(ibCalcViewSpecOf(base));
				for (const ibValueMetaObjectAttributeBase* field : sectionFields)
					if (field != nullptr)
						for (const ibString& physical : ibRegFieldsOf(field))
							if (std::find(carried.begin(), carried.end(), physical) == carried.end())
								ibBackendRuntimeException::Error(_("GetBase: register '%s' is read by action period, which carries no '%s' to break the base down by"),
									base->GetSynonym(), field->GetName());
			}
			std::vector<std::vector<const ibValueMetaObjectResource*>> figureResources(asked.m_figures.size());
			for (size_t c = 0; c < asked.m_figures.size(); ++c)
				for (const auto& resource : asked.m_figures[c].m_resources)
					if (resource.first == base)
						figureResources[c].push_back(resource.second);

			// One record reads its own employee, a payroll the history of nobody else.
			std::vector<std::shared_ptr<const ibBackendQueryColumn>> pairedColumns;
			for (const auto& one : paired)
				pairedColumns.push_back(one.second->GetQueryColumn());
			const ibCalcPortions portions = ibCalcPortionsOf(pairedColumns, records.size(),
				[&records, &paired](size_t row, size_t column) -> const ibValue& { return records[row].m_dimensions[paired[column].first]; });

			// By action period a record's share goes by its schedule, where the register is bound to one.
			const ibValueMetaObjectRegisterData* schedule = byAction ? ibCalcScheduleRegister(base) : nullptr;
			std::vector<const ibValueMetaObjectAttributeBase*> linked;   // the fields the schedule is found by
			if (schedule != nullptr)
				for (const auto& link : ibCalcScheduleLinks(base, schedule))
					linked.push_back(link.first);

			// What a record of the base register gives: under its type and paired values (the key) its sections and
			// figures, the days it holds — its pieces by action period, the day it is registered by registration
			// period — and the values its schedule is found by.
			struct ibBaseItem {
				std::vector<ibValue> m_sections;
				std::vector<ibNumber> m_figures;
				std::vector<std::pair<long long, long long>> m_pieces;
				std::vector<ibValue> m_linked;
			};
			std::unordered_map<std::vector<ibValue>, std::vector<ibBaseItem>, ibValueSeqHash, ibValueSeqEqual> itemsOf;
			std::unordered_map<std::vector<ibValue>, size_t, ibValueSeqHash, ibValueSeqEqual> itemAt;   // a record's place under its key

			std::vector<ibQueryProjItem> proj;
			std::set<ibString> projected;
			const ibString alias = byAction ? ibT("f") : ibT("b");
			const auto fieldsOf = [&](const ibValueMetaObjectAttributeBase* attribute) {
				for (const ibString& field : ibRegFieldsOf(attribute))
					if (projected.insert(field).second)
						proj.push_back(ibQueryProjItem{ ibCol(alias, field), field });
			};
			fieldsOf(base->GetRegisterRecorder());
			fieldsOf(base->GetRegisterLineNumber());
			fieldsOf(base->GetCalculationType());
			for (const auto& one : paired)
				fieldsOf(one.second);
			for (const ibValueMetaObjectAttributeBase* field : sectionFields)
				if (field != nullptr)
					fieldsOf(field);
			for (const ibValueMetaObjectAttributeBase* field : linked)
				fieldsOf(field);
			for (const auto& resourcesOfFigure : figureResources)   // a resource is read as its number alone (the fact carries no more)
				for (const ibValueMetaObjectResource* resource : resourcesOfFigure)
					if (projected.insert(ibRegValueField(resource)).second)
						proj.push_back(ibQueryProjItem{ ibCol(alias, ibRegValueField(resource)), ibRegValueField(resource) });

			// A resource's field, found once a read and not once a row: a layout is described anew each time it is asked for.
			std::vector<std::vector<ibString>> figureFields(figureResources.size());
			for (size_t c = 0; c < figureResources.size(); ++c)
				for (const ibValueMetaObjectResource* resource : figureResources[c])
					figureFields[c].push_back(ibRegValueField(resource));

			for (const ibQueryPredicatePtr& portion : portions.m_portions) {
				ibDatabaseQueryBuilder q;
				ibString firstField, lastField;
				if (byAction) {
					const ibCalcViewSpec spec = ibCalcViewSpecOf(base);
					const ibMetaData* baseMetaData = base->GetMetaData();
					const ibString startField = spec.m_start, endField = spec.m_end;
					const ibCalcNarrowing narrowing = [&portions, &portion, &types, &allowed, base, baseMetaData, startField, endField, windowFrom, windowTo](const ibString& at, bool subject) {
						ibQueryExprPtr all;
						const auto also = [&all](const ibQueryExprPtr& term) {
							if (term)
								all = all ? ibBinOp(ibQueryBinOp::And, all, term) : term;
						};
						for (const auto& one : portions.m_fixed)   // a dimension narrows every table
							also(ibRegCompositeIR(one.first, baseMetaData, one.second, ibQueryBinOp::Eq, at));
						if (portion)
							also(ibCalcConditionOn(base, portion, at));
						if (subject) {
							also(ibBinOp(ibQueryBinOp::Le, ibCol(at, startField), ibConst(ibValue(windowTo))));
							also(ibBinOp(ibQueryBinOp::Ge, ibCol(at, endField), ibConst(ibValue(windowFrom))));
							also(ibCalcConditionOn(base, types, at));
							if (allowed)   // the records summed; what displaced their days is a fact, whoever asks
								also(ibCalcConditionOn(base, allowed, at));
						}
						return all;
					};
					const ibQueryRelPtr fact = ibCalcFactRelation(spec, narrowing);
					if (!fact)
						continue;
					firstField = spec.m_start;
					lastField = spec.m_end;
					for (const ibString& field : { firstField, lastField })
						if (projected.insert(field).second)
							proj.push_back(ibQueryProjItem{ ibCol(alias, field), field });
					q.From(ibSubquery(fact, alias));
				}
				else {
					// By registration period: a record counts whole when it is registered inside the base period. An
					// inactive record is no base (the rule the fact keeps).
					firstField = lastField = ibRegFieldOfRole(base->GetRegistrationPeriod()->GetQueryColumn(), ibColumnRole::Date);
					if (projected.insert(firstField).second)
						proj.push_back(ibQueryProjItem{ ibCol(alias, firstField), firstField });
					q.From(ibScan(base->GetPhysicalTableName(), alias));
					q.Where(ibBinOp(ibQueryBinOp::Ge, ibCol(alias, firstField), ibConst(ibValue(windowFrom))));
					q.Where(ibBinOp(ibQueryBinOp::Le, ibCol(alias, firstField), ibConst(ibValue(windowTo))));
					q.Where(ibBinOp(ibQueryBinOp::Ne, ibCol(alias, ibRegValueField(base->GetRegisterActive())), ibConst(ibValue(0))));
					for (const auto& one : portions.m_fixed)
						q.Where(ibRegCompositeIR(one.first, base->GetMetaData(), one.second, ibQueryBinOp::Eq, alias));
					if (portion)
						q.Where(ibCalcConditionOn(base, portion, alias));
					q.Where(ibCalcConditionOn(base, types, alias));
					if (allowed)
						q.Where(ibCalcConditionOn(base, allowed, alias));
				}
				q.Project(proj);

				ibQueryResult rs = q.Execute();
				while (rs.Next()) {
					std::vector<ibValue> key(1 + paired.size());
					ibDbTableProvider::GetValueAttribute(base->GetCalculationType(), key[0], rs);
					for (size_t k = 0; k < paired.size(); ++k)
						ibDbTableProvider::GetValueAttribute(paired[k].second, key[1 + k], rs);
					std::vector<ibBaseItem>& items = itemsOf[key];
					const std::pair<long long, long long> piece(rs.GetResultDate(firstField).GetDays(), rs.GetResultDate(lastField).GetDays());
					if (byAction) {   // a row a piece: the next piece of a record is more days of the same one
						std::vector<ibValue> record(2);
						ibDbTableProvider::GetValueAttribute(base->GetRegisterRecorder(), record[0], rs);
						ibDbTableProvider::GetValueAttribute(base->GetRegisterLineNumber(), record[1], rs);
						const auto [found, first] = itemAt.try_emplace(record, items.size());
						if (!first) {
							items[found->second].m_pieces.push_back(piece);
							continue;
						}
					}
					ibBaseItem& item = items.emplace_back();
					item.m_pieces.push_back(piece);
					item.m_sections.resize(sectionFields.size());
					for (size_t s = 0; s < sectionFields.size(); ++s)
						if (sectionFields[s] != nullptr)
							ibDbTableProvider::GetValueAttribute(sectionFields[s], item.m_sections[s], rs);
					item.m_figures.resize(figureFields.size(), ibNumber(0));
					for (size_t c = 0; c < figureFields.size(); ++c)
						for (const ibString& field : figureFields[c])
							item.m_figures[c] += rs.GetResultNumber(field);
					item.m_linked.resize(linked.size());
					for (size_t l = 0; l < linked.size(); ++l)
						ibDbTableProvider::GetValueAttribute(linked[l], item.m_linked[l], rs);
				}
			}

			// ---- each record weighs the rows of its own values ---------------------------------------------------
			// ⭐ A RECORD INSIDE THE BASE PERIOD COUNTS WHOLE, whatever its schedule says of those days. ONE THAT LIES
			// ACROSS THE EDGE COUNTS BY THE SHARE OF IT INSIDE — by what its schedule gives over the days it is in force,
			// a salary of 22 work days with 17 of them in the period being seventeen twenty-seconds; by the days
			// themselves where the register keeps no schedule. A schedule that gives it nothing shares nothing. It was
			// the days for everybody, 23 of 30 for the same salary (2026-12-30).
			std::vector<std::pair<size_t, const ibBaseItem*>> across;
			std::vector<std::vector<ibValue>> keys;
			long long firstDay = (std::numeric_limits<long long>::max)(), lastDay = (std::numeric_limits<long long>::min)();   // …the days those lie over
			for (size_t i = 0; i < records.size(); ++i) {
				if (spans[i].second < spans[i].first)
					continue;
				const auto named = namedBy.find({ records[i].m_type });
				if (named == namedBy.end())
					continue;
				for (const ibValue& type : named->second) {
					std::vector<ibValue> key{ type };
					for (const auto& one : paired)
						key.push_back(records[i].m_dimensions[one.first]);
					const auto found = itemsOf.find(key);
					if (found == itemsOf.end())
						continue;
					for (const ibBaseItem& item : found->second) {
						bool meets = false, inside = true;
						for (const auto& [first, last] : item.m_pieces) {
							meets = meets || (first <= spans[i].second && last >= spans[i].first);
							inside = inside && first >= spans[i].first && last <= spans[i].second;
						}
						if (!meets)
							continue;
						std::vector<ibNumber>& sums = gathered[i].Row(item.m_sections, asked.m_figures.size());
						if (inside) {
							for (size_t c = 0; c < item.m_figures.size(); ++c)
								sums[c] += item.m_figures[c];
							continue;
						}
						for (const auto& [first, last] : item.m_pieces) {
							firstDay = (std::min)(firstDay, first);
							lastDay = (std::max)(lastDay, last);
						}
						across.push_back({ i, &item });
						keys.push_back(item.m_linked);
					}
				}
			}

			const ibCalcScheduleOfKeys scheduleOf = schedule != nullptr && !across.empty()
				? ibCalcReadSchedule(base, keys, windowFrom.AddDays(firstDay - windowFrom.GetDays()), windowFrom.AddDays(lastDay - windowFrom.GetDays()))
				: ibCalcScheduleOfKeys();
			for (const auto& [i, item] : across) {
				const auto series = scheduleOf.find(item->m_linked);
				const auto held = [&](long long first, long long last) {
					if (schedule == nullptr)
						return ibNumber(last < first ? 0 : last - first + 1);
					return series != scheduleOf.end() ? series->second.Sum(first, last, 0) : ibNumber(0);
				};
				ibNumber inside(0), whole(0);
				for (const auto& [first, last] : item->m_pieces) {
					whole += held(first, last);
					inside += held((std::max)(first, spans[i].first), (std::min)(last, spans[i].second));
				}
				if (whole == ibNumber(0))
					continue;
				std::vector<ibNumber>& sums = gathered[i].Row(item->m_sections, asked.m_figures.size());
				for (size_t c = 0; c < item->m_figures.size(); ++c)
					sums[c] += item->m_figures[c] * inside / whole;
			}
		}
	}

	// ---- one row a record — or a record and a section — in the records' order ---------------------------------------
	for (size_t i = 0; i < records.size(); ++i) {
		if (gathered[i].m_rows.empty())
			gathered[i].Row(std::vector<ibValue>(asked.m_sections.size()), asked.m_figures.size());
		for (const auto& breakdown : gathered[i].m_rows)
			row(i, breakdown.first, breakdown.second);
	}
}

} // namespace

// …laid out as the value table GetBase answers: "LineNumber", a column a figure, a column a section.
ibValue ibCalcReadBase(const ibValueMetaObjectCalculationRegister* reg, const ibCalcBaseAsked& asked,
	const std::vector<ibCalcBaseRecord>& records)
{
	// The fast table the answer is filled into (ibQueryRamTable::ToValueTable loads it), its columns numbered in the
	// order they stand: the line, a figure each, a section each.
	ibQueryRamTable table;
	const ibQueryId lineColumn = 1;
	table.AddColumn(lineColumn, ibT("LineNumber"), reg->GetRegisterLineNumber()->GetTypeDesc(),
		reg->GetRegisterLineNumber()->GetSynonym());
	std::vector<ibQueryId> figureColumns, sectionColumns;
	for (const ibCalcBaseAsked::ibFigure& figure : asked.m_figures) {
		table.AddColumn(figureColumns.emplace_back(static_cast<ibQueryId>(table.Columns().size() + 1)), figure.m_name, figure.m_resources.front().second->GetTypeDesc(),
			figure.m_resources.front().second->GetSynonym());
	}
	for (const auto& section : asked.m_sections) {
		table.AddColumn(sectionColumns.emplace_back(static_cast<ibQueryId>(table.Columns().size() + 1)), section.second->GetName(), section.second->GetTypeDesc(),
			section.second->GetSynonym());
	}

	ibCalcReadBase(reg, asked, records, /*allowed*/ nullptr, [&](size_t record, const std::vector<ibValue>& sections, const std::vector<ibNumber>& figures) {
		const long at = table.AppendRow();
		table.SetCell(at, lineColumn, records[record].m_line);
		for (size_t c = 0; c < figures.size(); ++c)
			table.SetCell(at, figureColumns[c], ibValue(figures[c]));   // to the figure's type as it is loaded
		for (size_t s = 0; s < sections.size(); ++s)
			table.SetCell(at, sectionColumns[s], sections[s]);
	});
	return table.ToValueTable();
}

namespace {

// ⭐ THE STORED RECORDS THAT ASK FOR THEIR BASE — read one way for the manager's GetBase and the Base table: the
// active ones (an inactive record counts for nothing), inside the narrowing, meeting the condition WHOLE. The
// condition is written on the record's columns; a figure or a section of a base is not something a record is chosen
// by, and is refused. A recorder's lines in order, each record in the order of ibCalcRecordAttributes.
std::vector<std::vector<ibValue>> ibCalcReadRecords(const ibValueMetaObjectCalculationRegister* reg,
	const ibCalcNarrowing& narrowing, const ibQueryPredicatePtr& condition)
{
	const ibMetaData* metaData = reg->GetMetaData();
	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordAttributes(reg);
	const ibString r = ibT("r");

	ibQueryExprPtr where = ibBinOp(ibQueryBinOp::Ne, ibCol(r, ibRegValueField(reg->GetRegisterActive())), ibConst(ibValue(0)));
	const auto also = [&where](const ibQueryExprPtr& term) {
		if (term)
			where = ibBinOp(ibQueryBinOp::And, where, term);
	};
	if (narrowing)
		also(narrowing(r, true));
	if (condition)
		also(ibCalcConditionOn(reg, condition, r));

	std::vector<ibQueryProjItem> proj;
	std::set<ibString> projected;
	for (const ibValueMetaObjectAttributeBase* attribute : record)
		for (const ibString& field : ColumnFieldNames(*attribute->GetQueryColumn()))
			if (projected.insert(field).second)
				proj.push_back(ibQueryProjItem{ ibCol(r, field), field });

	ibDatabaseQueryBuilder q;
	q.From(ibScan(reg->GetPhysicalTableName(), r));
	q.Project(proj);
	q.Where(where);
	for (const ibString& field : ibRegFieldsOf(reg->GetRegisterRecorder()))
		q.OrderBy(field);
	q.OrderBy(ibRegValueField(reg->GetRegisterLineNumber()));

	std::vector<std::vector<ibValue>> records;
	ibQueryResult rs = q.Execute();
	while (rs.Next()) {
		std::vector<ibValue> one(record.size());
		for (size_t at = 0; at < record.size(); ++at) {
			const std::shared_ptr<const ibBackendQueryColumn> column = record[at]->GetQueryColumn();
			column->ReadValue(column->GetPhysicalName(), metaData, one[at], rs);
		}
		records.push_back(std::move(one));
	}
	return records;
}

// What a record read asks with: its fields, found in `one` by their place in `record` (ibCalcRecordAttributes).
ibCalcBaseRecord ibCalcBaseRecordOf(const ibValueMetaObjectCalculationRegister* reg, const ibCalcBaseAsked& asked,
	const std::vector<const ibValueMetaObjectAttributeBase*>& record, const std::vector<ibValue>& one)
{
	return ibCalcBaseRecordOf(reg, asked, [&record, &one](const ibValueMetaObjectAttributeBase* field) {
		const auto at = std::find(record.begin(), record.end(), field);
		return at != record.end() ? one[at - record.begin()] : ibValue();
	});
}

} // namespace

ibValue ibCalcReadBase(const ibValueMetaObjectCalculationRegister* reg, const ibCalcBaseAsked& asked,
	const ibQueryPredicatePtr& condition)
{
	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordAttributes(reg);
	std::vector<ibCalcBaseRecord> asking;
	for (const std::vector<ibValue>& one : ibCalcReadRecords(reg, nullptr, condition))
		asking.push_back(ibCalcBaseRecordOf(reg, asked, record, one));
	return ibCalcReadBase(reg, asked, asking);
}

// ============================================================================
// The base, as a source — Base<BaseRegister>
// ============================================================================

namespace {

// The table's name, before the base register's — and a figure's, after its resource's: `BaseAccruals`, `ResultBase`.
static const ibChar* const ibCalcBaseName = ibT("Base");
// …and a section's, after its field's: `EmployeeSection`.
static const ibChar* const ibCalcBaseSectionName = ibT("Section");

// The numbers a base column is derived by, over the metaId of what it is OF (ibRegDerivedColumnId): a figure over the
// base register's resource, a section over its field — so a register taking its base from itself publishes `Result`
// and `ResultBase`, `Employee` and `EmployeeSection`, side by side.
enum ibCalcBaseColumn {
	ibCalcBaseColumn_Figure = 1,
	ibCalcBaseColumn_Section,
};

// What the base is summed of: every resource of the base register that holds a number.
std::vector<const ibValueMetaObjectResource*> ibCalcBaseResources(const ibValueMetaObjectCalculationRegister* base)
{
	std::vector<const ibValueMetaObjectResource*> resources;
	for (const ibValueMetaObjectResource* resource : base->GetResourceArrayObject())
		if (!resource->IsDeleted() && resource->GetTypeDesc().ContainType(g_valueNumberCLSID))
			resources.push_back(resource);
	return resources;
}

// What it can be broken down by: a base record's registration, recorder, line, type and month, its dimensions, its
// attributes — in the order the register lays a record out. Not its days, its base period, Active or Storno: those
// say how a record counts, not what it is of.
std::vector<const ibValueMetaObjectAttributeBase*> ibCalcBaseSectionFields(const ibValueMetaObjectCalculationRegister* base)
{
	std::vector<const ibValueMetaObjectAttributeBase*> fields = { base->GetRegistrationPeriod(), base->GetRegisterRecorder(),
		base->GetRegisterLineNumber(), base->GetCalculationType() };
	if (base->IsUseActionPeriod())
		fields.push_back(base->GetActionPeriod());
	for (const ibValueMetaObjectDimension* dimension : base->GetDimensionArrayObject())
		fields.push_back(dimension);
	for (const ibValueMetaObjectAttributeBase* attribute : base->GetAttributeArrayObject())
		fields.push_back(attribute);
	return fields;
}

// The names an argument lists: an array of them, or one string of them separated by commas. Left out — none.
std::vector<ibString> ibCalcBaseItemsOf(const ibValue& names)
{
	ibValueArray* array = nullptr;
	if (!names.ConvertToValue(array) || array == nullptr)
		return ibCalcBaseItemsOf(names.GetString());
	std::vector<ibString> out;
	for (unsigned int i = 0; i < array->Count(); ++i) {
		ibValue item;
		array->GetAt(ibValue(static_cast<int>(i)), item);
		for (const ibString& name : ibCalcBaseItemsOf(item.GetString()))
			out.push_back(name);
	}
	return out;
}

// ⭐ THE TABLE'S QUESTION — GetBase's (ibCalcBaseAskedOf), of one base register: every numeric resource of it a figure
// under its own name; this register's Dimensions holding the base register's BaseDimensions to their values, in
// order — the dimensions of the same names, when BaseDimensions is left out; the base register's Sections.
ibCalcBaseAsked ibCalcBaseAskedOf(const ibValueMetaObjectCalculationRegister* reg, const ibValueMetaObjectCalculationRegister* base,
	const ibValue& dimensions, const ibValue& baseDimensions, const ibValue& sections)
{
	const ibString table = reg->GetName() + ibT(".") + ibCalcBaseName + base->GetName();
	ibCalcBaseAsked asked;
	for (const ibValueMetaObjectResource* resource : ibCalcBaseResources(base))
		asked.m_figures.push_back({ resource->GetName(), { { base, resource } } });

	const std::vector<ibString> names = ibCalcBaseItemsOf(dimensions);
	std::vector<ibString> baseNames = ibCalcBaseItemsOf(baseDimensions);
	if (baseNames.empty())
		baseNames = names;
	if (baseNames.size() != names.size())
		ibBackendRuntimeException::Error(_("%s: %zu dimension(s) of the register are paired with %zu of the base register - name as many of each"),
			table, names.size(), baseNames.size());
	for (size_t i = 0; i < names.size(); ++i) {
		ibCalcBaseAsked::ibPairing pairing;
		pairing.m_own = ibCalcNamed<const ibValueMetaObjectDimension>(reg->GetDimensionArrayObject(), names[i]);
		if (pairing.m_own == nullptr)
			ibBackendRuntimeException::Error(_("%s: '%s' is not a dimension of '%s'"), table, names[i], reg->GetName());
		const ibValueMetaObjectDimension* dimension = ibCalcNamed<const ibValueMetaObjectDimension>(base->GetDimensionArrayObject(), baseNames[i]);
		if (dimension == nullptr)
			ibBackendRuntimeException::Error(_("%s: '%s' is not a dimension of '%s'"), table, baseNames[i], base->GetName());
		pairing.m_base.push_back({ base, dimension });
		asked.m_dimensions.push_back(std::move(pairing));
	}

	const std::vector<const ibValueMetaObjectAttributeBase*> fields = ibCalcBaseSectionFields(base);
	for (const ibString& name : ibCalcBaseItemsOf(sections)) {
		const ibValueMetaObjectAttributeBase* field = ibCalcNamed<const ibValueMetaObjectAttributeBase>(fields, name);
		if (field == nullptr)
			ibBackendRuntimeException::Error(_("%s: the base is not broken down by '%s' - a section is a dimension, an attribute or a record's registration, recorder, line, type or month of '%s'"),
				table, name, base->GetName());
		asked.m_sections.push_back({ base, field });
	}
	return asked;
}

} // namespace

// ⭐ THE SHAPE `Base<BaseRegister>` PUBLISHES — a record's own columns, as ScheduleData's (ibRegAttributeColumn: the
// register's names, types and ids); every numeric resource of the base register as `<Resource>Base`, a sum; every
// field of it the base can be broken down by as `<Field>Section`, typed and laid out as the field. The last two are
// numbered as derived columns of what they are of (ibCalcBaseColumn).
std::shared_ptr<const ibBackendQueryable> ibValueMetaObjectCalculationRegister::GetBaseSurface(const ibValueMetaObjectCalculationRegister* base) const
{
	if (base == nullptr)
		return nullptr;
	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordAttributes(this);
	const std::vector<const ibValueMetaObjectResource*> resources = ibCalcBaseResources(base);
	const std::vector<const ibValueMetaObjectAttributeBase*> sections = ibCalcBaseSectionFields(base);

	ibString shape;
	for (const ibValueMetaObjectAttributeBase* attribute : record)
		ibRegSignAttribute(shape, attribute);
	for (const ibValueMetaObjectResource* resource : resources)
		ibRegSignAttribute(shape, resource);
	for (const ibValueMetaObjectAttributeBase* field : sections)
		ibRegSignAttribute(shape, field);

	return m_surfaces.Obtain(ibCalcBaseName + base->GetName(), shape,
		ibPhysicalName(GetPhysicalTableName() + ibT("_") + ibCalcBaseName, base->GetAppMetaId()), GetMetaData(),
		[&](std::vector<ibTempColumn>& columns)
	{
		for (const ibValueMetaObjectAttributeBase* attribute : record)
			columns.push_back(ibRegAttributeColumn(attribute));
		for (const ibValueMetaObjectResource* resource : resources) {
			const ibString name = resource->GetName() + ibCalcBaseName;
			columns.push_back(ibTempColumn(name, name, resource->GetTypeDesc(), ibRegDerivedColumnId(resource->GetColumnId(), ibCalcBaseColumn_Figure),
				GetMetaData(), ibRegColumnCaptionOf(resource->GetSynonym(), _("Base")),
				ibBackendQueryColumn::Kind::Computed).StandsFor(resource->GetQueryColumn()));
		}
		for (const ibValueMetaObjectAttributeBase* field : sections)
			columns.push_back(ibRegAttributeColumn(field, field->GetName() + ibCalcBaseSectionName,
				ibRegColumnCaptionOf(field->GetSynonym(), _("Section")), ibRegDerivedColumnId(field->GetColumnId(), ibCalcBaseColumn_Section),
				field->GetPhysicalName() + ibT("_") + ibCalcBaseSectionName));   // a register taking its base from itself has the field already
	});
}

// A record and its section: the recorder, the line, and every section asked for.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcBaseQueryable::GetPrimaryKeyColumns() const
{
	std::vector<ibString> names = { m_reg->GetRegisterRecorder()->GetName(), m_reg->GetRegisterLineNumber()->GetName() };
	for (const auto& section : m_asked.m_sections)
		names.push_back(section.second->GetName() + ibCalcBaseSectionName);
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	const std::shared_ptr<const ibBackendQueryable> surface = NavigationSource();
	for (const ibString& name : names)
		if (std::shared_ptr<const ibBackendQueryColumn> column = surface != nullptr ? surface->ResolveColumnByName(name) : nullptr)
			out.push_back(column);
	return out;
}

// ⭐⭐ THE ROWS — GetBase's road, the arguments its question: the records they choose, read as the manager's GetBase
// reads them (ibCalcReadRecords) inside the narrowing the fact narrows by (ibCalcNarrowingOf); what each asks with
// (ibCalcBaseRecordOf); and the base of each (ibCalcReadBase) — each base register read once and matched to the
// records here. A row a record and a section; a record whose base holds nothing, one row of zeros.
ibQueryRamTable ibCalcBaseQueryable::ComputeRows(const std::vector<ibQueryCondition>& extra) const
{
	ibQueryRamTable out;
	const std::shared_ptr<const ibBackendQueryable> surface = NavigationSource();
	if (surface == nullptr)
		return out;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : surface->GetQueryColumns())
		out.AddColumn(column->GetColumnId(), column->GetName(), column->GetTypeDesc());

	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordAttributes(m_reg);

	ibJournalStopwatch readRecords, readBase;
	readRecords.Resume();
	const std::vector<std::vector<ibValue>> records = ibCalcReadRecords(m_reg,
		ibCalcNarrowingOf(m_reg, /*pieces*/ false, extra, m_condition, m_moment, m_actionFrom, m_actionTo), m_condition);
	readRecords.Pause();
	if (records.empty())
		return out;

	std::vector<ibCalcBaseRecord> asking;
	asking.reserve(records.size());
	for (const std::vector<ibValue>& one : records)
		asking.push_back(ibCalcBaseRecordOf(m_reg, m_asked, record, one));

	// ---- the base of each: a row a record and a section ----------------------------------------------------------
	std::vector<ibQueryId> figureColumns, sectionColumns;
	for (const ibCalcBaseAsked::ibFigure& figure : m_asked.m_figures)
		figureColumns.push_back(ibRegDerivedColumnId(figure.m_resources.front().second->GetColumnId(), ibCalcBaseColumn_Figure));
	for (const auto& section : m_asked.m_sections)
		sectionColumns.push_back(ibRegDerivedColumnId(section.second->GetColumnId(), ibCalcBaseColumn_Section));

	// One buffer for every row, laid down whole (AppendRow, #646): the figures and the sections are numbered below the
	// record's own columns, and set cell by cell each went in ahead of them.
	std::vector<ibQueryId> ids;
	std::vector<ibValue> cells;
	// ⭐ A SUM OF THE RECORDS ITS READER MAY READ. The asking records are narrowed by the reader's rights as any table's
	// rows are, outside; what a figure is summed of stands in no row there, and a base held to no dimension gave a clerk
	// of one company the wages of both. The WHERE is the builder's, over the base register's own records.
	ibQueryPredicatePtr allowed;
	{
		ibDataQueryBuilder scope;
		scope.From(m_base->GetQueryable()).Allowed(m_allowed);   // no right to it: refused, or AS ALLOWED no record
		if (!scope.BuildReadPredicate(allowed))
			ibBackendAccessException::Error(_("reading"));
	}
	readBase.Resume();
	ibCalcReadBase(m_reg, m_asked, asking, allowed, [&](size_t i, const std::vector<ibValue>& sections, const std::vector<ibNumber>& figures) {
		ids.clear();
		cells.clear();
		for (size_t a = 0; a < record.size(); ++a) {
			ids.push_back(record[a]->GetColumnId());
			cells.push_back(records[i][a]);
		}
		for (size_t c = 0; c < figures.size(); ++c) {
			ids.push_back(figureColumns[c]);
			cells.emplace_back(figures[c]);
		}
		for (size_t s = 0; s < sections.size(); ++s) {
			ids.push_back(sectionColumns[s]);
			cells.push_back(sections[s]);
		}
		out.AppendRow(ids, cells);
	});
	readBase.Pause();
	ibJournalInfo(ibT("query.road"), ibT("Base%s of %s: %zu record(s) read in %lld ms, the base of them in %lld ms"),
		m_base->GetName(), m_reg->GetName(), records.size(), readRecords.Ms(), readBase.Ms());
	return out;
}

ibString ibCalcBaseSourceDescriptor::GetNamespace() const
{
	return ibValue::GetNameObjectFromId(m_meta->GetClassType());
}

ibString ibCalcBaseSourceDescriptor::GetName() const
{
	return m_meta->GetName() + ibT(".") + ibCalcBaseName + m_base->GetName();
}

std::shared_ptr<const ibBackendQueryable> ibCalcBaseSourceDescriptor::GetOwnerQueryable() const
{
	return m_meta->GetQueryable();
}

// What a condition is resolved against: the surface the reading publishes.
std::shared_ptr<const ibBackendQueryable> ibCalcBaseSourceDescriptor::GetConditionScope() const
{
	return m_meta != nullptr ? m_meta->GetBaseSurface(m_base) : nullptr;
}

// This call's own reading, held by the asker (queryableFactory.h); the question is asked of the arguments here, so a
// name the base register does not have is refused before a row is read.
std::shared_ptr<const ibBackendQueryable> ibCalcBaseSourceDescriptor::CreateQueryable(ibValue** paParams, long lSizeArray,
	const std::vector<ibQueryPredicatePtr>& conditions, const ibQueryReadColumns& read)
{
	const ibValue actionFrom = ibRegArg(paParams, lSizeArray, ibCalcBaseArg::BeginOfActionPeriod);
	const ibValue actionTo = ibRegArg(paParams, lSizeArray, ibCalcBaseArg::EndOfActionPeriod);
	// Days of action asked of records that keep none would read nothing, and say nothing of why.
	if (!m_meta->IsUseActionPeriod() && (!actionFrom.IsEmpty() || !actionTo.IsEmpty()))
		ibBackendRuntimeException::Error(_("%s: register '%s' keeps no action periods - leave BeginOfActionPeriod and EndOfActionPeriod out"),
			GetName(), m_meta->GetName());
	return std::make_shared<ibCalcBaseQueryable>(m_meta, m_base,
		ibCalcBaseAskedOf(m_meta, m_base, ibRegArg(paParams, lSizeArray, ibCalcBaseArg::Dimensions),
			ibRegArg(paParams, lSizeArray, ibCalcBaseArg::BaseDimensions), ibRegArg(paParams, lSizeArray, ibCalcBaseArg::Sections)),
		ibRegArg(paParams, lSizeArray, ibCalcBaseArg::Period), actionFrom, actionTo,
		ibRegConsumedCondition(conditions, ibCalcBaseArg::Condition), read.m_allowed);
}

// THE BASE'S ARGUMENTS (ibCalcBaseArg): the fact's times, what is held and broken down, then the condition —
// `BaseAccruals(&Month, , , "Employee", , "CalculationType")`.
void ibCalcBaseSourceDescriptor::DescribeParameters(std::vector<ibQuerySourceParameter>& out) const
{
	const auto argument = [&out](const ibChar* name, const ibValueMetaObjectAttributeBase* typedBy, const ibString& description) {
		ibQuerySourceParameter parameter;
		parameter.m_name = name;
		parameter.m_description = description;
		if (typedBy != nullptr)
			parameter.m_type = typedBy->GetTypeDesc();
		out.push_back(parameter);
	};
	argument(ibT("Period"), m_meta != nullptr ? m_meta->GetRegistrationPeriod() : nullptr,
		_("AS OF WHICH REGISTRATION PERIOD - a moment: the records registered up to the end of the period it falls in, "
		  "in the register's periodicity. Left out, every period is read."));
	argument(ibT("BeginOfActionPeriod"), m_meta != nullptr ? m_meta->GetActionPeriodStart() : nullptr,
		_("FOR WHICH DAYS OF ACTION, from - the records in force on this day or later. Left out, from the first; "
		  "only for a register that keeps action periods."));
	argument(ibT("EndOfActionPeriod"), m_meta != nullptr ? m_meta->GetActionPeriodEnd() : nullptr,
		_("FOR WHICH DAYS OF ACTION, to - the records in force on this day or earlier. Left out, to the last; "
		  "only for a register that keeps action periods."));
	argument(ibT("Dimensions"), nullptr,
		_("WHICH DIMENSIONS OF THIS REGISTER HOLD THE BASE TO A RECORD'S VALUES - an array of their names, or a string "
		  "of them separated by commas. Left out, a record's base is the base register's whole."));
	argument(ibT("BaseDimensions"), nullptr,
		_("THE BASE REGISTER'S DIMENSIONS THEY ARE COMPARED WITH, paired with Dimensions in order. Left out, the "
		  "dimensions of the same names."));
	argument(ibT("Sections"), nullptr,
		_("WHAT THE BASE IS BROKEN DOWN BY - the base register's fields: a dimension, an attribute, the registration "
		  "period, recorder, line, type or month. Each fills its <Field>Section column, a row a record and a section. "
		  "Left out, a row a record."));
	ibAppendRegisterConditionParameter(out);
}

// What the base's surface publishes (ibCalcSurfaceColumns) — a record's columns, a figure and a section alike.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcBaseSourceDescriptor::GetQueryColumns(const std::vector<ibValue>& /*args*/) const
{
	return ibCalcSurfaceColumns(m_meta->GetBaseSurface(m_base));
}

// What the records can be selected by inside: their own fields.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcBaseSourceDescriptor::GetConditionColumns(const ibString& /*slot*/) const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	const auto append = [&out](const ibValueMetaObjectAttributeBase* field) {
		if (field != nullptr)
			out.push_back(field->GetQueryColumn());
	};
	for (const ibValueMetaObjectDimension* dimension : m_meta->GetDimensionArrayObject())
		append(dimension);
	append(m_meta->GetCalculationType());
	if (m_meta->IsUseActionPeriod())
		append(m_meta->GetActionPeriod());
	append(m_meta->GetRegisterRecorder());
	append(m_meta->GetRegistrationPeriod());
	for (const ibValueMetaObjectAttributeBase* attribute : m_meta->GetAttributeArrayObject())
		append(attribute);
	return out;
}

// ============================================================================
// The schedule data — ScheduleData
// ============================================================================

namespace {

static const ibChar* const ibCalcScheduleDataName = ibT("ScheduleData");

// The four periods a schedule is summed over, in the order the columns stand, each numbered for its column id.
enum ibCalcSchedulePeriod {
	ibCalcSchedulePeriod_Action = 1,
	ibCalcSchedulePeriod_ActualAction,
	ibCalcSchedulePeriod_Base,
	ibCalcSchedulePeriod_Registration,
};

// `<resource><period>` — the period's part of a column's name.
ibString ibCalcSchedulePeriodName(ibCalcSchedulePeriod period)
{
	switch (period) {
	case ibCalcSchedulePeriod_Action:       return ibT("ActionPeriod");
	case ibCalcSchedulePeriod_ActualAction: return ibT("ActualActionPeriod");
	case ibCalcSchedulePeriod_Base:         return ibT("BasePeriod");
	case ibCalcSchedulePeriod_Registration: return ibT("RegistrationPeriod");
	}
	return ibEmptyString;
}

// The same period, said to a person — the caption twin of the name (ibRegFigureCaption).
ibString ibCalcSchedulePeriodCaption(ibCalcSchedulePeriod period)
{
	switch (period) {
	case ibCalcSchedulePeriod_Action:       return _("Action period");
	case ibCalcSchedulePeriod_ActualAction: return _("Actual action period");
	case ibCalcSchedulePeriod_Base:         return _("Base period");
	case ibCalcSchedulePeriod_Registration: return _("Registration period");
	}
	return ibEmptyString;
}

// The periods this register has: the base period only where its records carry one.
std::vector<ibCalcSchedulePeriod> ibCalcSchedulePeriods(const ibValueMetaObjectCalculationRegister* reg)
{
	std::vector<ibCalcSchedulePeriod> periods = { ibCalcSchedulePeriod_Action, ibCalcSchedulePeriod_ActualAction };
	if (reg->IsUseBasePeriod())
		periods.push_back(ibCalcSchedulePeriod_Base);
	periods.push_back(ibCalcSchedulePeriod_Registration);
	return periods;
}

// What is summed: every resource of the schedule that holds a number.
std::vector<const ibValueMetaObjectResource*> ibCalcScheduleResources(const ibValueMetaObjectRegisterData* schedule)
{
	std::vector<const ibValueMetaObjectResource*> resources;
	if (schedule != nullptr)
		for (const ibValueMetaObjectResource* resource : schedule->GetResourceArrayObject())
			if (!resource->IsDeleted() && resource->GetTypeDesc().ContainType(g_valueNumberCLSID))
				resources.push_back(resource);
	return resources;
}

// ⭐⭐ WHICH OF THE SUMS THE QUERY READS — by the names the surface publishes them under, `<Resource><Period>`,
// matched against what the text asks of this table (ibQueryReadColumns: every clause of it, the condition and the
// order included). A PERIOD NOBODY NAMED IS NOT SUMMED AT ALL, and that is most of the work: the days of a period
// are read from the schedule for every record, and the periods of one record lie far apart — a July salary is in
// force in July, registered in July and based on March through June, so summing all of them read a hundred and
// fifty days per record where the report showed thirty-one. On a July of 40 000 employees the sums were 46 s of a
// 70 s reading in Debug, for columns the report never had (2026-09-17).
std::vector<ibString> ibCalcScheduleAskedSums(const ibValueMetaObjectCalculationRegister* reg, const ibQueryReadColumns& read)
{
	std::vector<ibString> asked;
	for (const ibValueMetaObjectResource* resource : ibCalcScheduleResources(ibCalcScheduleRegister(reg)))
		for (const ibCalcSchedulePeriod period : ibCalcSchedulePeriods(reg)) {
			const ibString name = resource->GetName() + ibCalcSchedulePeriodName(period);
			if (read.Reads(name))
				asked.push_back(name);
		}
	return asked;
}

}

// ⭐ THE SHAPE SCHEDULEDATA PUBLISHES — a record's own columns (ibRegAttributeColumn: the register's names, types
// and ids) and, for every numeric resource of the schedule, a sum of it over each of the record's periods, named
// `<Resource><Period>` and numbered as derived columns of that resource.
std::shared_ptr<const ibBackendQueryable> ibValueMetaObjectCalculationRegister::GetScheduleDataSurface() const
{
	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordAttributes(this);
	const std::vector<const ibValueMetaObjectResource*> resources = ibCalcScheduleResources(ibCalcScheduleRegister(this));
	const std::vector<ibCalcSchedulePeriod> periods = ibCalcSchedulePeriods(this);

	ibString shape;
	for (const ibValueMetaObjectAttributeBase* attribute : record)
		ibRegSignAttribute(shape, attribute);
	for (const ibValueMetaObjectResource* resource : resources)
		ibRegSignAttribute(shape, resource);

	return m_surfaces.Obtain(ibCalcScheduleDataName, shape, GetPhysicalTableName() + ibT("_") + ibCalcScheduleDataName, GetMetaData(),
		[&](std::vector<ibTempColumn>& columns)
	{
		for (const ibValueMetaObjectAttributeBase* attribute : record)
			columns.push_back(ibRegAttributeColumn(attribute));
		for (const ibValueMetaObjectResource* resource : resources) {
			for (const ibCalcSchedulePeriod period : periods) {
				const ibString name = resource->GetName() + ibCalcSchedulePeriodName(period);
				columns.push_back(ibTempColumn(name, name, resource->GetTypeDesc(), ibRegDerivedColumnId(resource->GetColumnId(), period),
					GetMetaData(), ibRegColumnCaptionOf(resource->GetSynonym(), ibCalcSchedulePeriodCaption(period)),
					ibBackendQueryColumn::Kind::Computed).StandsFor(resource->GetQueryColumn()));
			}
		}
	});
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcScheduleDataQueryable::GetPrimaryKeyColumns() const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	const std::shared_ptr<const ibBackendQueryable> surface = NavigationSource();
	for (const ibString& name : { m_reg->GetRegisterRecorder()->GetName(), m_reg->GetRegisterLineNumber()->GetName() })
		if (std::shared_ptr<const ibBackendQueryColumn> column = surface != nullptr ? surface->ResolveColumnByName(name) : nullptr)
			out.push_back(column);
	return out;
}

// ⭐⭐ THE ROWS: three reads and a walk. The records (active ones — an inactive record counts for nothing), their
// actual pieces (the fact's relation, the same displacement ActualActionPeriod reads), and the schedule's rows over
// the days any of the records spans. The schedule is laid out per link key, day by day and summed from its first
// day, so each of a record's periods is two lookups. A dimension of the reading narrows every read where the
// WHERE around it says so by equality; the provider applies every condition over the rows afterwards.
ibQueryRamTable ibCalcScheduleDataQueryable::ComputeRows(const std::vector<ibQueryCondition>& extra) const
{
	ibQueryRamTable out;
	const std::shared_ptr<const ibBackendQueryable> surface = NavigationSource();
	if (surface == nullptr)
		return out;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : surface->GetQueryColumns())
		out.AddColumn(column->GetColumnId(), column->GetName(), column->GetTypeDesc());

	const ibMetaData* metaData = m_reg->GetMetaData();
	const ibCalcScheduleDescription& scheduleDesc = m_reg->GetScheduleDesc();
	const ibValueMetaObjectRegisterData* schedule = ibCalcScheduleRegister(m_reg);
	const ibValueMetaObjectAttributeBase* scheduleDate = schedule != nullptr
		? schedule->FindAnyAttributeObjectByFilter(scheduleDesc.GetDate()) : nullptr;
	if (!m_reg->IsUseActionPeriod() || schedule == nullptr || scheduleDate == nullptr)
		return out;

	const std::vector<const ibValueMetaObjectAttributeBase*> record = ibCalcRecordAttributes(m_reg);
	const auto links = ibCalcScheduleLinks(m_reg, schedule);
	const std::vector<const ibValueMetaObjectResource*> resources = ibCalcScheduleResources(schedule);
	const std::vector<ibCalcSchedulePeriod> periods = ibCalcSchedulePeriods(m_reg);

	// The sums this reading was asked for — and so the periods whose days it has to read at all
	// (ibCalcScheduleAskedSums). A period nobody named is summed for nobody: its column stays at zero and the
	// schedule is never opened over its days.
	//
	// ⭐ THE ACTION PERIOD IS THE MONTH A RECORD IS FOR, whole (Max, 2026-12-30): the norm, standing beside what was
	// worked of it — the actual action period, which is what displacement leaves of the record's OWN days. It was
	// those days before displacement: a salary from the 9th on read 17 of 17, and the 22 of the month were nowhere.
	const std::vector<ibString> asked = ibCalcScheduleAskedSums(m_reg, m_read);
	const auto readsPeriod = [&asked, &resources](ibCalcSchedulePeriod period) {
		const ibString suffix = ibCalcSchedulePeriodName(period);
		for (const ibValueMetaObjectResource* resource : resources)
			if (std::find(asked.begin(), asked.end(), resource->GetName() + suffix) != asked.end())
				return true;
		return false;
	};
	const bool readsActual       = readsPeriod(ibCalcSchedulePeriod_ActualAction);
	const bool readsAction       = readsPeriod(ibCalcSchedulePeriod_Action);
	const bool readsBase         = readsPeriod(ibCalcSchedulePeriod_Base);
	const bool readsRegistration = readsPeriod(ibCalcSchedulePeriod_Registration);

	const auto placeOf = [&record](const ibValueMetaObjectAttributeBase* attribute) -> size_t {
		for (size_t i = 0; i < record.size(); ++i)
			if (record[i] == attribute)
				return i;
		return record.size();
	};
	const size_t recorderAt = placeOf(m_reg->GetRegisterRecorder()), lineAt = placeOf(m_reg->GetRegisterLineNumber());

	// ---- the narrowing, as the fact narrows (ibCalcNarrowingOf) — the two action days here the record's own
	const ibCalcViewSpec spec = ibCalcViewSpecOf(m_reg);
	const ibCalcNarrowing narrowing = ibCalcNarrowingOf(m_reg, /*pieces*/ false, extra, m_condition, m_moment, m_actionFrom, m_actionTo);

	// ---- the records --------------------------------------------------------------------------------------------
	ibJournalStopwatch readRecords, readSums, lay;
	readRecords.Resume();
	const ibString r = ibT("r");
	// Which records: active, inside the narrowing, and meeting the condition of the parentheses WHOLE — NOT and OR
	// and a walk included. It is written on the record's columns; a sum of the schedule is not something a record
	// can be selected by, and is refused. Asked again by every sum below, over the same alias.
	const auto recordsWhere = [this, &spec](const ibCalcNarrowing& by, const ibString& alias) {
		ibQueryExprPtr where = Counts(spec, alias);
		if (by)
			if (const ibQueryExprPtr narrowed = by(alias, true))
				where = ibBinOp(ibQueryBinOp::And, where, narrowed);
		if (m_condition)
			if (const ibQueryExprPtr exact = ibCalcConditionOn(m_reg, m_condition, alias))
				where = ibBinOp(ibQueryBinOp::And, where, exact);
		return where;
	};
	// ⭐ AND A RECORD IS BUILT OF THE COLUMNS THAT ANSWER SOMEBODY. The ones the text names (ibQueryReadColumns), and
	// the ones the reading itself goes by: the recorder and the line a summed row comes back to, the dimensions it
	// narrows every table with, the fields the schedule is linked through, the bounds of the periods it sums. A
	// register carries its figures and its attributes beside those, and making a value of each for 86 280 records was
	// 10 s of a 57 s reading in Debug (2026-09-17). A column nobody reads stays out of the row it would fill.
	std::vector<bool> needed(record.size(), m_read.m_all);
	{
		const auto need = [&needed, &placeOf, &record](const ibValueMetaObjectAttributeBase* field) {
			const size_t at = field != nullptr ? placeOf(field) : record.size();
			if (at < record.size())
				needed[at] = true;
		};
		need(m_reg->GetRegisterRecorder());
		need(m_reg->GetRegisterLineNumber());
		for (const ibValueMetaObjectDimension* dimension : m_reg->GetDimensionArrayObject())
			need(dimension);
		for (const auto& link : links)
			need(link.first);
		if (readsAction)
			need(m_reg->GetActionPeriod());
		if (readsActual) {
			need(m_reg->GetActionPeriodStart());
			need(m_reg->GetActionPeriodEnd());
		}
		if (readsBase && m_reg->IsUseBasePeriod()) {
			need(m_reg->GetBasePeriodStart());
			need(m_reg->GetBasePeriodEnd());
		}
		if (readsRegistration)
			need(m_reg->GetRegistrationPeriod());
		for (size_t at = 0; at < record.size(); ++at)
			if (m_read.Reads(record[at]->GetName()))
				needed[at] = true;
	}

	std::vector<std::vector<ibValue>> records;   // each in the order of ibCalcRecordAttributes
	{
		std::vector<ibQueryProjItem> proj;
		std::set<ibString> projected;
		for (size_t at = 0; at < record.size(); ++at)
			if (needed[at])
				for (const ibString& field : ColumnFieldNames(*record[at]->GetQueryColumn()))
					if (projected.insert(field).second)
						proj.push_back(ibQueryProjItem{ ibCol(r, field), field });

		ibDatabaseQueryBuilder q;
		q.From(ibScan(spec.m_records, r));
		q.Project(proj);
		q.Where(recordsWhere(narrowing, r));
		ibQueryResult rs = q.Execute();
		while (rs.Next()) {
			std::vector<ibValue> one(record.size());
			for (size_t at = 0; at < record.size(); ++at)
				if (needed[at]) {
					const std::shared_ptr<const ibBackendQueryColumn> column = record[at]->GetQueryColumn();
					column->ReadValue(column->GetPhysicalName(), metaData, one[at], rs);
				}
			records.push_back(std::move(one));
		}
	}
	if (records.empty())
		return out;

	readRecords.Pause();

	// ---- what the records share -------------------------------------------------------------------------------------
	// A DIMENSION EVERY RECORD READ HOLDS THE SAME VALUE OF narrows every table the sums read, the displacers' among
	// them: displacement and the schedule both go by equal dimensions. A condition written through a walk
	// (`Employee.Code = …`) narrows nothing by itself — the fact then walked every record of the register for one
	// employee's pieces, 28 s in Release on a 40 000-employee copy (2026-09-17). Once the records are read, what they
	// share is a plain equality the index rides.
	ibCalcNarrowing narrowed = narrowing;
	{
		std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>> shared;
		for (const ibValueMetaObjectDimension* dimension : m_reg->GetDimensionArrayObject()) {
			const size_t at = placeOf(dimension);
			if (at >= record.size())
				continue;
			const ibValue& value = records.front()[at];
			if (std::all_of(records.begin(), records.end(),
					[at, &value](const std::vector<ibValue>& rec) { return rec[at] == value; }))
				shared.emplace_back(dimension->GetQueryColumn(), value);
		}
		if (!shared.empty())
			narrowed = [narrowing, shared, metaData](const ibString& alias, bool subject) {
				ibQueryExprPtr all = narrowing ? narrowing(alias, subject) : nullptr;
				for (const auto& one : shared)
					if (const ibQueryExprPtr term = ibRegCompositeIR(one.first, metaData, one.second, ibQueryBinOp::Eq, alias))
						all = all ? ibBinOp(ibQueryBinOp::And, all, term) : term;
				return all;
			};
	}

	// ---- the sums, where the schedule is -------------------------------------------------------------------------------
	// ⭐⭐ EACH PERIOD'S SUMS COME FROM THE DATABASE, ONE ROW A RECORD. The records (or, for the actual action period,
	// the fact's pieces) are joined to the schedule by the links and by the days the period holds, grouped by the
	// record and summed there. The schedule's rows never leave the database: they used to come over whole — 6.1
	// million of them for a July of 40 000 employees, and building a value of each was most of the reading's
	// 57.6 s in Release (2026-09-17). The rule the sums keep is stated plainly in the calculation kernel
	// (ibScheduleSeries).
	readSums.Resume();
	const ibString s = ibT("s");
	// A record by its recorder and its line — by their hash and `==`, the one key policy (value.h).
	std::unordered_map<std::vector<ibValue>, std::vector<size_t>, ibValueSeqHash, ibValueSeqEqual> recordAt;
	for (size_t i = 0; i < records.size(); ++i)
		recordAt[{ records[i][recorderAt], records[i][lineAt] }].push_back(i);
	// …and the records a row read back names: one key, refilled for every row, so a lookup builds no vector of its own.
	std::vector<ibValue> atRecord(2);
	const auto recordsAt = [&recordAt, &atRecord](const ibValue& recorder, const ibValue& line) -> const std::vector<size_t>* {
		atRecord[0] = recorder;
		atRecord[1] = line;
		const auto found = recordAt.find(atRecord);
		return found != recordAt.end() ? &found->second : nullptr;
	};
	std::vector<std::vector<ibNumber>> sums(records.size(), std::vector<ibNumber>(periods.size() * resources.size()));

	const ibString scheduleDay = ibRegFieldOfRole(scheduleDate->GetQueryColumn(), ibColumnRole::Date);

	// ⭐ THE SCHEDULE'S DATE AS ITS INDEX KNOWS IT: its type tag and its value. The register's index runs over the
	// dimensions' fields in order, the date's tag before its value, so a range on the value alone is no bound —
	// every row of the key is read. The first run of these sums left the tag out and read all 153 days of an
	// employee for every record, three times over: 162 s for a July of 40 000 employees in Release, against 57.6 s
	// for bringing the rows home (2026-09-17). The tag is said the way a comparison to a value says it
	// (ibRegCompositeIR), with the earliest day any record reads as that value.
	ibDateTime earliest;
	const auto widen = [&](const ibValueMetaObjectAttributeBase* field) {
		const size_t at = placeOf(field);
		if (at >= record.size())
			return;
		for (const std::vector<ibValue>& one : records)
			if (!one[at].IsEmpty() && (earliest.IsEmpty() || one[at].GetDate() < earliest))
				earliest = one[at].GetDate();
	};
	if (readsAction)
		widen(m_reg->GetActionPeriod());
	if (readsActual)
		widen(m_reg->GetActionPeriodStart());
	if (readsRegistration)
		widen(m_reg->GetRegistrationPeriod());
	if (readsBase && m_reg->IsUseBasePeriod())
		widen(m_reg->GetBasePeriodStart());
	const ibQueryExprPtr tagged = !earliest.IsEmpty()
		? ibRegCompositeIR(scheduleDate->GetQueryColumn(), metaData, ibValue(earliest.BeginOfPeriod(ibTotalsPeriod::Day)), ibQueryBinOp::Ge, s) : nullptr;

	long sumRows = 0;
	// One period a query sums over: the days [from, next) a row of the source names.
	struct Span { ibCalcSchedulePeriod m_period; ibQueryExprPtr m_from, m_next; };
	const auto inside = [&s, &scheduleDay](const Span& span) {
		return ibBinOp(ibQueryBinOp::And,
			ibBinOp(ibQueryBinOp::Ge, ibCol(s, scheduleDay), span.m_from),
			ibBinOp(ibQueryBinOp::Lt, ibCol(s, scheduleDay), span.m_next));
	};
	const auto least = [](ibQueryExprPtr a, ibQueryExprPtr b) { return ibCase({ { ibBinOp(ibQueryBinOp::Lt, a, b), a } }, b); };
	const auto greatest = [](ibQueryExprPtr a, ibQueryExprPtr b) { return ibCase({ { ibBinOp(ibQueryBinOp::Gt, a, b), a } }, b); };

	// ⭐ ALL THE PERIODS OF A ROW IN ONE PASS: the schedule rows from the earliest day any of them holds to the last,
	// read once, and each period's sum taken out of them by a CASE. A salary's action, base and registration periods
	// are one month: read three times, its 31 days were 93 (the three queries took 41 s of 89 in Debug on a July of
	// 40 000 employees, 2026-09-17).
	//
	// ⭐⭐ …AND ONE QUESTION IS ASKED ONCE. What the schedule answers depends on the KEY and the DAYS, never on which
	// record is asking: an employee's salary and his bonus are in force over the same July, and the sum of his hours
	// over it is one number. So a pass may be grouped by the key the schedule answers by — the links and the period's
	// own bounds — instead of by the record, with the records that asked the same question folded into one row before
	// the schedule is opened at all (`fold`, `by`, `whom`). On a July of 40 000 employees the 86 280 records ask
	// 46 240 distinct questions about their action period (2026-09-17). A pass over the PIECES is grouped by the
	// record: a piece belongs to its record, and two records with the same pieces are not the same question — asking
	// the walk twice would cost more than it saves.
	const auto sumOver = [&](ibQueryRelPtr source, const ibString& alias, ibQueryExprPtr where, const std::vector<Span>& spans,
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& by, bool fold,
			const std::function<const std::vector<size_t>*(const std::vector<ibValue>&)>& whom) {
		if (spans.empty() || by.empty() || std::find(by.begin(), by.end(), nullptr) != by.end())
			return;
		// Timed on its own: the two passes read different tables over different days, and which of them a month
		// costs is not something to guess at (2026-09-17).
		ibJournalStopwatch pass;
		pass.Resume();
		long passRows = 0;
		// the links first and the date's tag, then its range — the order of the schedule register's index
		ibQueryExprPtr on;
		for (const auto& link : links)
			if (const ibQueryExprPtr same = ibRegSameValueIR(link.first->GetQueryColumn(), alias, link.second->GetQueryColumn(), s))
				on = on ? ibBinOp(ibQueryBinOp::And, on, same) : same;
		if (tagged)
			on = on ? ibBinOp(ibQueryBinOp::And, on, tagged) : tagged;
		Span covered = spans.front();
		for (size_t i = 1; i < spans.size(); ++i) {
			covered.m_from = least(covered.m_from, spans[i].m_from);
			covered.m_next = greatest(covered.m_next, spans[i].m_next);
		}
		on = on ? ibBinOp(ibQueryBinOp::And, on, inside(covered)) : inside(covered);

		// the fields the key is made of, once each — what the pass is grouped by, and what it is read back through
		std::vector<ibQueryProjItem> proj;
		std::set<ibString> projected;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : by)
			for (const ibString& field : ColumnFieldNames(*column))
				if (projected.insert(field).second)
					proj.push_back(ibQueryProjItem{ ibCol(alias, field), field });

		std::vector<ibQueryExprPtr> keys;
		for (const ibQueryProjItem& item : proj)
			keys.push_back(item.m_expr);

		// FOLDED FIRST, where the key is the schedule's own: the records that ask the same question become one row
		// before the join, under the same alias, so every expression built over them reads the same.
		if (fold) {
			source = ibSubquery(ibAggregate(where ? ibFilter(std::move(source), where) : std::move(source), proj, keys), alias);
			where = nullptr;
		}

		ibDatabaseQueryBuilder q;
		q.From(std::move(source));
		q.Join(ibScan(schedule->GetPhysicalTableName(), s), on);
		if (where)
			q.Where(where);
		for (const ibQueryExprPtr& key : keys)
			q.GroupBy(key);
		const auto nameOf = [](size_t span, size_t k) { return ibString::Format(ibT("ib_sum%zu_%zu"), span, k); };
		for (size_t i = 0; i < spans.size(); ++i)
			for (size_t k = 0; k < resources.size(); ++k) {
				const ibQueryExprPtr value = ibCol(s, ibRegValueField(resources[k]));
				proj.push_back(ibQueryProjItem{ ibFunc(ibT("SUM"), { spans.size() == 1 ? value : ibCase({ { inside(spans[i]), value } }) }), nameOf(i, k) });
			}
		q.Project(proj);
		ibQueryResult rs = q.Execute();
		while (rs.Next()) {
			++sumRows;
			++passRows;
			std::vector<ibValue> key;
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : by) {
				ibValue value;
				column->ReadValue(column->GetPhysicalName(), metaData, value, rs);
				key.push_back(value);
			}
			const std::vector<size_t>* mine = whom(key);
			if (mine == nullptr)
				continue;
			for (size_t i = 0; i < spans.size(); ++i) {
				const size_t slot = std::find(periods.begin(), periods.end(), spans[i].m_period) - periods.begin();
				if (slot >= periods.size())
					continue;
				for (size_t k = 0; k < resources.size(); ++k) {
					const ibNumber sum = rs.GetResultNumber(nameOf(i, k));
					for (const size_t at : *mine)
						sums[at][slot * resources.size() + k] += sum;
				}
			}
		}
		pass.Pause();
		ibString over;
		for (const Span& span : spans)
			over += (over.IsEmpty() ? ibString() : ibString(ibT(" + "))) + ibCalcSchedulePeriodName(span.m_period);
		ibJournalInfo(ibT("query.road"), ibT("ScheduleData of %s: %s summed over %s in %lld ms, %ld row(s)"),
			m_reg->GetName(), alias == r ? ibT("the records") : ibT("the pieces"), over, pass.Ms(), passRows);
	};

	const std::shared_ptr<const ibBackendQueryColumn> recorderColumn = m_reg->GetRegisterRecorder()->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> lineColumn = m_reg->GetRegisterLineNumber()->GetQueryColumn();

	// ⭐⭐ WHICH RECORDS CAN LOSE A DAY — the ones a displacer MEETS (MeetsDisplacer), asked of the database once, by
	// the record's own key. Every other record keeps its own days whole, so its actual action period is the sum
	// over them and displacement has nothing to work out for it. A payroll registers a salary for every
	// employee and a leave for a few: of a July's 86 280 records on a 40 000-employee copy, some six thousand meet
	// anything at all, and asking the walk about the rest was the largest part of the reading (2026-09-17).
	// Asked BEFORE the sums, because it also says which records the pass below may leave out.
	std::vector<bool> meets(records.size(), false);
	bool anyMeets = false;
	long metRows = 0;
	if (!resources.empty() && readsActual) {
		if (const ibQueryExprPtr met = MeetsDisplacer(spec, narrowed, r)) {
			ibJournalStopwatch asking;
			asking.Resume();
			ibDatabaseQueryBuilder q;
			q.From(ibScan(spec.m_records, r));
			std::vector<ibQueryProjItem> proj;
			std::set<ibString> projected;
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : { recorderColumn, lineColumn })
				for (const ibString& field : ColumnFieldNames(*column))
					if (projected.insert(field).second)
						proj.push_back(ibQueryProjItem{ ibCol(r, field), field });
			q.Project(proj);
			q.Where(ibBinOp(ibQueryBinOp::And, recordsWhere(narrowed, r), met));
			ibQueryResult rs = q.Execute();
			while (rs.Next()) {
				ibValue recorder, line;
				recorderColumn->ReadValue(recorderColumn->GetPhysicalName(), metaData, recorder, rs);
				lineColumn->ReadValue(lineColumn->GetPhysicalName(), metaData, line, rs);
				if (const std::vector<size_t>* const named = recordsAt(recorder, line))
					for (const size_t at : *named) {
						meets[at] = true;
						anyMeets = true;
					}
				++metRows;
			}
			asking.Pause();
			ibJournalInfo(ibT("query.road"), ibT("ScheduleData of %s: %ld record(s) meet a displacer, asked in %lld ms"),
				m_reg->GetName(), metRows, asking.Ms());
		}
	}

	if (!resources.empty() && !asked.empty()) {
		// over the month the record is for, its own days, its base period, the whole of the period it is registered in —
		// one pass, and only over the periods the query reads. Its own days are what is worked where nothing displaces it.
		const auto wholePeriod = [this](const ibQueryExprPtr& first) { return ibDateAdd(first, m_reg->GetPeriodicityUnit(), Int(1)); };
		std::vector<Span> own;
		if (readsAction) {
			const ibQueryExprPtr month = ibCol(r, ibRegFieldOfRole(m_reg->GetActionPeriod()->GetQueryColumn(), ibColumnRole::Date));
			own.push_back({ ibCalcSchedulePeriod_Action, month, wholePeriod(month) });
		}
		if (readsActual)
			own.push_back({ ibCalcSchedulePeriod_ActualAction, ibCol(r, spec.m_start), DayAfter(ibCol(r, spec.m_end)) });
		if (readsBase && m_reg->IsUseBasePeriod())
			own.push_back({ ibCalcSchedulePeriod_Base,
				ibCol(r, ibRegFieldOfRole(m_reg->GetBasePeriodStart()->GetQueryColumn(), ibColumnRole::Date)),
				DayAfter(ibCol(r, ibRegFieldOfRole(m_reg->GetBasePeriodEnd()->GetQueryColumn(), ibColumnRole::Date))) });
		if (readsRegistration)
			own.push_back({ ibCalcSchedulePeriod_Registration, ibCol(r, spec.m_period), wholePeriod(ibCol(r, spec.m_period)) });

		// ⭐ …AND ITS OWN DAYS ARE SUMMED ONLY WHERE THEY ARE SOMEBODY'S ANSWER. When this pass carries nothing else, a
		// record a displacer meets gets its sum from its pieces below — summing its own days here would read them of the
		// schedule for it and throw the answer away.
		ibQueryExprPtr where = recordsWhere(narrowed, r);
		if (own.size() == 1 && own.front().m_period == ibCalcSchedulePeriod_ActualAction)
			if (const ibQueryExprPtr met = MeetsDisplacer(spec, narrowed, r))
				where = ibBinOp(ibQueryBinOp::And, where, ibNot(met));

		// The question the schedule is asked: the links, and the bounds of every period in this pass. Records that
		// hold the same values in all of them ask it once, and the answer is theirs together.
		std::vector<const ibValueMetaObjectAttributeBase*> question;
		for (const auto& link : links)
			question.push_back(link.first);
		for (const Span& span : own) {
			if (span.m_period == ibCalcSchedulePeriod_Action)
				question.push_back(m_reg->GetActionPeriod());
			else if (span.m_period == ibCalcSchedulePeriod_ActualAction) {
				question.push_back(m_reg->GetActionPeriodStart());
				question.push_back(m_reg->GetActionPeriodEnd());
			}
			else if (span.m_period == ibCalcSchedulePeriod_Base) {
				question.push_back(m_reg->GetBasePeriodStart());
				question.push_back(m_reg->GetBasePeriodEnd());
			}
			else
				question.push_back(m_reg->GetRegistrationPeriod());
		}
		// A field of the question the record does not carry leaves the pass grouped by the record, as it always was.
		const bool answerable = !question.empty() && std::none_of(question.begin(), question.end(),
			[&placeOf, &record](const ibValueMetaObjectAttributeBase* field) { return field == nullptr || placeOf(field) >= record.size(); });
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> by;
		std::unordered_map<std::vector<ibValue>, std::vector<size_t>, ibValueSeqHash, ibValueSeqEqual> askedBy;   // the records behind one question
		if (answerable) {
			for (const ibValueMetaObjectAttributeBase* field : question)
				by.push_back(field->GetQueryColumn());
			for (size_t i = 0; i < records.size(); ++i) {
				std::vector<ibValue> key;
				for (const ibValueMetaObjectAttributeBase* field : question)
					key.push_back(records[i][placeOf(field)]);
				askedBy[key].push_back(i);
			}
		}
		else
			by = { recorderColumn, lineColumn };

		sumOver(ibScan(spec.m_records, r), r, where, own, by, answerable,
			[&askedBy, &recordsAt, answerable](const std::vector<ibValue>& key) -> const std::vector<size_t>* {
				if (answerable) {
					const auto found = askedBy.find(key);
					return found != askedBy.end() ? &found->second : nullptr;
				}
				return key.size() > 1 ? recordsAt(key[0], key[1]) : nullptr;
			});
	}

	// ---- and what displacement leaves of the action period ---------------------------------------------------------
	// Only where the actual action period is read: it is the one sum displacement has anything to do with, and it
	// costs a walk over the register (ibCalcFactRelation).
	if (!resources.empty() && readsActual) {
		// A record a displacer meets keeps its pieces, not its own days, which the pass above may have summed for it.
		const size_t actualSlot = std::find(periods.begin(), periods.end(), ibCalcSchedulePeriod_ActualAction) - periods.begin();
		for (size_t i = 0; i < records.size(); ++i)
			if (meets[i])
				for (size_t k = 0; k < resources.size(); ++k)
					sums[i][actualSlot * resources.size() + k] = ibNumber(0);

		// over the pieces displacement leaves — the fact's own relation, read through the fact's columns: it carries
		// each field the way the fact publishes it, which is not the way the register's table stores it. Asked about
		// the records a displacer meets, and no others — the same condition the sums above were dropped by, so the two
		// cannot come to different answers about one record.
		const std::shared_ptr<const ibBackendQueryable> factSurface = m_reg->GetFactSurface();
		if (anyMeets && factSurface != nullptr) {
			const ibCalcNarrowing byMeeting = [narrowed, spec](const ibString& alias, bool subject) {
				ibQueryExprPtr all = narrowed ? narrowed(alias, subject) : nullptr;
				if (!subject)
					return all;
				const ibQueryExprPtr met = MeetsDisplacer(spec, narrowed, alias);
				return met ? (all ? ibBinOp(ibQueryBinOp::And, all, met) : met) : all;
			};
			if (const ibQueryRelPtr fact = ibCalcFactRelation(spec, byMeeting))
				sumOver(ibSubquery(fact, ibT("v")), ibT("v"), nullptr,
					{ { ibCalcSchedulePeriod_ActualAction, ibCol(ibT("v"), spec.m_start), DayAfter(ibCol(ibT("v"), spec.m_end)) } },
					{ factSurface->ResolveColumnByName(m_reg->GetRegisterRecorder()->GetName()),
					  factSurface->ResolveColumnByName(m_reg->GetRegisterLineNumber()->GetName()) },
					/*fold*/ false,
					[&recordsAt](const std::vector<ibValue>& key) -> const std::vector<size_t>* {
						return key.size() > 1 ? recordsAt(key[0], key[1]) : nullptr;
					});
		}
	}

	readSums.Pause();

	// ---- one row a record ----------------------------------------------------------------------------------------
	// The sums that were asked for, by the ids their columns carry; a sum nobody asked for was not computed and its
	// cell is not filled either.
	std::vector<std::pair<size_t, ibQueryId>> filled;   // where in `sums`, and which column it is
	for (size_t k = 0; k < resources.size(); ++k)
		for (size_t p = 0; p < periods.size(); ++p)
			if (std::find(asked.begin(), asked.end(), resources[k]->GetName() + ibCalcSchedulePeriodName(periods[p])) != asked.end())
				filled.emplace_back(p * resources.size() + k, ibRegDerivedColumnId(resources[k]->GetColumnId(), periods[p]));

	// The ids a row lands under are the same for every row; one buffer serves them all, laid down whole (AppendRow,
	// #646) — the sums are numbered below the record's own columns, and set cell by cell each went in ahead of them.
	std::vector<ibQueryId> ids;
	for (size_t a = 0; a < record.size(); ++a)
		if (needed[a])
			ids.push_back(record[a]->GetColumnId());
	for (const std::pair<size_t, ibQueryId>& cell : filled)
		ids.push_back(cell.second);
	std::vector<ibValue> cells;
	cells.reserve(ids.size());

	lay.Resume();
	for (size_t i = 0; i < records.size(); ++i) {
		const std::vector<ibValue>& one = records[i];
		cells.clear();
		for (size_t a = 0; a < record.size(); ++a)
			if (needed[a])
				cells.push_back(one[a]);
		for (const std::pair<size_t, ibQueryId>& cell : filled)
			cells.emplace_back(sums[i][cell.first]);
		out.AppendRow(ids, cells);
	}
	lay.Pause();
	ibJournalInfo(ibT("query.road"), ibT("ScheduleData of %s: %zu record(s) read in %lld ms, %zu of %zu sum column(s) asked for, ")
		ibT("%ld sum row(s) from the database in %lld ms, laid out in %lld ms"),
		m_reg->GetName(), records.size(), readRecords.Ms(), asked.size(), resources.size() * periods.size(),
		sumRows, readSums.Ms(), lay.Ms());
	return out;
}

ibString ibCalcScheduleDataSourceDescriptor::GetNamespace() const
{
	return ibValue::GetNameObjectFromId(m_meta->GetClassType());
}

ibString ibCalcScheduleDataSourceDescriptor::GetName() const
{
	return m_meta->GetName() + ibT(".") + ibCalcScheduleDataName;
}

std::shared_ptr<const ibBackendQueryable> ibCalcScheduleDataSourceDescriptor::GetOwnerQueryable() const
{
	return m_meta->GetQueryable();
}

// What a condition is resolved against: the surface the reading publishes.
std::shared_ptr<const ibBackendQueryable> ibCalcScheduleDataSourceDescriptor::GetConditionScope() const
{
	return m_meta != nullptr ? m_meta->GetScheduleDataSurface() : nullptr;
}

// Where the records keep action periods and a schedule is bound — the days and what they are counted against: this
// call's own reading, held by the asker (queryableFactory.h). ⚠ WHICH SUMS ARE READ IS PART OF IT — the rows carry
// them, so the reading is handed what the query reads (ibCalcScheduleAskedSums).
std::shared_ptr<const ibBackendQueryable> ibCalcScheduleDataSourceDescriptor::CreateQueryable(ibValue** paParams, long lSizeArray,
	const std::vector<ibQueryPredicatePtr>& conditions, const ibQueryReadColumns& read)
{
	if (!m_meta->IsUseActionPeriod() || !m_meta->GetScheduleDesc().IsOk())
		return nullptr;
	return std::make_shared<ibCalcScheduleDataQueryable>(m_meta,
		ibRegArg(paParams, lSizeArray, ibCalcViewArg::Period),
		ibRegArg(paParams, lSizeArray, ibCalcViewArg::BeginOfActionPeriod), ibRegArg(paParams, lSizeArray, ibCalcViewArg::EndOfActionPeriod),
		ibRegConsumedCondition(conditions, ibCalcViewArg::Condition), read);
}

// THE FACT'S FOUR ARGUMENTS (ibCalcFactSourceDescriptor::DescribeParameters): as of which registration period, for
// which days of action, then the condition — `ScheduleData(&Month, &Start, &End, Employee = &Employee)`.
void ibCalcScheduleDataSourceDescriptor::DescribeParameters(std::vector<ibQuerySourceParameter>& out) const
{
	const auto time = [&out](const ibChar* name, const ibValueMetaObjectAttributeBase* typedBy, const ibString& description) {
		ibQuerySourceParameter parameter;
		parameter.m_name = name;
		parameter.m_description = description;
		if (typedBy != nullptr)
			parameter.m_type = typedBy->GetTypeDesc();
		out.push_back(parameter);
	};
	time(ibT("Period"), m_meta != nullptr ? m_meta->GetRegistrationPeriod() : nullptr,
		_("AS OF WHICH REGISTRATION PERIOD - a moment: the records registered up to the end of the period it falls in, "
		  "in the register's periodicity, and the displacement as it stood then. Left out, every period is read."));
	time(ibT("BeginOfActionPeriod"), m_meta != nullptr ? m_meta->GetActionPeriodStart() : nullptr,
		_("FOR WHICH DAYS OF ACTION, from - the records in force on this day or later. Left out, from the first."));
	time(ibT("EndOfActionPeriod"), m_meta != nullptr ? m_meta->GetActionPeriodEnd() : nullptr,
		_("FOR WHICH DAYS OF ACTION, to - the records in force on this day or earlier. Left out, to the last."));
	ibAppendRegisterConditionParameter(out);
}

// What the records can be selected by inside: their own fields.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcScheduleDataSourceDescriptor::GetConditionColumns(const ibString& /*slot*/) const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	const auto append = [&out](const ibValueMetaObjectAttributeBase* field) {
		if (field != nullptr)
			out.push_back(field->GetQueryColumn());
	};
	for (const ibValueMetaObjectDimension* dimension : m_meta->GetDimensionArrayObject())
		append(dimension);
	append(m_meta->GetCalculationType());
	append(m_meta->GetActionPeriod());
	append(m_meta->GetRegisterRecorder());
	for (const ibValueMetaObjectAttributeBase* attribute : m_meta->GetAttributeArrayObject())
		append(attribute);
	return out;
}

// What the schedule's surface publishes (ibCalcSurfaceColumns) — a record's columns and its sums alike.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibCalcScheduleDataSourceDescriptor::GetQueryColumns(const std::vector<ibValue>& /*args*/) const
{
	return ibCalcSurfaceColumns(m_meta->GetScheduleDataSurface());
}
