////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : accounting register - the five readings and their virtual tables
////////////////////////////////////////////////////////////////////////////
//
// ONE PLACE FOR THE READINGS. Balance, Turnovers, DrCrTurnovers, BalanceAndTurnovers and
// RecordsWithAccountDimensions are one register read five ways: each is a clean function ON THE
// METAOBJECT (its own aggregate knowledge) plus a light companion queryable that publishes it to L3.
// The manager holds no reading of its own — it calls these and dresses the rows for a script
// (accountingRegisterManager_impl.cpp), exactly as the accumulation register does.
//
// ⚠ WHERE THESE READ IS DECIDED PER PASS, NOT ONCE. The totals bundle exists (two guarded
// accumulations, one per side — accountingRegisterMetadataSchema.cpp), so a reading takes the
// trigger-maintained TURNOVERS VIEW when the driver can maintain one (HasMaterializedViews) and the
// MOVEMENTS when it cannot. It takes the movements as well whenever the question is one a total
// cannot answer by construction: a filter on the OPPOSITE account of a correspondence line (a totals
// row is keyed by ONE account and the other was never stored beside it), and any fold FINER than the
// stored grain of a day — an hour, a recorder, a line. Answering those from the totals would mean
// ignoring the filter or replying at the wrong granularity, both of which produce a plausible wrong
// number rather than an error. Both surfaces publish the same columns under the same metaIds, so
// nothing above the reading learns which one answered.
//
// ⚠ AND THERE IS NO PARITY CHECK — deliberately, not pending. Nothing here re-aggregates the
// movements to see whether the stored figures agree: the delta runs in the trigger, in the SAME
// transaction as the movement it accumulates, so the two cannot part by themselves. Materialising the
// figures was done exactly to stop watching them, and a routine that keeps re-asking whether the write
// did what the write is defined to do puts the surveillance back and calls it safety. What CAN part
// them is a write that reached the movements without the trigger — a restore, a bulk load, direct SQL
// — and that is an event with a repair of its own (ibDerivedState::Regenerate), not a reason to stand
// a check beside every read.
//
// ⭐ ALL FIVE READINGS override GetSourceRelation and fill the neighbour's read spec, so an aggregation
// runs on the server whenever that call's own gates (CanReadOnServer) say the stored surface can hold
// every question in it. The RAM road stays for the rest — a driver with no materialised views, a
// breakdown asked for BY KIND, an account IN HIERARCHY, a condition on an account dimension, a fold
// finer than the stored grain — and where it stands on the totals it reads them THE SAME WAY: the rows
// as they stand, cut over the units the totals keep (SideRead → RenderMaterializedRead), the grain rule
// said once, in the shared ibRegFillArmCut. It cut the view's two arms with predicates of its own until
// 2026-11-16, and a balance read every day of the register's life where the totals keep the years.
//
// ⛔ AND THE SUBTREE WALK IS NOT HERE ANY MORE. «In hierarchy» is a word of the LANGUAGE now
// (`Account IN HIERARCHY (&Accounts)`), and the walk that resolves it — plus the map saying which
// named account a subordinate's rows are reported UNDER — is ibQueryHierarchyScope
// (query/queryHierarchy.h). It never knew what an account was: it asks the COLUMN, through the
// provider, which is why it could leave — and reads the chart's parent map in ONE query where this
// file used to spend one per node.
//
// ⛔ WHAT IS NOT HERE ANY MORE: raw L1 SQL. The four aggregates used to be built as concatenated
// strings with hand-bound parameters, and the execution half of every one of them sat under `#if 0`
// — SQL composed, never run, an empty table returned and nothing said. That path bypassed the access
// policy, the dialect layer and paging, and met a live hazard on PostgreSQL besides. It is deleted
// rather than revived (arc §6, step 5).

#include "accountingRegister.h"
#include "chartOfAccounts.h"
#include "reference/reference.h"                                   // ibValueReferenceDataObject — reading what an ACCOUNT declares

#include "backend/query/dataQueryBuilder.h"                        // L3 door — From(source).Select() / SelectAggregate()
#include "backend/databaseLayer/databaseMaterializeBuilder.h"       // L2-2 — RenderMaterializedRead: the READ side of the materialised surface
#include "backend/query/queryRamTable.h"                           // FoldBalancesForward — the running step, shared with the accumulation register
#include "core/query/queryAST.h"                                // ibQueryDimUnfold — «in» / «in hierarchy» / «hierarchy only», the language's own three words
#include "backend/query/queryHierarchy.h"                          // ibQueryHierarchyScope — the operator that resolves those three words into values
#include "backend/query/queryException.h"                          // a breakdown field the register does not have; a condition a reading cannot hold
#include "backend/databaseLayer/databaseLayer.h"                   // ibDateTime::BeginOfPeriod / BeginOfNextPeriod (fdatetime.h) — the GRAIN, in RAM terms
#include "backend/system/value/valueArray.h"                        // ibValueArray — a requested breakdown may be a LIST
#include "backend/system/value/valueType.h"                         // ibValueTypeDescription::AdjustValue — a column's typed empty
#include "backend/metaData.h"                                       // ibMetaData whole — AdjustValue(…, metaData) must see it is no ibValue
#include "backend/query/provider/database/registerQueryLowering.h"  // ibRegFieldsOf / ibRegBound / ibRegFold / ibRegFillArmCut
#include "backend/metaCollection/resource/metaResourceObject.h"     // IsBalanceResource — one value for the entry, or one per side
#include "backend/metaCollection/accountingKind/metaAccountingKindObject.h"   // the chart's flag a figure is kept under
#include "backend/appData.h"
#include "backend/session/session.h"

#include <algorithm>
#include <functional>      // ConditionOnPass — the test rebuilt over whichever column a pass reads
#include <unordered_map>   // value-keyed indexes — see ibValueHash / ibValueSeqHash (value.h)
#include <unordered_set>
#include <set>
#include <span>

// ============================================================================
// The requested breakdown — one kind, a LIST of them, or nothing at all
// ============================================================================

// ⭐⭐ THE ORDER IS THE CALLER'S, AND THAT IS THE WHOLE MECHANISM. A reader asks for a breakdown by
// contract and counterparty, in that order, and gets column 1 = contract, column 2 = counterparty —
// whichever slot each one occupies on each account. The order in an account's kinds table is DATA;
// the requested order is the reader's; the engine reconciles them, and it can only do so because each
// stored row says what kind its value was filed under.
//
// ⚠ NOTHING ASKED FOR IS NOT AN EMPTY LIST. It means "as the ACCOUNT declares them" — the slots are
// then reported as they stand, which IS the account's own order, and an account using fewer kinds
// than the register has slots simply leaves the tail columns empty. That is the default a person
// expects from a movements-shaped reading, and it costs no CASE at all.
std::vector<ibValue> ibAcctReadKinds(const ibValue& given)
{
	std::vector<ibValue> kinds;

	ibValueArray* array = nullptr;
	if (given.ConvertToValue(array) && array != nullptr) {
		for (unsigned int idx = 0; idx < array->Count(); idx++) {
			ibValue element;
			if (array->GetAt(ibValue(idx), element) && !element.IsEmpty())
				kinds.push_back(element);
		}
		return kinds;
	}

	if (!given.IsEmpty())
		kinds.push_back(given);
	return kinds;
}

ibString ibValueMetaObjectAccountingRegister::AccountDimensionColumnName(const ibString& sidePrefix, unsigned int no)
{
	return ibString::Format(ibT("AccountDimension%s%u"), sidePrefix, no);
}

// The KIND half of the same pair, spelled through the same door — the slot creator used to format
// this string itself, so "the name of slot N on side S" had two authorities that only happened to
// agree.
ibString ibValueMetaObjectAccountingRegister::AccountDimensionKindColumnName(const ibString& sidePrefix, unsigned int no)
{
	return AccountDimensionColumnName(sidePrefix, no) + ibT("Kind");
}

namespace {

// Does a ROW of this reading name two accounts? Only the correspondence matrix and the movements
// listing do. A balance or a turnover reports ONE account per row — its debit and credit figures side
// by side — even in a correspondence register, because that is what the question asks.

bool PairedRow(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape)
{
	return shape == ibAcctShape::DrCrTurnovers
		|| (shape == ibAcctShape::Records && reg != nullptr && reg->IsCorrespondence());
}

// The side prefix a column carries — and it is decided by the READING, not by the register's mode.
// Where a row is about one account there is no side to tell apart, so `AccountDimension1` says all
// there is to say; where a row is a pair, `AccountDimensionDr1` / `AccountDimensionCr1` do.
ibString SidePrefix(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape, bool creditSide)
{
	if (!PairedRow(reg, shape))
		return ibEmptyString;
	return creditSide ? ibT("Cr") : ibT("Dr");
}

// …and the name the ACCOUNT is published under, by the same rule. A row about one account calls it
// `Account` — the reference's Balance table has an Account, not a debit Account — even in a correspondence register,
// whose movements call the same attribute `AccountDr`; a paired row keeps `AccountDr` beside `AccountCr`.
ibString PublishedAccountName(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape)
{
	const ibValueMetaObjectAttributeBase* account = reg != nullptr ? reg->GetRegisterAccount() : nullptr;
	if (account == nullptr)
		return ibString();
	return PairedRow(reg, shape) ? account->GetName()
	                             : ibValueMetaObjectAccountingRegister::AccountColumnName(ibEmptyString);
}

// How many breakdown columns a side reports: what was asked for, or what the register HAS — and never
// more than it has. A kind asked for past the last slot has no field to be read from; the call door
// refuses it by name (ibAcctParseCall), and the shape a call-less catalogue builds stops at the slots.
unsigned int BreakdownWidth(const ibValueMetaObjectAccountingRegister* reg, const std::vector<ibValue>& kinds)
{
	const unsigned int slots = reg->GetAccountDimensionCount();
	return kinds.empty() ? slots : std::min(slots, static_cast<unsigned int>(kinds.size()));
}

// ⭐⭐ THE SAME ATTRIBUTE, ON WHICHEVER SURFACE THIS READING STANDS.
//
// A reading runs either over the MOVEMENTS (where an attribute IS the column) or over the totals VIEW
// (where the same attribute is published under its own name and metaId — deliberately, so the view is
// interchangeable with the register as a source rather than a parallel vocabulary). Asking the source
// by name is what makes one body of code serve both, and it is why the view was built to keep those
// ids in the first place.
std::shared_ptr<const ibBackendQueryColumn> ColumnOn(const std::shared_ptr<const ibBackendQueryable>& source, const ibValueMetaObjectAttributeBase* attribute)
{
	if (source == nullptr || attribute == nullptr)
		return nullptr;
	std::shared_ptr<const ibBackendQueryColumn> here = source->ResolveColumnByName(attribute->GetName());
	// …and the attribute's own face when this source does not name it — an attribute HOLDS a query
	// column rather than being one (docs/private/ownership-authority.md).
	return here != nullptr ? here : attribute->GetQueryColumn();
}

// ⭐ THE SAME, ASKED WITH A COLUMN IN HAND. A field kept per side is not reached through its attribute
// — the attribute has two columns and this caller already holds the one it means.
std::shared_ptr<const ibBackendQueryColumn> ColumnOn(const std::shared_ptr<const ibBackendQueryable>& source, const std::shared_ptr<const ibBackendQueryColumn>& column)
{
	if (source == nullptr || column == nullptr)
		return nullptr;
	std::shared_ptr<const ibBackendQueryColumn> here = source->ResolveColumnByName(column->GetName());
	return here != nullptr ? here : column;
}

// ⭐⭐ ONE BREAKDOWN COLUMN — where its value comes from, and how it is read back.
//
// Two roads, and which one is taken is decided by whether the caller named a kind:
//
//   nothing asked for   the slot AS IT STANDS. An ordinary column of the movements table, grouped and
//                       read like any other — no expression, no spread, nothing to reassemble.
//   a kind asked for    a CASE over EVERY slot, selecting the one whose Kind column matches. Written
//                       once per physical field and projected under one prefix, because the value is
//                       a composite (a type tag plus one field per admissible type of the contour)
//                       and a single-field CASE would carry the tag and lose the value.
struct ibAcctBreakdownColumn
{
	ibString                                    m_alias;             // AccountDimension[Dr|Cr]<no>

	// ⭐⭐ THE DECLARATION AND THE COLUMN ARE TWO DIFFERENT THINGS, and this file needs both.
	//
	// The DECLARATION is the slot's attribute. It says what the breakdown IS — its type, and the
	// physical fields the CASE spread is written over — and it is known from metadata alone, so a
	// LAYOUT can be described before any surface has been chosen.
	//
	// The COLUMN is what a row is actually read BY, and it belongs to the surface this reading stands
	// on: the movements publish the attribute itself, the totals view publishes a column of its own
	// under the same name and with its own field spread. Reading a view's row by the movements'
	// attribute asks the selection for fields that are not in it — which is silent, and answers empty.
	const ibValueMetaObjectAttributeBase*       m_attribute     = nullptr;
	const ibValueMetaObjectAttributeBase*       m_kindAttribute = nullptr;
	std::shared_ptr<const ibBackendQueryColumn> m_slot;
	std::shared_ptr<const ibBackendQueryColumn> m_kindSlot;

	bool                                        m_byKind = false;    // was it selected by kind?

	// ⭐⭐ THE KIND TRAVELS WITH THE VALUE, and it has to.
	//
	// When the caller asked for a kind, the column MEANS that kind and it is known here (m_requestedKind).
	// When nobody asked, the column is a SLOT — and which kind stands in it is decided per account, so
	// after the grouping the value alone says nothing: slot 1 is a counterparty on 62 and an item on 41.
	// So the unrequested case groups by the kind column too and publishes it as `AccountDimension<i>Kind`.
	//
	// Which is exactly what the "turnovers only" flag needs to be readable at all: it is set per (account,
	// KIND), so a reading that has lost the kind cannot tell whether a balance is kept along that
	// breakdown.
	ibString                                    m_kindAlias;         // AccountDimension[Dr|Cr]<no>Kind — unrequested case
	ibValue                                     m_requestedKind;     // the kind the caller asked for, if any
};

// Does this column publish a KIND of its own? Only the unrequested case does — a column selected BY a
// kind already means it. Asked of the DECLARATION, so a layout answers it with no source in hand.
bool BreakdownCarriesKind(const ibAcctBreakdownColumn& column)
{
	return column.m_kindAttribute != nullptr && !column.m_byKind;
}

// Does the query read a breakdown column — its value, or the kind published beside it?
bool ReadsBreakdown(const ibQueryReadColumns& read, const ibString& alias)
{
	return read.Reads(alias) || read.Reads(alias + ibT("Kind"));
}

// ⭐⭐ THE LAYOUT OF ONE SIDE'S BREAKDOWN — the caller's order, from metadata and the call alone.
//
// Described BEFORE a surface is chosen, and that is what makes it ONE rule instead of three: the
// readings that QUERY for their rows hand it a source and go on to group and read by it, while the
// reading that ASSEMBLES its rows out of two other readings (balance-and-turnovers) needs only the
// names and asks this very function for them. Spelled a second time by hand, the two agree until the
// first column is added on one side of the file.
// `corr` — the breakdown of the CORRESPONDENT on a turnover row, published as `CorrAccountDimension<n>`.
// `read` — a column the query does not read is not in the layout; the others keep their numbers.
void DescribeBreakdown(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape, bool creditSide,
                       const std::vector<ibValue>& kinds, const ibQueryReadColumns& read,
                       std::vector<ibAcctBreakdownColumn>& out, bool corr = false)
{
	const ibString prefix = SidePrefix(reg, shape, creditSide);
	const unsigned int width = BreakdownWidth(reg, kinds);

	for (unsigned int no = 0; no < width; no++) {
		ibAcctBreakdownColumn column;
		column.m_alias = corr ? ibValueMetaObjectAccountingRegister::CorrAccountDimensionColumnName(no + 1)
		                      : ibValueMetaObjectAccountingRegister::AccountDimensionColumnName(prefix, no + 1);
		if (!ReadsBreakdown(read, column.m_alias))
			continue;

		if (kinds.empty()) {
			// The slot AS IT STANDS — and its KIND beside it, because without the kind the column is a
			// position and a position means different things on different accounts.
			column.m_attribute = reg->GetAccountDimensionSlot(creditSide, no);
			if (column.m_attribute == nullptr)
				continue;
			column.m_kindAttribute = reg->GetAccountDimensionKindSlot(creditSide, no);
			if (column.m_kindAttribute != nullptr)
				column.m_kindAlias = column.m_alias + ibT("Kind");
		}
		else {
			column.m_attribute     = reg->GetAccountDimensionSlot(creditSide, 0);
			column.m_byKind        = true;
			column.m_requestedKind = kinds[no];   // the column MEANS this kind — no second column needed
		}
		out.push_back(column);
	}
}

// The CASE for one requested kind: WHEN a slot's kind IS it, THEN that slot. `group` decides whether the
// projection is also a grouping key — a total groups by its breakdown, a movements listing merely reports it.
//
// ⭐ ONE CASE OVER THE WHOLE SLOTS, written by the provider as the spread it answers with (ExprSpreadColumn): every
// slot of a side is typed identically — that is the point of the design (they differ by the KIND standing in them,
// never by declaration) — so the arms are one shape. It was spread here by hand, field by field under `alias_TYPE`,
// and once the statement's labels became hashes (#294) that name was hashed whole while the reader asks for the
// alias's label and the field's suffix: the breakdown read empty, and the rows of a kind folded into one (#705).
void ProjectDimensionByKind(ibDataQueryBuilder& b, const ibValueMetaObjectAccountingRegister* reg,
                            const std::shared_ptr<const ibBackendQueryable>& source,
                            bool creditSide, const ibValue& kind, const ibString& alias, bool group)
{
	std::vector<std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>> cases;
	for (unsigned int idx = 0; idx < reg->GetAccountDimensionCount(); idx++) {
		// The SOURCE's columns, never the declarations: a view names its fields after its own column.
		const std::shared_ptr<const ibBackendQueryColumn> slot     = ColumnOn(source, reg->GetAccountDimensionSlot(creditSide, idx));
		const std::shared_ptr<const ibBackendQueryColumn> kindSlot = ColumnOn(source, reg->GetAccountDimensionKindSlot(creditSide, idx));
		if (slot == nullptr || kindSlot == nullptr)
			continue;

		// WHEN this slot's kind IS the requested one. The kind is a reference, so the comparison
		// spreads across its own fields on its own — the predicate takes a COLUMN and asks it.
		ibQueryCondition leaf;
		leaf.m_col   = kindSlot;
		leaf.m_op    = ibQueryFilterOp::Equal;
		leaf.m_value = kind;
		cases.push_back({ ibQueryPredicate::Leaf(leaf), ibQueryColumnExpr::Col(slot) });
	}
	if (cases.empty())
		return;

	// No ELSE: an account that does not carry this kind reports NOTHING in that column, which is
	// the truth. A zero or an empty string would be a value the row does not have.
	const ibQueryColumnExprPtr expr = ibQueryColumnExpr::Case(std::move(cases), nullptr);
	if (group)
		b.GroupByExpr(expr, alias);
	else
		b.SelectExpr(expr, alias);
}

// Every breakdown column of one side, in the caller's order: the layout above, then pointed at the
// surface this reading stands on and grouped by where the reading folds.
void AddBreakdown(ibDataQueryBuilder& b, const ibValueMetaObjectAccountingRegister* reg,
                  const std::shared_ptr<const ibBackendQueryable>& source,
                  ibAcctShape shape, bool creditSide, const std::vector<ibValue>& kinds, bool group,
                  const ibQueryReadColumns& read, std::vector<ibAcctBreakdownColumn>& out, bool corr = false)
{
	const size_t first = out.size();
	DescribeBreakdown(reg, shape, creditSide, kinds, read, out, corr);

	for (size_t idx = first; idx < out.size(); idx++) {
		ibAcctBreakdownColumn& column = out[idx];
		column.m_slot = ColumnOn(source, column.m_attribute);

		if (column.m_byKind) {
			ProjectDimensionByKind(b, reg, source, creditSide, column.m_requestedKind, column.m_alias, group);
			continue;
		}

		column.m_kindSlot = ColumnOn(source, column.m_kindAttribute);
		if (group) {
			if (column.m_kindSlot != nullptr)
				b.GroupBy(column.m_kindSlot);
			b.GroupBy(column.m_slot);
		}
	}
}

// Reading one back is the mirror of how it was written: a slot read as itself, a CASE spread
// reassembled from its fields through the codec that reads every composite column.
ibValue ReadBreakdown(ibDataQueryResult& sel, const ibAcctBreakdownColumn& column)
{
	if (column.m_slot == nullptr)
		return ibValue();
	return column.m_byKind ? sel.GetColumn(column.m_alias, column.m_slot)
	                       : sel.GetValue(column.m_slot);
}

// The kind this column's value is filed under: the one the caller asked for, or the one the row itself
// carries. Either way a reading knows it — which is what makes the per-kind flags readable.
ibValue ReadBreakdownKind(ibDataQueryResult& sel, const ibAcctBreakdownColumn& column)
{
	if (column.m_byKind)
		return column.m_requestedKind;
	if (column.m_kindSlot == nullptr)
		return ibValue();
	return sel.GetValue(column.m_kindSlot);
}

// THE KEY'S BREAKDOWN HALF, written in ONE order and read back in the same one — the names here and the
// values below. Two loops that must agree, kept adjacent: a stored kind takes a position of its own,
// a requested one does not.
void AppendBreakdownNames(const std::vector<ibAcctBreakdownColumn>& breakdown, std::vector<ibString>& out)
{
	for (const ibAcctBreakdownColumn& column : breakdown) {
		if (BreakdownCarriesKind(column))
			out.push_back(column.m_kindAlias);
		out.push_back(column.m_alias);
	}
}

void AppendBreakdownValues(ibDataQueryResult& sel, const std::vector<ibAcctBreakdownColumn>& breakdown,
                           std::vector<ibValue>& key)
{
	for (const ibAcctBreakdownColumn& column : breakdown) {
		if (BreakdownCarriesKind(column))
			key.push_back(ReadBreakdownKind(sel, column));
		key.push_back(ReadBreakdown(sel, column));
	}
}

// ============================================================================
// The rest of the WHERE — accounts, period, condition
// ============================================================================

// ⭐⭐ AN ACCOUNT NAMES ITS SUBTREE — AND THAT IS NOT AN ACCOUNTING FACT ANY MORE.
//
// "Subordinate to an account" is an ordinary parent link (a chart of accounts derives the hierarchical
// base and states an ITEM hierarchy — an account is subordinate to an ACCOUNT, not to a folder), and
// asking for 60 means asking for 60 with 60.01 and 60.02 under it. That is what a chart of accounts is
// FOR: the parent is the summary account and its children are the detail.
//
// The walk that resolves it, and the map saying which account a subordinate's rows are REPORTED under,
// were written here — and nothing in them was about accounts. They moved to the operator the language
// now spells, `ibQueryHierarchyScope` (query/queryHierarchy.h), where `Account IN HIERARCHY
// (&Accounts)` resolves through the same code, asking the COLUMN through the provider and reading the
// chart's parent map in one query rather than one per node.
// An account argument is a value, a list of them, or nothing; nothing is not a filter — it means every
// account. Each named account brings its subtree, and the whole set becomes one IN: an account is a
// REFERENCE, so the comparison spreads over its own fields, which the predicate already handles.
//
// ⚠ THE FILTER AND THE FOLD WERE ONE HERE, and that was a defect rather than a simplification: the
// argument always expanded the subtree, so "these three accounts exactly" could not be asked at all —
// and the rows still came back under the accounts that carried them, which is the half of «in
// hierarchy» that was missing. One question answered by two words that were never told apart.
ibQueryPredicatePtr AccountCondition(const std::shared_ptr<const ibBackendQueryColumn>& accountCol, const ibQueryHierarchyScope& scope)
{
	if (accountCol == nullptr || scope.IsEmpty())
		return nullptr;

	ibQueryPredicatePtr folded;
	for (const ibValue& account : scope.Accepted()) {
		ibQueryCondition leaf;
		leaf.m_col   = accountCol;
		leaf.m_op    = ibQueryFilterOp::Equal;
		leaf.m_value = account;

		const ibQueryPredicatePtr one = ibQueryPredicate::Leaf(leaf);
		folded = folded ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, folded, one) : one;
	}
	return folded;
}

// …said to a builder.
void WhereAccount(ibDataQueryBuilder& b, const std::shared_ptr<const ibBackendQueryColumn>& accountCol, const ibQueryHierarchyScope& scope)
{
	if (const ibQueryPredicatePtr accounts = AccountCondition(accountCol, scope))
		b.Where(accounts);
}

// ⭐⭐ THE ACCOUNT CONDITION, READ BACK INTO THE SCOPE IT MEANS.
//
// `AccountCondition` is a slot the source CONSUMES (queryableFactory.h): the predicate written there
// never reaches a WHERE, it arrives here — with the unfold word intact and the accounts still as
// NAMED, because that is the only form a fold can be built from. What comes out is the same
// ibQueryHierarchyScope the account ARGUMENT used to produce: which accounts are admitted, and which
// one each of them is reported under.
//
// ⚠ ONLY ACCOUNTS BELONG IN IT, and this is where that is enforced rather than merely written down.
// A leaf about anything else would be silently dropped — the slot does not reach the WHERE, so there
// is nowhere for it to be applied — and a filter that vanishes reports MORE than was asked for. The
// general `Condition` slot is the place for everything else, and the message says so.
// `published` is the column the reading publishes for this slot's account when that column is its own
// (a synthetic id — `Account` collapsed from two sides, `CorrAccount`); a condition written through the
// query names it, one built from a script's value names the attribute.
ibQueryHierarchyScope ScopeFromAccountCondition(const std::shared_ptr<const ibBackendQueryable>& source,
                                                const std::shared_ptr<const ibBackendQueryColumn>& accountCol,
                                                const ibQueryPredicatePtr& condition,
                                                const std::shared_ptr<const ibBackendQueryColumn>& published = nullptr)
{
	if (!condition || accountCol == nullptr)
		return ibQueryHierarchyScope();

	std::vector<const ibQueryCondition*> leaves;
	std::function<void(const ibQueryPredicatePtr&)> walk = [&](const ibQueryPredicatePtr& node) {
		if (!node)
			return;
		if (node->m_kind == ibQueryPredicateKind::Leaf) {
			leaves.push_back(&node->m_leaf);
			return;
		}
		// AND composes; anything else (OR, NOT, IS NULL) is a shape this slot does not admit — an
		// account condition is a list of accounts, however it was written.
		if (node->m_kind != ibQueryPredicateKind::And)
			ibBackendQuerySyntaxException::Error(
				_("the account condition takes comparisons on the account joined by AND - put anything else in Condition"));
		for (const ibQueryPredicatePtr& child : node->m_children)
			walk(child);
	};
	walk(condition);

	std::vector<ibValue>   named;
	ibQueryDimUnfold       unfold = ibQueryDimUnfold::Elements;
	for (const ibQueryCondition* leaf : leaves) {
		// By the column's ID, not its object: the condition is written against the columns the reading
		// PUBLISHES (`Account` in a balance, `AccountDr` in the matrix — ibAcctConditionScope), and the
		// condition scope is another copy of the same shape. A column that IS the attribute carries the
		// attribute's id; one the reading composes (`CorrAccount`) carries its own.
		const auto names = [&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
			return column != nullptr && leaf->m_col->GetColumnId() == column->GetColumnId();
		};
		if (leaf->m_col == nullptr || !(names(accountCol) || names(published)))
			ibBackendQuerySyntaxException::Error(
				_("the account condition may only name the account - put anything else in Condition"));
		if (leaf->m_unfold != ibQueryDimUnfold::Elements)
			unfold = leaf->m_unfold;
		if (!leaf->m_values.empty())
			named.insert(named.end(), leaf->m_values.begin(), leaf->m_values.end());
		else if (!leaf->m_value.IsEmpty())
			named.push_back(leaf->m_value);
	}

	return ibQueryHierarchyScope(source, accountCol, named, unfold);
}

// ⭐⭐ AND THE OTHER HALF OF A CONDITION: A FILTER OVER THE BREAKDOWN.
//
// A condition may name a DIMENSION (an ordinary column of the register) or an ACCOUNT DIMENSION — and
// the second is a different question entirely. There is no column called "Contractor": the value sits
// in whichever SLOT that account happens to keep contractors in, and that differs per account. So the
// filter asks the slots:
//
//     (Kind1 = <kind> AND Slot1 = <value>) OR (Kind2 = <kind> AND Slot2 = <value>) OR …
//
// Which is a plain predicate — it renders to SQL, and the reading stays on the server. The kind is the
// KEY of the entry (a reference to a characteristic, not a name), so nothing has to be looked up by
// description and two kinds that read alike cannot be confused.
//
// ⚠ A Map here is keyed by kinds and by nothing else (Max, 2026-11-16). Dimensions are named in a
// Structure, which is the other converter's whole business and is left to it; a Map key that is not a
// kind is refused — skipped, it gave the reading back unfiltered and said nothing.
// Declared here, defined below with the arm cut that shares them: composing predicates is the same
// operation whichever rule is doing the composing.
ibQueryPredicatePtr AndWith(const ibQueryPredicatePtr& a, const ibQueryPredicatePtr& b);
ibQueryPredicatePtr OrWith(const ibQueryPredicatePtr& a, const ibQueryPredicatePtr& b);

ibQueryPredicatePtr AccountDimensionCondition(const ibValueMetaObjectAccountingRegister* reg,
                                              const std::shared_ptr<const ibBackendQueryable>& source, bool creditSide,
                                              const ibValue& condition)
{
	ibValueMap* pairs = nullptr;
	if (reg == nullptr || !condition.ConvertToValue(pairs) || pairs == nullptr)
		return nullptr;

	ibValueStructure* names = nullptr;
	if (condition.ConvertToValue(names) && names != nullptr)
		return nullptr;   // a Structure is a Map by its class; what it names are dimensions

	// Every kind slot holds a kind of the one chart, so the first answers for all of them, on either side —
	// and a register that keeps no breakdown has no kind to be named by. The slot is typed only when the
	// register names its chart; until then any reference passes.
	const ibValueMetaObjectAttributeBase* const kindType = reg->GetAccountDimensionKindSlot(/*creditSide*/ false, 0);

	ibQueryPredicatePtr folded;
	for (const auto& entry : pairs->Values()) {
		if (kindType == nullptr || entry.key.IsEmpty() || entry.key.GetType() == TYPE_STRING
			|| (kindType->GetClsidCount() > 0 && !kindType->ContainType(entry.key.GetClassType())))
			ibBackendQueryNameException::Error(_("filter names '%s', which is not an account dimension kind of '%s' - a Map is "
				"keyed by the kinds, a dimension is named in a Structure"), entry.key.GetString(), reg->GetName());

		ibQueryPredicatePtr perKind;
		for (unsigned int idx = 0; idx < reg->GetAccountDimensionCount(); idx++) {
			const ibValueMetaObjectAttributeBase* kindSlot = reg->GetAccountDimensionKindSlot(creditSide, idx);
			const ibValueMetaObjectAttributeBase* slot     = reg->GetAccountDimensionSlot(creditSide, idx);
			if (kindSlot == nullptr || slot == nullptr)
				continue;

			ibQueryCondition kindLeaf;
			kindLeaf.m_col   = ColumnOn(source, kindSlot);
			kindLeaf.m_op    = ibQueryFilterOp::Equal;
			kindLeaf.m_value = entry.key;

			ibQueryCondition valueLeaf;
			valueLeaf.m_col   = ColumnOn(source, slot);
			valueLeaf.m_op    = ibQueryFilterOp::Equal;
			valueLeaf.m_value = entry.value;

			perKind = OrWith(perKind, AndWith(ibQueryPredicate::Leaf(kindLeaf), ibQueryPredicate::Leaf(valueLeaf)));
		}

		// Several breakdowns named at once narrow together — "the contractor is X AND the contract is Y".
		folded = AndWith(folded, perKind);
	}
	return folded;
}

// ⭐⭐ THE CONDITION OF A READING, ASKED OF THE SURFACE ONE PASS STANDS ON.
//
// A condition written into a virtual table's parameters is a SELECTION, made before anything is folded: the
// table arrives already narrowed (Max, 2026-09-17: "a virtual table does not pick out of a big array, it
// hands you the filtered table at once"). So it cannot stay the query's — it goes down into every pass, as
// the WHOLE tree the author wrote: NOT, OR, a walk through a reference (`NOT Account.OffBalance`), IN, IS
// NULL, REFS.
//
// What it is written against is the reading's own columns (the condition scope — ibAcctConditionScope), and
// those are not the columns a pass reads. `Account` is the debit account on one pass and the credit account
// on the other; `CorrAccount` is the opposite one; a breakdown column is a slot of the pass's side, or —
// asked BY KIND — whichever slot that kind stands in, which differs per account; a dimension kept per side
// is the side's half. So each column is found again for the pass, by its IDENTITY (the id the shape gave
// it), and the tree is rebuilt over what was found. A walk keeps its path and becomes a correlated EXISTS
// (m_asExists): a filter through a reference must never multiply a row it keeps.

// Where a column the condition names is read on one pass: one column, or — a breakdown asked for BY KIND —
// every slot of the side with its kind column beside it, because the kind stands in a different slot on
// each account.
struct ibAcctConditionColumn
{
	std::shared_ptr<const ibBackendQueryColumn> m_column;
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, std::shared_ptr<const ibBackendQueryColumn>>> m_byKind;   // (kind slot, slot)
	ibValue                     m_kind;
	// Read on the OPPOSITE side of a row about one account — the correspondent, which a stored side does
	// not carry: a pass that has to read it stands on the movements.
	bool                        m_correspondent = false;

	bool IsFound() const { return m_column != nullptr || !m_byKind.empty(); }
};

ibAcctConditionColumn ConditionColumnOn(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& source,
                                        ibAcctShape shape, bool creditSide,
                                        const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
                                        const std::shared_ptr<const ibBackendQueryColumn>& named)
{
	ibAcctConditionColumn out;
	if (reg == nullptr || source == nullptr || named == nullptr)
		return out;

	const ibQueryId id = named->GetColumnId();
	const bool paired = PairedRow(reg, shape);
	const bool bothSidesOnOneRow = shape == ibAcctShape::Records || shape == ibAcctShape::DrCrTurnovers;

	const auto is = [id](const ibValueMetaObjectAttributeBase* attribute) {
		return attribute != nullptr && id == attribute->GetColumnId();
	};
	// …or a column the shape composed over it (ibRegDerivedColumnId) — `Account` of both sides, `CorrAccount`,
	// a breakdown column, `CurrencyCorr`.
	const auto composedOver = [id](const ibValueMetaObjectAttributeBase* attribute) {
		return attribute != nullptr && id == ibRegDerivedColumnId(attribute->GetColumnId());
	};
	const auto found = [&](const std::shared_ptr<const ibBackendQueryColumn>& column, bool correspondent = false) {
		out.m_column        = column;
		out.m_correspondent = correspondent;
		return out;
	};
	const auto on = [&](const ibValueMetaObjectAttributeBase* attribute, bool correspondent = false) {
		return found(attribute != nullptr ? ColumnOn(source, attribute) : nullptr, correspondent);
	};

	// --- the accounts ---------------------------------------------------------------------------------
	const ibValueMetaObjectAttributeBase* account   = reg->GetRegisterAccount();
	const ibValueMetaObjectAttributeBase* accountCr = reg->GetRegisterAccountCr();
	const ibValueMetaObjectAttributeBase* own       = creditSide && accountCr != nullptr ? accountCr : account;
	const ibValueMetaObjectAttributeBase* opposite  = accountCr == nullptr ? nullptr : (creditSide ? account : accountCr);
	if (is(account))
		return on(paired ? account : own);
	if (composedOver(account))
		return on(own);
	if (is(accountCr))
		return on(accountCr);
	if (composedOver(accountCr))
		return on(opposite, /*correspondent*/ true);

	// --- the breakdown ----------------------------------------------------------------------------------
	for (unsigned int no = 0; no < reg->GetAccountDimensionCount(); no++) {
		for (const bool side : { false, true }) {
			const ibValueMetaObjectAttributeBase* slot = reg->GetAccountDimensionSlot(side, no);
			const ibValueMetaObjectAttributeBase* kind = reg->GetAccountDimensionKindSlot(side, no);
			const bool valueColumn = is(slot) || composedOver(slot);
			const bool kindColumn  = is(kind) || composedOver(kind);
			if (!valueColumn && !kindColumn)
				continue;

			// A paired row numbers each side's slots under that side. A row about one account numbers the
			// ACCOUNT's under the debit slots — read on this pass's own side — and its correspondent's under
			// the credit ones, read on the other.
			const bool readSide      = paired ? side : (side ? !creditSide : creditSide);
			const bool correspondent = !paired && side;
			const std::vector<ibValue>& kinds = side ? kindsCr : kindsDr;

			if (kindColumn)
				return on(reg->GetAccountDimensionKindSlot(readSide, no), correspondent);
			if (kinds.empty())
				return on(reg->GetAccountDimensionSlot(readSide, no), correspondent);
			if (no >= kinds.size())
				return out;

			out.m_kind          = kinds[no];
			out.m_correspondent = correspondent;
			for (unsigned int idx = 0; idx < reg->GetAccountDimensionCount(); idx++) {
				const ibValueMetaObjectAttributeBase* anySlot = reg->GetAccountDimensionSlot(readSide, idx);
				const ibValueMetaObjectAttributeBase* anyKind = reg->GetAccountDimensionKindSlot(readSide, idx);
				if (anySlot != nullptr && anyKind != nullptr)
					out.m_byKind.push_back({ ColumnOn(source, anyKind), ColumnOn(source, anySlot) });
			}
			return out;
		}
	}

	// --- the dimensions ---------------------------------------------------------------------------------
	for (const auto dimension : reg->GetDimensionArrayObject()) {
		if (dimension == nullptr)
			continue;
		const ibValueMetaObjectAttributeBase* debit  = reg->GetFieldSide(/*creditSide*/ false, dimension);
		const ibValueMetaObjectAttributeBase* credit = reg->GetFieldSide(/*creditSide*/ true, dimension);
		if (is(dimension))
			return bothSidesOnOneRow ? on(dimension)
			                         : found(ColumnOn(source, reg->GetRegisterDimension(creditSide, dimension)));
		if (is(debit))
			return on(debit);
		if (is(credit))
			return on(credit);
		if (composedOver(credit))
			return found(ColumnOn(source, reg->GetRegisterDimension(!creditSide, dimension)), /*correspondent*/ true);
	}

	// --- a movement line's own fields, where a row IS a line ----------------------------------------------
	// Anywhere else they are what the reading folds away (the period is its boundaries, a figure its sum), and
	// a selection by them would change the answer's meaning rather than narrow it.
	if (shape == ibAcctShape::Records)
		if (const ibValueMetaObjectAttributeBase* attribute = reg->FindAnyAttributeObjectByFilter(id))
			return on(attribute);

	return out;
}

// Does the condition name the CORRESPONDENT of a row about one account? A stored side keeps one account, so
// such a pass has to stand on the movements — the routing the correspondent account argument already takes.
bool ConditionNamesCorrespondent(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                                 const ibQueryPredicatePtr& condition)
{
	if (!condition || reg == nullptr)
		return false;
	// Every column it names, wherever it stands — a key of a semi-join, a side computed from several (the one walk,
	// ibRegConditionOnlyNames).
	bool found = false;
	ibRegConditionOnlyNames(condition, [&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
		found = found || (column != nullptr
			&& ConditionColumnOn(reg, reg->GetQueryable(), shape, false, {}, {}, column).m_correspondent);
		return true;
	});
	return found;
}

ibQueryPredicatePtr ConditionOnPass(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& source,
                                    ibAcctShape shape, bool creditSide,
                                    const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
                                    const ibQueryPredicatePtr& condition);

// A computed side of a comparison (`Quantity * Price > 100` on a listing), its columns found again for the pass.
ibQueryColumnExprPtr ConditionExprOnPass(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& source,
                                         ibAcctShape shape, bool creditSide,
                                         const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
                                         const ibQueryColumnExprPtr& expr)
{
	if (!expr)
		return expr;
	auto here = std::make_shared<ibQueryColumnExpr>(*expr);
	if (here->m_kind == ibQueryColumnExprKind::Column && here->m_col != nullptr) {
		const ibAcctConditionColumn found = ConditionColumnOn(reg, source, shape, creditSide, kindsDr, kindsCr, here->m_col);
		// ⚠ ITS FIRST FIELD: a named one is spelled after the column it was written against.
		if (!found.IsFound() || !here->m_field.IsEmpty())
			ibRegRefuseConditionColumn(here->m_col);
		// A breakdown by kind is a different slot per account — the slot standing in that kind (ProjectDimensionByKind).
		if (found.m_column == nullptr) {
			std::vector<std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>> cases;
			for (const auto& slot : found.m_byKind) {
				ibQueryCondition kindIs;
				kindIs.m_col   = slot.first;
				kindIs.m_value = found.m_kind;
				cases.push_back({ ibQueryPredicate::Leaf(kindIs), ibQueryColumnExpr::Col(slot.second) });
			}
			return ibQueryColumnExpr::Case(std::move(cases), nullptr);
		}
		here->m_col = found.m_column;
	}
	const auto again = [&](const ibQueryColumnExprPtr& e) {
		return ConditionExprOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, e);
	};
	here->m_lhs  = again(here->m_lhs);
	here->m_rhs  = again(here->m_rhs);
	here->m_else = again(here->m_else);
	for (ibQueryColumnExprPtr& arg : here->m_args)
		arg = again(arg);
	for (auto& branch : here->m_cases) {
		branch.first  = ConditionOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, branch.first);
		branch.second = again(branch.second);
	}
	return here;
}

ibQueryPredicatePtr ConditionOnPass(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& source,
                                    ibAcctShape shape, bool creditSide,
                                    const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
                                    const ibQueryPredicatePtr& condition)
{
	if (!condition || reg == nullptr || source == nullptr)
		return nullptr;

	const auto again = [&](const ibQueryPredicatePtr& child) {
		return ConditionOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, child);
	};

	// One test of one column, rebuilt over the column the pass reads — or, by kind, over each slot with its
	// kind beside it. `nullWhereAbsent`: the test is IS NULL, which an account with no such kind passes too —
	// the reading reports its column empty.
	const auto over = [&](const std::shared_ptr<const ibBackendQueryColumn>& named, bool nullWhereAbsent,
	                      const std::function<ibQueryPredicatePtr(const std::shared_ptr<const ibBackendQueryColumn>&)>& rebuild) {
		const ibAcctConditionColumn found = ConditionColumnOn(reg, source, shape, creditSide, kindsDr, kindsCr, named);
		if (!found.IsFound())
			ibRegRefuseConditionColumn(named);
		if (found.m_column != nullptr)
			return rebuild(found.m_column);

		ibQueryPredicatePtr holds, carries;
		for (const auto& slot : found.m_byKind) {
			ibQueryCondition kindIs;
			kindIs.m_col   = slot.first;
			kindIs.m_value = found.m_kind;
			const ibQueryPredicatePtr standsHere = ibQueryPredicate::Leaf(kindIs);
			carries = OrWith(carries, standsHere);
			holds   = OrWith(holds, AndWith(standsHere, rebuild(slot.second)));
		}
		return nullWhereAbsent ? OrWith(holds, ibQueryPredicate::Not(carries)) : holds;
	};

	switch (condition->m_kind) {
	case ibQueryPredicateKind::And:
	case ibQueryPredicateKind::Or: {
		ibQueryPredicatePtr folded;
		for (const ibQueryPredicatePtr& child : condition->m_children) {
			const ibQueryPredicatePtr one = again(child);
			folded = condition->m_kind == ibQueryPredicateKind::And ? AndWith(folded, one) : OrWith(folded, one);
		}
		return folded;
	}
	case ibQueryPredicateKind::Not:
		return condition->m_children.empty() ? nullptr : ibQueryPredicate::Not(again(condition->m_children.front()));

	case ibQueryPredicateKind::Leaf: {
		ibQueryCondition leaf = condition->m_leaf;
		// An EXISTS over another source — each of its keys found again for the pass, one after another.
		if (leaf.m_semiJoin) {
			const std::function<ibQueryPredicatePtr(const ibSemiJoinExists&, size_t)> overKeys = [&](const ibSemiJoinExists& semiJoin, size_t no) {
				if (no > semiJoin.m_alsoKeys.size()) {
					ibQueryCondition here = leaf;
					here.m_semiJoin = std::make_shared<ibSemiJoinExists>(semiJoin);
					return ibQueryPredicate::Leaf(here);
				}
				return over(no == 0 ? semiJoin.m_outerKey : semiJoin.m_alsoKeys[no - 1].m_outerKey, /*nullWhereAbsent*/ false,
					[&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
						ibSemiJoinExists here = semiJoin;
						(no == 0 ? here.m_outerKey : here.m_alsoKeys[no - 1].m_outerKey) = column;
						return overKeys(here, no + 1);
					});
			};
			return overKeys(*leaf.m_semiJoin, 0);
		}

		if (leaf.m_expr) {
			leaf.m_expr      = ConditionExprOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, leaf.m_expr);
			leaf.m_valueExpr = ConditionExprOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, leaf.m_valueExpr);
			return ibQueryPredicate::Leaf(leaf);
		}

		const bool walks = !leaf.m_path.empty();
		const std::shared_ptr<const ibBackendQueryColumn> head = walks ? leaf.m_path.front() : leaf.m_col;

		// ⭐ `IN HIERARCHY` HERE IS A SELECTION — the fold by it is the account argument's, which took the plain
		// account names before this (SplitAccountCondition).
		//
		// It goes down AS NAMED, one leaf per slot the kind stands in, and the side that filters the rows answers
		// it: the database has the server walk the subtree (BuildSubtreeIn — WITH RECURSIVE), in whichever table
		// each named value belongs to — an analytics slot holds references of many — so a chart or a catalog is
		// not read whole for every reading.
		if (leaf.m_unfold != ibQueryDimUnfold::Elements)
			leaf.m_op = ibQueryFilterOp::In;   // the values as named; the provider walks them, slot by slot

		return over(head, /*nullWhereAbsent*/ false, [&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
			ibQueryCondition here = leaf;
			if (walks) {
				here.m_path.front() = column;
				here.m_asExists     = true;
			}
			else {
				here.m_col = column;
			}
			return ibQueryPredicate::Leaf(here);
		});
	}

	case ibQueryPredicateKind::IsNull:
	case ibQueryPredicateKind::RefType: {
		if (condition->m_expr) {
			auto here = std::make_shared<ibQueryPredicate>(*condition);
			here->m_expr = ConditionExprOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, here->m_expr);
			return here;
		}
		const bool walks = condition->m_path.size() > 1;
		const bool isNull = condition->m_kind == ibQueryPredicateKind::IsNull && !condition->m_negated;
		return over(walks ? condition->m_path.front() : condition->m_col, isNull,
			[&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
				auto here = std::make_shared<ibQueryPredicate>(*condition);
				if (walks)
					here->m_path.front() = column;
				else
					here->m_col = column;
				return ibQueryPredicatePtr(here);
			});
	}
	}
	return nullptr;
}

// The condition, applied to one pass of a reading built through the door. `creditSide` is the pass's side;
// a reading whose row carries both sides (the matrix, a correspondence listing) passes the debit one and
// the columns name their sides themselves.
void WhereCondition(ibDataQueryBuilder& b, const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& source,
                    ibAcctShape shape, bool creditSide,
                    const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
                    const ibQueryPredicatePtr& filter)
{
	if (const ibQueryPredicatePtr here = ConditionOnPass(reg, source, shape, creditSide, kindsDr, kindsCr, filter))
		b.Where(here);
}

// ⭐ THE ACCOUNT ARGUMENT, TAKEN APART. What the reading FOLDS by is a list of accounts — `Account IN
// HIERARCHY (&A)`, `Account = &B` — and that list is only ever what the top-level AND says about the account
// itself. Everything else written into the slot (`NOT Account.OffBalance`, `Account.Code LIKE "6%"`, an OR of
// two accounts) is a SELECTION, and it joins the condition. `namesAccount` says which leaf is a plain naming
// of this slot's account.
void SplitAccountCondition(const ibQueryPredicatePtr& condition,
                           const std::function<bool(const ibQueryCondition&)>& namesAccount,
                           ibQueryPredicatePtr& accounts, ibQueryPredicatePtr& selection)
{
	if (!condition)
		return;
	if (condition->m_kind == ibQueryPredicateKind::And) {
		for (const ibQueryPredicatePtr& child : condition->m_children)
			SplitAccountCondition(child, namesAccount, accounts, selection);
		return;
	}
	if (condition->m_kind == ibQueryPredicateKind::Leaf && namesAccount(condition->m_leaf))
		accounts = AndWith(accounts, condition);
	else
		selection = AndWith(selection, condition);
}

// ⭐⭐ AN INACTIVE MOVEMENT EXISTS AND COUNTS FOR NOTHING — and a reading over the MOVEMENTS is the
// one place that has to say so out loud: ibRegWhereActive (registerQueryLowering.h), the totals' guard
// said by a reading, which the accumulation register's readings of the movements say too (#646).

// …and the totals' OTHER guard, for a pass that stands on one side: that side names an account
// (ibRegSideNamed). A stored total never took an unnamed side in; a pass over the raw movements has to leave
// it out itself — the unnamed side of an off-balance entry, or it reports under an empty account.
void WhereSideNamed(ibDataQueryBuilder& b, const std::shared_ptr<const ibBackendQueryable>& source, const ibValueMetaObjectAttributeBase* sideAccount,
                    bool onMovements)
{
	if (!onMovements || sideAccount == nullptr)
		return;
	if (std::shared_ptr<const ibBackendQueryColumn> here = ColumnOn(source, sideAccount))
		if (const ibQueryPredicatePtr named = ibRegSideNamed(here, ibValueTypeDescription::AdjustValue(here->GetTypeDesc(), sideAccount->GetMetaData())))
			b.Where(named);
}

// ⭐ A BOUNDARY IS A DATE, AND MAY NAME THE DOCUMENT AT IT. The date half is applied here; the
// document half is what separates three postings sharing one instant, and it is read from the
// movements — which is exactly where these readings stand, so it costs a comparison and not a
// mechanism.
//
// ⏳ The recorder tie-break is not applied yet: it needs the recorder's field tuple compared as an
// ordering, and this arc's first live run is about the figures. Left NAMED rather than silently
// dropped — a boundary that quietly ignores its document answers about a moment nobody asked for.
ibQueryPredicatePtr Compare(const std::shared_ptr<const ibBackendQueryColumn>& col, ibQueryFilterOp op, const ibValue& value)
{
	if (col == nullptr || value.IsEmpty())
		return nullptr;
	ibQueryCondition leaf;
	leaf.m_col   = col;
	leaf.m_op    = op;
	leaf.m_value = value;
	return ibQueryPredicate::Leaf(leaf);
}

ibQueryPredicatePtr AndWith(const ibQueryPredicatePtr& a, const ibQueryPredicatePtr& b)
{
	if (!a) return b;
	if (!b) return a;
	return ibQueryPredicate::Compose(ibQueryPredicateKind::And, a, b);
}

ibQueryPredicatePtr OrWith(const ibQueryPredicatePtr& a, const ibQueryPredicatePtr& b)
{
	if (!a) return b;
	if (!b) return a;
	return ibQueryPredicate::Compose(ibQueryPredicateKind::Or, a, b);
}

// ⭐⭐ ONE END OF AN INTERVAL, AS A MOMENT — the instant, and the document at it when the bound names one.
//
// A bound read from a point in time carries both halves (ibReadRegisterBound), and the server road compares
// them together: the instant first, the document only among the postings of that very instant
// (BoundedByMoment, databaseMaterializeBuilder.cpp). This road compared the instant alone, so "up to
// receipt No. 2" took every posting of that second — No. 3 and No. 4 with it — a plausible wrong total and
// no refusal (found 2026-09-16). The document is compared as an ORDERED value of its column, which the door
// spreads over its fields in the same order the server's tuple walks (DecomposeOrdered), so the two roads
// place a posting of that instant on the same side.
//
//   atMost      up to the bound (its upper end)      period < d   OR (period = d AND recorder <= doc)
//   !atMost     from the bound on (its lower end)    period > d   OR (period = d AND recorder >= doc)
//   excluding   the named document itself is out     the last comparison opens: <, >
ibQueryPredicatePtr MomentCondition(const std::shared_ptr<const ibBackendQueryColumn>& periodCol,
                                    const std::shared_ptr<const ibBackendQueryColumn>& recorderCol,
                                    const ibRegBound& bound, bool atMost)
{
	if (periodCol == nullptr || bound.IsEmpty())
		return nullptr;
	const ibQueryFilterOp closed = atMost ? ibQueryFilterOp::LessEqual : ibQueryFilterOp::GreaterEqual;
	const ibQueryFilterOp open   = atMost ? ibQueryFilterOp::Less      : ibQueryFilterOp::Greater;
	if (!bound.HasRecorder() || recorderCol == nullptr)
		return Compare(periodCol, bound.m_excluding ? open : closed, bound.m_date);
	return OrWith(Compare(periodCol, open, bound.m_date),
		AndWith(Compare(periodCol, ibQueryFilterOp::Equal, bound.m_date),
		        Compare(recorderCol, bound.m_excluding ? open : closed, bound.m_recorder)));
}

// ⭐⭐ ONE SIDE'S TOTALS AS A PASS READS THEM — THE SERVER ROAD'S ROWS AND CUT, NOT A SECOND ONE.
//
// A maintained total is complete only down to its grain, a DAY; what happened inside the day a reading stops in is in
// the movements and nowhere else. A pass on the totals read the dressed view and cut its two arms itself (the arm
// cuts by moment and by range) — the grain rule said a second time beside ibRegFillArmCut, and a balance read from the
// days alone: every day of the register's life, where the totals keep the years. It reads the rows the server road
// reads (ibRegFillTotalsRows), through the same renderer (RenderMaterializedRead): the years, then the quarters, months
// and days that are left, and the movements of the partial day — its selection inside every one of them, where an
// index takes it.
//
// What it hands the pass are the view's own columns, so the pass groups, breaks down and sums by them as it did; only
// the FROM is the read. The read groups by every stored field of the side — its account, each slot with its kind, its
// dimensions — and the pass folds those sums by what it was asked.
class ibAcctSideReadQueryable : public ibBackendQueryable
{
public:
	ibAcctSideReadQueryable(const std::shared_ptr<const ibBackendQueryable>& view, ibMaterializeReadSpec spec)
		: m_view(view), m_spec(std::move(spec)) {}

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override { return m_view->GetQueryColumns(); }
	bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const override { return m_view->ContainColumn(col); }
	ibString GetQueryTableName() const override { return m_view->GetQueryTableName(); }
	ibQueryRelPtr GetSourceRelation(const ibString& alias) const override { return RenderMaterializedRead(m_spec, alias); }
	const ibMetaData* GetMetaData() const override { return m_view->GetMetaData(); }

private:
	std::shared_ptr<const ibBackendQueryable> m_view;
	ibMaterializeReadSpec                     m_spec;
};

// The read one pass stands on. `spec` arrives with the interval and its cut (ibRegFillArmCut), and `when` with what a
// figure counts — the two things a balance and a turnover say differently; this adds the rows, the key, the figures
// and `selection`, asked of `view`. Null when the side keeps no rows to read: the pass reads the movements then.
std::shared_ptr<const ibBackendQueryable> SideRead(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& view,
                                                   bool creditSide, ibMaterializeReadSpec spec, ibMaterializeWhen when,
                                                   const ibQueryPredicatePtr& selection)
{
	if (view == nullptr || reg->GetRegisterPeriod() == nullptr || !ibRegFillTotalsRows(spec, reg, creditSide))
		return nullptr;
	spec.m_periodColumn = ibRegValueField(reg->GetRegisterPeriod());
	spec.m_rowsAlias    = view->GetQueryTableName() + ibT("_rows");

	// The key: every stored field of the side, under the names the view publishes them by — the pass groups by them,
	// by a CASE over the slots, or by fewer.
	const auto key = [&spec](const std::shared_ptr<const ibBackendQueryColumn>& column) {
		if (column != nullptr)
			for (const ibString& field : ColumnFieldNames(*column))
				spec.m_keyColumns.push_back(field);
	};
	key(ColumnOn(view, creditSide && reg->IsCorrespondence() ? reg->GetRegisterAccountCr() : reg->GetRegisterAccount()));
	for (unsigned int idx = 0; idx < reg->GetAccountDimensionCount(); idx++) {
		key(ColumnOn(view, reg->GetAccountDimensionKindSlot(creditSide, idx)));
		key(ColumnOn(view, reg->GetAccountDimensionSlot(creditSide, idx)));
	}
	for (const auto dimension : reg->GetDimensionArrayObject())
		if (dimension != nullptr)
			key(ColumnOn(view, reg->GetRegisterDimension(creditSide, dimension)));

	// The figures, under the field the view keeps each by — the one the pass sums. A side of a correspondence register
	// keeps its own half only.
	const auto figure = [&](const ibString& logical) {
		const ibString field = ibRegPhysicalOf(view, logical);
		if (!field.IsEmpty())
			spec.m_columns.push_back({ field, field, ibString(), ibMaterializeAgg::Value, when, true });
	};
	for (const auto resource : reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		figure(resource->GetName() + ibAcctFigure::TurnoverDr);
		figure(resource->GetName() + ibAcctFigure::TurnoverCr);
	}

	if (selection)
		if (const ibQueryExprPtr lowered = ibDbTableProvider::BuildPredicateIR(view, selection, spec.m_rowsAlias))
			spec.m_filters.push_back(lowered);

	return std::make_shared<ibAcctSideReadQueryable>(view, std::move(spec));
}

// The movements' own recorder column, or null for a register kept without one (a bound then is its instant).
std::shared_ptr<const ibBackendQueryColumn> RecorderColumnOf(const ibValueMetaObjectAccountingRegister* reg)
{
	return reg != nullptr && reg->HasRecorder() && reg->GetRegisterRecorder() != nullptr
		? reg->GetRegisterRecorder()->GetQueryColumn() : nullptr;
}

// The same ends over the MOVEMENTS, as moments (MomentCondition): `recorderCol` is the movements' recorder,
// which a bound naming a document is compared by.
void WherePeriodAtMost(ibDataQueryBuilder& b, const std::shared_ptr<const ibBackendQueryColumn>& periodCol,
                       const std::shared_ptr<const ibBackendQueryColumn>& recorderCol, const ibRegBound& bound)
{
	if (const ibQueryPredicatePtr upTo = MomentCondition(periodCol, recorderCol, bound, /*atMost*/ true))
		b.Where(upTo);
}

void WherePeriodRange(ibDataQueryBuilder& b, const std::shared_ptr<const ibBackendQueryColumn>& periodCol,
                      const std::shared_ptr<const ibBackendQueryColumn>& recorderCol, const ibRegBound& begin, const ibRegBound& end)
{
	if (const ibQueryPredicatePtr from = MomentCondition(periodCol, recorderCol, begin, /*atMost*/ false))
		b.Where(from);
	if (const ibQueryPredicatePtr upTo = MomentCondition(periodCol, recorderCol, end, /*atMost*/ true))
		b.Where(upTo);
}

// ⭐ …and WHAT THE FOLD CUTS THEM BY, grouped: the period — truncated by a calendar unit, under its own name; as it stands
// for any other grain — then the document, then the line. Handed back in that order, which is the shape's
// (GetShapeQueryable); an interval read whole is cut by none of them.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> GroupByFold(ibDataQueryBuilder& b,
                                                                     const ibValueMetaObjectAccountingRegister* reg, const ibRegFold& fold)
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns;
	if (fold.HasPeriod() || fold.FromMovements())
		columns.push_back(reg->GetRegisterPeriod()->GetQueryColumn());
	if (fold.FromMovements())
		columns.push_back(reg->GetRegisterRecorder()->GetQueryColumn());
	if (fold.HasLineNumber())
		columns.push_back(reg->GetRegisterLineNumber()->GetQueryColumn());
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns) {
		if (fold.IsCalendar())   // cut by the period alone
			b.GroupByExpr(ibQueryColumnExpr::PeriodTrunc(ibQueryColumnExpr::Col(column), fold.m_unit), column->GetName());
		else
			b.GroupBy(column);
	}
	return columns;
}

// ============================================================================
// The figures — one side of one resource
// ============================================================================

// ⭐⭐ THE SIDE IS A CONDITION OVER THE ROW, and which condition depends on the register's mode:
//
//   one-sided        the row IS one side, and RecordType says which. A debit figure sums the resource
//                    on debit rows and nothing on credit ones.
//   correspondence   the row is a whole posting and carries BOTH accounts, so a side is not a property
//                    of the row at all — it is decided by WHICH account the reading grouped by. The
//                    caller therefore sums the resource whole, once per side, in two passes.
//
// ⚠ ALGEBRAIC, ALWAYS. A negative amount is a reversal and must lower its own side rather than be
// normalised into an entry on the other one — an ordinary SUM already does exactly that, which is why
// no reversal handling appears anywhere (arc §4.7).
// ⭐ AND WHICH FIELD IS READ IS THE SIDE'S TOO. A balanced figure is one column of the movement and
// both sides sum it; a SPLIT one is two — what the debit side took and what the credit side gave — so
// a side's figure is read from that side's half. The condition below is unchanged: it still says WHICH
// ROWS count, and the half says WHAT is summed on them.
ibQueryColumnExprPtr SideFigure(const ibValueMetaObjectAccountingRegister* reg,
                                const ibValueMetaObjectResource* resource, bool credit)
{
	if (resource == nullptr)
		return nullptr;

	const std::shared_ptr<const ibBackendQueryColumn> field = reg->GetRegisterResource(credit, resource);
	if (field == nullptr)
		return nullptr;

	if (reg->IsCorrespondence())
		return ibQueryColumnExpr::Col(field);   // the pass decides the side; the row carries no flag

	const ibValueMetaObjectAttributeBase* recordType = reg->GetRegisterRecordType();
	if (recordType == nullptr)
		return ibQueryColumnExpr::Col(field);

	ibQueryCondition leaf;
	leaf.m_col   = recordType->GetQueryColumn();
	leaf.m_op    = ibQueryFilterOp::Equal;
	leaf.m_value = ibValue::CreateEnumObject<ibValueEnumAccountingRegisterRecordType>(
		credit ? ibAccountingRecordType::eCredit : ibAccountingRecordType::eDebit);

	std::vector<std::pair<ibQueryPredicatePtr, ibQueryColumnExprPtr>> cases;
	cases.push_back({ ibQueryPredicate::Leaf(leaf), ibQueryColumnExpr::Col(field) });
	return ibQueryColumnExpr::Case(std::move(cases), ibQueryColumnExpr::Const(ibValue(ibNumber())));
}

// THE IDENTITY OF A ROW IS ITS KEY VALUES — used to merge the two passes of a correspondence reading
// (a debit pass and a credit pass produce rows for the same account and must land on one row).
//
// It used to be those values folded into a string through GetHashKey and joined with \x1f: a text
// conversion per key column per row, and then a std::map comparing the results character by
// character. The values compare as values now (ibValueSeqHash / ibValueSeqEqual, value.h) — a
// reference still keys by its guid, which is the property the fold needs, without rendering it.
using ibAcctKey     = std::vector<ibValue>;
using ibAcctIndex   = std::unordered_map<ibAcctKey, size_t, ibValueSeqHash, ibValueSeqEqual>;

// Per-ACCOUNT caches. The account is one value, so it keys directly (ibValueHash / ibValueEqual)
// — a reference compares by guid there, which is what these caches meant by asking for its
// GetHashKey and then keying a std::map by the resulting text.
using ibAcctTypeCache    = std::unordered_map<ibValue, int, ibValueHash, ibValueEqual>;
using ibAcctKindSet      = std::unordered_set<ibValue, ibValueHash, ibValueEqual>;
// Account -> the dimension kinds of its kinds table — all of them, or the ones it keeps SUMMARY ONLY.
// Read whole, in one go (see KindsByAccount): a map of an answer, not a cache of one.
using ibAcctSummaryMap = std::unordered_map<ibValue, ibAcctKindSet, ibValueHash, ibValueEqual>;

// ⭐⭐ ONE PASS OF A READING — which account column the rows are grouped by, which side's slots the
// breakdown is read from, and which figure the sums land in.
//
// A one-sided register makes ONE pass: every row carries RecordType, so both figures are computed in
// the same scan by a conditional sum. A correspondence register makes TWO, because there the side is
// not a property of the row at all — it is decided by WHICH account column the reading grouped by, and
// one row contributes to the debit figure of one account and the credit figure of another.
struct ibAcctPass
{
	const ibValueMetaObjectAttributeBase* m_account      = nullptr;
	bool                                  m_creditSide   = false;   // whose slots the breakdown reads
	bool                                  m_creditFigure = false;   // where this pass's sums land
	bool                                  m_bothFigures  = false;   // one-sided: both, told apart by RecordType
};

std::vector<ibAcctPass> PassesOf(const ibValueMetaObjectAccountingRegister* reg)
{
	std::vector<ibAcctPass> passes;
	if (reg->IsCorrespondence()) {
		passes.push_back({ reg->GetRegisterAccount(),   false, false, false });
		passes.push_back({ reg->GetRegisterAccountCr(), true,  true,  false });
	}
	else {
		passes.push_back({ reg->GetRegisterAccount(),   false, false, true });
	}
	return passes;
}

// ⭐⭐ THE KEY A PASS WRITES ITS ROWS UNDER — the names and the breakdown that produced them.
//
// A correspondence reading makes TWO passes and each breaks down ITS OWN side: the debit pass by the
// debit account's kinds, the credit pass by the credit account's. Those are two lists the CALLER
// hands over, so they need be neither the same length nor the same shape — ask for one kind on debit
// and three on credit and the two passes build keys of two different arities.
//
// Taken from the first pass alone, the credit rows are then poured under debit names: value 1 under
// name 1, and everything after it one place out. So the names belong to the PASS, and a row says
// which pass wrote it.
struct ibAcctKeyLayout
{
	std::vector<ibString>              m_columns;     // the key's column names, in the order it is built
	std::vector<ibAcctBreakdownColumn> m_breakdown;   // the breakdown half of that key
};

// One accumulated output row: the key as VALUES (so it can be written into the RAM table) and the
// figures by their published column name. Rows from the two passes of a correspondence reading meet
// here — same account, same breakdown, one row with both sides filled.
struct ibAcctRow
{
	std::vector<ibValue>         m_key;
	std::map<ibString, ibValue>  m_figures;
	size_t                       m_layout = 0;   // which pass's names this key is spelled in
	int                          m_boundary = 0; // a row at a boundary of the interval: -1 its beginning, 1 its end
};

// Rows in insertion order, paired with the key tuple that identifies each — declared HERE rather
// than beside ibAcctKey above, because it names ibAcctRow and that has to exist first.
using ibAcctRowList = std::vector<std::pair<ibAcctKey, ibAcctRow>>;

// The published name of a figure — the resource plus the side's suffix, spelled through ibAcctFigure
// so the shape's column and the value written into it cannot come from two different spellings.
ibString FigureName(const ibValueMetaObjectAttributeBase* resource, const ibString& suffix)
{
	return resource->GetName() + suffix;
}

// ⭐⭐ …AND THE STORED NAME OF THE SAME FIGURE — `<the resource's own field><figure>`, the twin of the
// view's ibAcctTurnoverField and of the accumulation register's ibAccumFigureField, and for their reason
// plus one of its own.
//
// 🛑 A NAME IS NOT AN IDENTIFIER THE ENGINE TAKES. A server reading is read back by the labels of its result, and a
// label is 63 characters at most: `CurrencyAmountClosingGrossBalanceDr` and `…Cr` came back cut to one spelling, and
// the continental ledger's gross currency balance read as zero while the same pair folded to the right 200 (measured
// 2026-09-16; the cut was at 31 then, the Firebird descriptor's own — the driver reads the names whole since
// 2026-12-26). The resource's field is short by construction and is the name the
// application's author never chooses — so a figure column is kept, and every server projection
// answers, under this one; FigureName stays what a query writes and what the RAM rows are poured by.
ibString FigureField(const ibValueMetaObjectAttributeBase* resource, const ibString& suffix)
{
	return ibRegValueField(resource) + suffix;
}

// One field a relation answers under: where it is STORED (or what the statement wrote it as), and the
// field of the published column it answers under. The two are one string for the account and the
// dimensions — the view keeps them under the movements' own fields and the shape publishes them the
// same way — and two for the breakdown.
struct ibAcctServerKey
{
	ibString                                    m_stored;
	ibString                                    m_published;
	std::shared_ptr<const ibBackendQueryColumn> m_column;   // the stored column the field is one of
};

// A column is published under a name of its own — a slot as `AccountDimension1`, and on the CREDIT side
// of a correspondence register the credit account as `AccountDr`, the credit half of a dimension under
// the dimension — so its fields are paired with the published column's by ROLE: the type tag with the
// type tag, the reference's table with its table, never by spelling.
void PairByRole(std::vector<ibAcctServerKey>& keys, const std::shared_ptr<const ibBackendQueryColumn>& stored,
                const std::shared_ptr<const ibBackendQueryColumn>& published)
{
	if (stored == nullptr)
		return;
	if (published == nullptr) {
		for (const ibString& field : ColumnFieldNames(*stored))
			keys.push_back({ field, field, stored });
		return;
	}
	const std::vector<ibColumnSlot> to = DescribeColumnLayout(*published), of = DescribeColumnLayout(*stored);
	// ⭐ A SCALAR IS PUBLISHED AS ONE FIELD, its value's (ibRegAttributeColumn), and that field has no role: matched by role it
	// paired with nothing and left the key without a word. The line's number was "Column unknown" one level up, a balance by
	// record (2026-12-30); a string or a date among the register's dimensions went the same way.
	if (to.size() == 1 && of.size() > 1 && to.front().m_role == ibColumnRole::Raw) {
		keys.push_back({ ibRegValueField(stored), to.front().m_name, stored });
		return;
	}
	for (const ibColumnSlot& from : of)
		for (const ibColumnSlot& slot : to)
			if (slot.m_role == from.m_role) {
				keys.push_back({ from.m_name, slot.m_name, stored });
				break;
			}
}

// ⭐⭐ THE ACCOUNT'S TYPE IS A RULE FOR READING THE OTHER SIDE, not a storage shape.
//
// Both sides are always stored and always computed; what the type decides is what the opposite one
// MEANS. On an active account a credit entry is a REVERSAL — it reduces the debit balance and is not a
// credit balance of its own — so the two fold into one number with a sign. A passive account is the
// mirror. An **active-passive** account folds NOT ACROSS ITS ANALYTICS: it can stand on both sides at
// once (classic mutual settlements, where the same account owes some counterparties and is owed by
// others), and a receivable of 100 against a payable of 100 is not "zero" — that answer is wrong in a
// way no formatting can undo. WITHIN one set of its analytics — one counterparty — it folds like any
// other account (see AtFullAnalytics).
//
// The type is read from the ACCOUNT, once per account: it is data, and the engine has been storing it
// for years without ever asking (GetAccountType had no callers at all).
// Declared here, defined below beside the flag it reads: the fold needs it, and the fold reads better
// next to the key it is folding than at the bottom of the file. `onlySummary` narrows the answer to
// the kinds kept for turnovers only; without it, every kind the account's table lists.
ibAcctSummaryMap KindsByAccount(const ibValueMetaObjectChartOfAccounts* chart, bool onlySummary);
ibAcctSummaryMap KindsByAccount(const ibValueMetaObjectChartOfAccounts* chart, const ibValueMetaObjectAttributeBase* flag);

// Drop the turnovers-only breakdowns out of a BALANCE key and merge whatever rows then coincide.
//
// ⚠ MERGED, NOT JUST BLANKED. Two rows that differed only by a settlement document are ONE balance row
// once that breakdown is gone, and leaving them side by side would report the same balance twice — a
// report that adds up to double.
void FoldOutSummaryOnly(const ibValueMetaObjectChartOfAccounts* chart,
                        const std::vector<ibAcctKeyLayout>& layouts,
                        ibAcctRowList& rows)
{
	if (layouts.empty() || rows.empty())
		return;

	const ibAcctSummaryMap summaryOnlyByAccount = KindsByAccount(chart, /*onlySummary*/ true);

	ibAcctRowList merged;
	ibAcctIndex index;

	for (auto& entry : rows) {
		ibAcctRow row = entry.second;
		// Each row is read by the layout of the pass that wrote it — the breakdown of the OTHER pass
		// sits at other positions of the key and would name the wrong slots.
		const std::vector<ibAcctBreakdownColumn>& breakdown =
			layouts[row.m_layout < layouts.size() ? row.m_layout : 0].m_breakdown;
		if (row.m_key.empty() || breakdown.empty()) {
			merged.push_back(entry);
			continue;
		}

		static const ibAcctKindSet s_none;
		const auto foundKinds = summaryOnlyByAccount.find(row.m_key.front());
		const ibAcctKindSet& summaryOnly = foundKinds != summaryOnlyByAccount.end() ? foundKinds->second : s_none;

		// The key is [account] then, per breakdown column, either (kind, value) or just the value —
		// the same order it was built in.
		size_t pos = 1;
		for (const ibAcctBreakdownColumn& column : breakdown) {
			const bool kindStored = BreakdownCarriesKind(column);
			const size_t kindPos  = kindStored ? pos : std::string::npos;
			const size_t valuePos = kindStored ? pos + 1 : pos;
			pos += kindStored ? 2 : 1;

			if (valuePos >= row.m_key.size())
				break;

			const ibValue kind = kindStored ? row.m_key[kindPos] : column.m_requestedKind;
			if (kind.IsEmpty() || !summaryOnly.contains(kind))
				continue;

			// No balance is kept along this breakdown: the slot leaves the key entirely — its kind with
			// it, so the row does not claim a breakdown it is not reporting. NULL, as the server leaves it
			// (RegroupServerRead): an empty value is one an entry holds, and is told apart.
			row.m_key[valuePos] = ibValue(ibValueTypes::TYPE_NULL);
			if (kindStored)
				row.m_key[kindPos] = ibValue(ibValueTypes::TYPE_NULL);
		}

		const ibAcctKey& identity = row.m_key;
		const auto [found, inserted] = index.try_emplace(identity, merged.size());
		if (inserted) {
			merged.push_back({ identity, row });
			continue;
		}

		ibAcctRow& into = merged[found->second].second;
		for (const auto& figure : row.m_figures)
			into.m_figures[figure.first] = ibValue(into.m_figures[figure.first].GetNumber() + figure.second.GetNumber());
	}

	rows.swap(merged);
}

int AccountTypeOf(const ibValue& account, ibAcctTypeCache& cache)
{
	if (account.IsEmpty())
		return ibAccountType::eActivePassive;   // nothing to fold by: keep both sides

	const ibValue& key = account;
	const auto found = cache.find(key);
	if (found != cache.end())
		return found->second;

	int accountType = ibAccountType::eActivePassive;

	ibValueReferenceDataObject* reference = nullptr;
	if (account.ConvertToValue(reference) && reference != nullptr) {
		const ibValueMetaObjectChartOfAccounts* chart = nullptr;
		if (reference->GetMetaObject()->ConvertToValue(chart) && chart != nullptr
			&& chart->GetAccountType() != nullptr) {
			ibValue declared;
			if (reference->GetValueByMetaId(chart->GetAccountType()->GetAppMetaId(), declared))
				accountType = declared.GetInteger();
		}
	}

	cache[key] = accountType;
	return accountType;
}

// ⭐⭐ "TURNOVERS ONLY" — a kind that takes part in turnover and keeps NO BALANCE along it.
//
// Of the four or five breakdowns on an account, some are full: a balance is carried per their values.
// Others are turnover-only cuts — the classic split is a balance per contract but only turnovers per
// settlement document. So:
//
//     THE BALANCE KEY IS NARROWER THAN THE TURNOVER KEY, and which slots drop is decided by DATA —
//     the flag on a row of THIS account's kinds table.
//
// Storage is untouched: a movement carries all its slots regardless. The flag changes only how the
// data is READ, which is why a user may flip it in enterprise mode and nothing breaks — no column
// appears or disappears and no stored row is reinterpreted.
// ⭐⭐ THE CHART ARRIVES AS METADATA, NOT OUT OF THE VALUE.
//
// Which chart this is, and which of its columns carry the kind and the flag, are facts of the
// APPLICATION — the caller is a totals reading and holds them already. Digging them out of the
// runtime account value meant asking a reference for its metaobject in order to learn something the
// register had known all along, and it put a runtime object on the path of a question that has none.
// ⭐⭐ ONE READING, NOT ONE PER ACCOUNT — WHICH IS WHY THERE IS NO CACHE.
//
// A cache exists to make a repeated expensive answer cheap. The answer stopped being expensive the
// moment it became a query, and it stopped being repeated the moment the query could bring every
// account's rows home at once: the whole table is a handful of rows per account, and a totals
// reading wants all of them anyway. So this returns the MAP, built once, and the callers look up
// in it — no lazy filling, no per-account round trip, nothing to invalidate.
ibAcctSummaryMap KindsByAccount(const ibValueMetaObjectChartOfAccounts* chart, bool onlySummary)
{
	const ibValueMetaObjectAccountDimensionKindsTable* table = chart != nullptr ? chart->GetAccountDimensionKindsTable() : nullptr;
	if (table == nullptr || (onlySummary && table->GetSummaryOnly() == nullptr))
		return ibAcctSummaryMap();
	return KindsByAccount(chart, onlySummary ? table->GetSummaryOnly() : nullptr);
}

// …and the same reading NARROWED BY ANY FLAG COLUMN of the kinds table — "turnovers only", or a tick of a
// breakdown's accounting kind ("the quantity is kept by this breakdown"). No flag: every kind of every account.
// A flag left empty on a row reads as unticked, which is what an older row without the column means.
ibAcctSummaryMap KindsByAccount(const ibValueMetaObjectChartOfAccounts* chart, const ibValueMetaObjectAttributeBase* flag)
{
	ibAcctSummaryMap byAccount;

	if (chart == nullptr)
		return byAccount;

	{
		{
			const ibValueMetaObjectAccountDimensionKindsTable* table = chart->GetAccountDimensionKindsTable();
			if (table != nullptr) {
				// ⭐⭐ THE FLAG IS DATA, SO IT IS READ AS DATA.
				//
				// 🛑 This used to open the account's CARD — `reference->GetObject()` — to reach one
				// checkbox on one row of its kinds table. Opening a card is not a read: it creates a
				// runtime object, which needs a module manager, which needs a session. A rented read
				// (a list page, a background composition) deliberately has none, so the assert fired
				// there and a totals reading could not run at all (measured 2026-09-01).
				//
				// ⭐ And the cost was wrong even where it worked: a card materialised PER ACCOUNT,
				// with its modules and its whole attribute set, to answer a question the table
				// answers by itself. The section is an ordinary query source — it is what
				// `ChartOfAccounts.<chart>.AccountDimensionKinds` names — so this asks it.
				const ibValueMetaObjectAttributeBase* kindColumn = table->GetAccountDimensionKind();
				const std::shared_ptr<const ibBackendQueryable> rows = table->GetQueryable();

				if (rows != nullptr && kindColumn != nullptr) {

					// The owning account — asked by the chart's own reference, which is what the section names its owner after.
					const std::shared_ptr<const ibBackendQueryColumn> ownerCol = chart->GetDataReference() != nullptr
						? rows->ResolveColumnByName(chart->GetDataReference()->GetName()) : nullptr;
					const std::shared_ptr<const ibBackendQueryColumn> kindCol  = ColumnOn(rows, kindColumn);
					const std::shared_ptr<const ibBackendQueryColumn> flagCol  = flag != nullptr ? ColumnOn(rows, flag) : nullptr;

					if (ownerCol != nullptr && kindCol != nullptr && (flag == nullptr || flagCol != nullptr)) {
						ibDataQueryBuilder b;
						b.From(rows);
						// ⚠ NOT FILTERED BY THE CALLER'S RIGHTS, for the same reason the readings above
						// are not: which slots a total keeps is a property of the chart, not of who is
						// looking, and a key that narrows per user is a key that disagrees with itself.
						b.WithAccessPolicy(nullptr);
						b.Select(ownerCol, ownerCol->GetName());
						b.Select(kindCol,  kindCol->GetName());
						if (flagCol != nullptr)
							b.Select(flagCol, flagCol->GetName());

						// ⚠ NO FILTER, DELIBERATELY. Narrowing to one account is what made this a call
						// per account; the whole table is what a totals reading ends up needing, and
						// asking for it once costs one statement instead of one per row of the report.
						ibDataQueryResult sel = b.Execute(ibReadPageRequest{});
						while (sel.Next()) {
							if (flagCol != nullptr && !sel.GetValue(flagCol).GetBoolean())
								continue;
							const ibValue kind = sel.GetValue(kindCol);
							if (kind.IsEmpty())
								continue;
							const ibValue owner = sel.GetValue(ownerCol);
							if (!owner.IsEmpty())
								byAccount[owner].insert(kind);
						}
					}
				}
			}
		}
	}

	return byAccount;
}

// ⭐⭐ DOES THIS ROW STAND ON ONE SET OF THE ACCOUNT'S ANALYTICS? — the grain at which an active-passive
// balance may be folded (accounting-register-arc.md §4.7: "folding is legitimate only WITHIN one identical
// set of dimension values, never across an account"). It does when the reading reports every slot as it
// stands (no kinds asked — BreakdownWidth), when the account keeps no analytics at all, or when the kinds
// asked cover every kind the account keeps a BALANCE along (its turnovers-only kinds left the key in
// FoldOutSummaryOnly). A breakdown by fewer kinds than that is a row across several sets — a receivable
// and a payable of one counterparty's two contracts — and stays on both sides.
bool AtFullAnalytics(const ibValue& account, const std::vector<ibValue>& askedKinds,
                     const ibAcctSummaryMap& kindsByAccount, const ibAcctSummaryMap& summaryOnlyByAccount)
{
	if (askedKinds.empty())
		return true;
	const auto kinds = kindsByAccount.find(account);
	if (kinds == kindsByAccount.end())
		return true;
	const auto summaryOnly = summaryOnlyByAccount.find(account);
	for (const ibValue& kind : kinds->second) {
		if (summaryOnly != summaryOnlyByAccount.end() && summaryOnly->second.contains(kind))
			continue;
		if (std::find(askedKinds.begin(), askedKinds.end(), kind) == askedKinds.end())
			return false;
	}
	return true;
}

// Fold one pair of figures by the account's type. Applied at READ time, which is why declining to fold
// costs nothing and an unfolded reading of the same data stays available.
//
// An active-passive pair folds only `withinOneAnalyticsSet` (AtFullAnalytics), and then onto the side its
// net stands on: one counterparty that was shipped 69 820 and paid 55 000 OWES 14 820 — reporting both
// figures as its balance (as this did until 2026-09-15) reads as a receivable and a payable at once.
void FoldSideByAccountType(int accountType, ibValue& debit, ibValue& credit, bool withinOneAnalyticsSet)
{
	if (accountType == ibAccountType::eActivePassive && !withinOneAnalyticsSet)
		return;

	const ibNumber net = debit.GetNumber() - credit.GetNumber();
	const bool onDebit = accountType == ibAccountType::eActive
		|| (accountType == ibAccountType::eActivePassive && !(net < ibNumber()));
	if (onDebit) {
		debit  = ibValue(net);            // a credit entry REDUCED the debit balance
		credit = ibValue(ibNumber());
	}
	else {
		debit  = ibValue(ibNumber());
		credit = ibValue(ibNumber() - net);
	}
}

// ⭐ THE SAME FOLD, SAID TO THE SERVER — FoldSideByAccountType as a CASE over the account's declared type,
// for the two readings that fold on the server (balance, balance-and-turnovers). An active-passive pair folds
// onto the side its net stands on where its row stands on one set of the account's analytics — `apFolds`, the
// server's AtFullAnalytics (JoinFullAnalytics); null when every row does, as when the slots are read as they
// stand. An account row that is missing (the LEFT join to the chart) matches no type and falls through to "do
// not fold", the answer that loses nothing.
std::pair<ibQueryExprPtr, ibQueryExprPtr> FoldedPairOnServer(const ibQueryExprPtr& accountType,
                                                             const ibQueryExprPtr& debit, const ibQueryExprPtr& credit,
                                                             const ibQueryExprPtr& apFolds = nullptr)
{
	const auto isType = [&accountType](ibAccountType declared) {
		return ibBinOp(ibQueryBinOp::Eq, accountType, ibConst(ibValue(static_cast<int>(declared))));
	};
	const ibQueryExprPtr zero        = ibConst(ibValue(0.0));
	const ibQueryExprPtr apFolding   = apFolds ? ibBinOp(ibQueryBinOp::And, isType(ibAccountType::eActivePassive), apFolds)
	                                           : isType(ibAccountType::eActivePassive);
	const ibQueryExprPtr debitStands = ibBinOp(ibQueryBinOp::And, apFolding, ibBinOp(ibQueryBinOp::Ge, debit, credit));

	const ibQueryExprPtr dr = ibCase({ { isType(ibAccountType::eActive),       ibBinOp(ibQueryBinOp::Sub, debit, credit) },
	                                   { isType(ibAccountType::ePassive),      zero },
	                                   { debitStands,                          ibBinOp(ibQueryBinOp::Sub, debit, credit) },
	                                   { apFolding,                            zero } }, debit);
	const ibQueryExprPtr cr = ibCase({ { isType(ibAccountType::ePassive),      ibBinOp(ibQueryBinOp::Sub, credit, debit) },
	                                   { isType(ibAccountType::eActive),       zero },
	                                   { debitStands,                          zero },
	                                   { apFolding,                            ibBinOp(ibQueryBinOp::Sub, credit, debit) } }, credit);
	return { dr, cr };
}

// ⭐ THE EXPANDED PAIR OF A ROW THAT IS ONE KEY, SAID TO THE SERVER — ExpandBalanceByRow as two CASEs over the
// row's signed balance: on the debit what stands above zero, on the credit what stands below. A row across
// several keys sums what its keys were split into (SplitServerRead).
std::pair<ibQueryExprPtr, ibQueryExprPtr> ExpandedPairOnServer(const ibQueryExprPtr& balance)
{
	const ibQueryExprPtr zero = ibRegTypedZero();   // typed: Firebird has no type for a bare parameter in `? - balance`
	return { ibCase({ { ibBinOp(ibQueryBinOp::Gt, balance, zero), balance } }, zero),
	         ibCase({ { ibBinOp(ibQueryBinOp::Lt, balance, zero), ibBinOp(ibQueryBinOp::Sub, zero, balance) } }, zero) };
}

// ⭐ IS THIS FIGURE KEPT ON THE ACCOUNT JOINED AS `chartAlias` — said to the server. Null when the
// resource names no kind of accounting: such a figure belongs to every account. The flag is the chart's
// own boolean the resource names, compared through the codec like any other value; a chart that never
// declared that kind keeps it nowhere. The twin of IsAccountingKindKept, which asks the account object.
ibQueryExprPtr KindKeptOnServer(const ibValueMetaObjectAccountingRegister* reg, const ibValueMetaObjectResource* resource,
                            const ibString& chartAlias)
{
	const ibMetaDescription& kind = resource->GetAccountingKind();
	if (!kind.IsOk())
		return nullptr;
	if (const ibValueMetaObjectChartOfAccounts* chart = reg->GetChartOfAccounts())
		for (const ibValueMetaObjectAccountingKind* flag : chart->GetAccountingKindArrayObject())
			if (flag != nullptr && flag->GetAppMetaId() == kind.GetByIdx(0))
				return ibRegCompositeIR(flag->GetQueryColumn(), reg->GetMetaData(), ibValue(true), ibQueryBinOp::Eq, chartAlias);
	// Typed, because two bare parameters compared have no type to prepare (Firebird: -804).
	return ibBinOp(ibQueryBinOp::Eq, ibCast(ibConst(ibValue(1)), ibTypeInteger()), ibCast(ibConst(ibValue(0)), ibTypeInteger()));
}

// A figure as the account keeps it: itself where kept, NULL where not — a CASE with no ELSE.
ibQueryExprPtr FigureWhereKept(const ibQueryExprPtr& kept, const ibQueryExprPtr& figure)
{
	return kept ? ibCase({ { kept, figure } }, nullptr) : figure;
}

// ⭐ A ROW WITH NOTHING TO REPORT IS NO ROW — the test a reading keeps its rows by, a figure at a time: `any` of the
// figures before, or this one, is not zero. Null `any` — this is the first.
ibQueryExprPtr OrNonZero(const ibQueryExprPtr& any, const ibQueryExprPtr& figure)
{
	const ibQueryExprPtr one = ibBinOp(ibQueryBinOp::Ne, figure, ibRegTypedZero());
	return any ? ibBinOp(ibQueryBinOp::Or, any, one) : one;
}

// Does any resource of the register depend on the account for being kept? When none does, a reading
// needs no join to the chart for it.
bool AnyFigureKeptByKind(const ibValueMetaObjectAccountingRegister* reg)
{
	for (const auto resource : reg->GetResourceArrayObject())
		if (resource != nullptr && resource->GetAccountingKind().IsOk())
			return true;
	return false;
}

// The BREAKDOWN's accounting kind a resource is kept by ("the quantity is kept by each breakdown that says
// so") — the tick column of the account's kinds table it names; null when it names none.
const ibValueMetaObjectAttributeBase* BreakdownKindOf(const ibValueMetaObjectAccountingRegister* reg,
                                                     const ibValueMetaObjectResource* resource)
{
	const ibMetaDescription& kind = resource != nullptr ? resource->GetAccountDimensionAccountingKind() : ibMetaDescription();
	const ibValueMetaObjectChartOfAccounts* chart = reg->GetChartOfAccounts();
	if (!kind.IsOk() || chart == nullptr)
		return nullptr;
	for (const ibValueMetaObjectAccountDimensionAccountingKind* flag : chart->GetAccountDimensionAccountingKindArrayObject())
		if (flag != nullptr && flag->GetAppMetaId() == kind.GetByIdx(0))
			return flag;
	return nullptr;
}

// Does any resource name a BREAKDOWN's accounting kind? The metadata half of the rule below — the joins it needs
// are built only then.
bool AnyFigureKeptByBreakdown(const ibValueMetaObjectAccountingRegister* reg)
{
	for (const auto resource : reg->GetResourceArrayObject())
		if (BreakdownKindOf(reg, resource) != nullptr)
			return true;
	return false;
}

// ⭐ THE ACCOUNT'S KINDS TABLE AS THE SERVER READINGS ASK IT — the rows, the owner's key field, the kind and the
// turnovers-only flag. The owner is ONE raw key field, the account a spread reference: paired by role they share
// nothing, so a row's account identity (its ReferenceId field, ibRegFieldOfRole) is compared with the owner key itself. `m_rows` is null
// where the chart has no such table to ask.
struct ibAcctKindsTable
{
	const ibValueMetaObjectAccountDimensionKindsTable* m_table = nullptr;
	std::shared_ptr<const ibBackendQueryable>   m_rows;
	ibString                                    m_ownerField;
	std::shared_ptr<const ibBackendQueryColumn> m_kindCol;
	std::shared_ptr<const ibBackendQueryColumn> m_summaryCol;
};

ibAcctKindsTable KindsTableOf(const ibValueMetaObjectAccountingRegister* reg)
{
	ibAcctKindsTable out;
	const ibValueMetaObjectChartOfAccounts* chart = reg->GetChartOfAccounts();
	const ibValueMetaObjectAccountDimensionKindsTable* table = chart != nullptr ? chart->GetAccountDimensionKindsTable() : nullptr;
	const std::shared_ptr<const ibBackendQueryable> rows = table != nullptr ? table->GetQueryable() : nullptr;
	if (rows == nullptr || chart->GetDataReference() == nullptr)
		return out;
	const std::shared_ptr<const ibBackendQueryColumn> ownerCol = rows->ResolveColumnByName(chart->GetDataReference()->GetName());
	const std::vector<ibString> ownerFields = ownerCol != nullptr ? ColumnFieldNames(*ownerCol) : std::vector<ibString>();
	const std::shared_ptr<const ibBackendQueryColumn> kindCol = ColumnOn(rows, table->GetAccountDimensionKind());
	if (ownerFields.size() != 1 || kindCol == nullptr)
		return out;
	out.m_table      = table;
	out.m_rows       = rows;
	out.m_ownerField = ownerFields.front();
	out.m_kindCol    = kindCol;
	out.m_summaryCol = table->GetSummaryOnly() != nullptr ? ColumnOn(rows, table->GetSummaryOnly()) : nullptr;
	return out;
}

// A condition as a typed 0/1 — what a flag that may be NULL is tested through, and what a UNION arm carries. Typed,
// because a CASE of two bare parameters has no type to prepare (Firebird: -804).
ibQueryExprPtr ibAcctOneIf(const ibQueryExprPtr& condition)
{
	return ibCase({ { condition, ibCast(ibConst(ibValue(1)), ibTypeInteger()) } }, ibCast(ibConst(ibValue(0)), ibTypeInteger()));
}

ibQueryExprPtr ibAcctIsOne(const ibQueryExprPtr& flag)
{
	return ibBinOp(ibQueryBinOp::Eq, flag, ibCast(ibConst(ibValue(1)), ibTypeInteger()));
}

// EXISTS a row of the kinds table of the account `rowAlias.accountId` that meets `where` (asked under `k`).
ibQueryExprPtr KindsRowExists(const ibAcctKindsTable& kinds, const ibString& rowAlias, const ibString& accountId,
	const ibQueryExprPtr& where, const ibString& k)
{
	ibQueryExprPtr on = ibBinOp(ibQueryBinOp::Eq, ibCol(k, kinds.m_ownerField), ibCol(rowAlias, accountId));
	if (where)
		on = ibBinOp(ibQueryBinOp::And, on, where);
	return ibExists(ibProject(ibFilter(ibScan(kinds.m_rows->GetQueryTableName(), k), on),
		{ { ibCol(k, kinds.m_ownerField), kinds.m_ownerField } }));
}

// ⭐ DOES AN ACTIVE-PASSIVE ROW STAND ON ONE SET OF ITS ACCOUNT'S ANALYTICS? — AtFullAnalytics, said to the server:
// no row of the account's kinds table that keeps a balance and is not among the kinds asked. `atFull` answers it; null
// when nothing was asked: the slots as they stand are the full set.
//
// ONE LEFT JOIN, as JoinBreakdownKinds: the accounts that have such a row, a row each, and an account not among them
// stands on the full set. Asked as a NOT EXISTS it was written into every branch of every figure that folds - 84 times
// in the balance of one contract over three resources, 111 thousand characters and a tenth of a second to prepare
// (2026-12-29).
ibQueryRelPtr JoinFullAnalytics(const ibValueMetaObjectAccountingRegister* reg, ibQueryRelPtr rel, const std::vector<ibValue>& kinds,
	const ibString& rowAlias, const std::shared_ptr<const ibBackendQueryColumn>& accountCol, const ibString& k, ibQueryExprPtr& atFull)
{
	const ibAcctKindsTable table = KindsTableOf(reg);
	const ibString accountId = accountCol != nullptr ? ibRegFieldOfRole(accountCol, ibColumnRole::ReferenceId) : ibString();
	if (kinds.empty() || table.m_rows == nullptr || accountId.IsEmpty())
		return rel;
	ibQueryExprPtr anyAsked;
	for (const ibValue& kind : kinds)
		if (const ibQueryExprPtr one = ibRegCompositeIR(table.m_kindCol, reg->GetMetaData(), kind, ibQueryBinOp::Eq, k))
			anyAsked = anyAsked ? ibBinOp(ibQueryBinOp::Or, anyAsked, one) : one;
	// Each test as a 0/1: a flag never written compares as NULL, and a NOT over it would drop the row.
	ibQueryExprPtr uncovered = anyAsked ? ibBinOp(ibQueryBinOp::Eq, ibAcctOneIf(anyAsked), ibCast(ibConst(ibValue(0)), ibTypeInteger())) : nullptr;
	if (table.m_summaryCol != nullptr) {
		const ibQueryExprPtr keepsBalance = ibBinOp(ibQueryBinOp::Eq,
			ibAcctOneIf(ibRegCompositeIR(table.m_summaryCol, reg->GetMetaData(), ibValue(true), ibQueryBinOp::Eq, k)),
			ibCast(ibConst(ibValue(0)), ibTypeInteger()));
		uncovered = uncovered ? ibBinOp(ibQueryBinOp::And, uncovered, keepsBalance) : keepsBalance;
	}
	ibQueryRelPtr rows = ibScan(table.m_rows->GetQueryTableName(), k);
	if (uncovered)
		rows = ibFilter(rows, uncovered);
	const ibString accounts = k + ibT("g");
	atFull = ibIsNull(ibCol(accounts, table.m_ownerField));
	return ibJoin(rel, ibSubquery(ibAggregate(rows, { { ibCol(k, table.m_ownerField), table.m_ownerField } },
		{ ibCol(k, table.m_ownerField) }), accounts),
		ibBinOp(ibQueryBinOp::Eq, ibCol(rowAlias, accountId), ibCol(accounts, table.m_ownerField)), ibQueryJoinType::Left);
}

// The kind each breakdown slot of a server row stands in: its kind column when the slots were read as they stand,
// or the kind the call asked for (a column MEANS it then).
std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>> SlotKindsOf(const ibValueMetaObjectAccountingRegister* reg,
	const std::shared_ptr<const ibBackendQueryable>& published, ibAcctShape shape, bool creditSide, const std::vector<ibValue>& kinds,
	const ibQueryReadColumns& read)
{
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>> out;
	std::vector<ibAcctBreakdownColumn> layout;
	DescribeBreakdown(reg, shape, creditSide, kinds, read, layout);
	for (const ibAcctBreakdownColumn& column : layout) {
		const std::shared_ptr<const ibBackendQueryColumn> kindColumn = !column.m_kindAlias.IsEmpty() && published != nullptr
			? published->ResolveColumnByName(column.m_kindAlias) : nullptr;
		if (kindColumn != nullptr || !column.m_requestedKind.IsEmpty())
			out.push_back({ kindColumn, column.m_requestedKind });
	}
	return out;
}

// ⭐⭐ KEPT BY A BREAKDOWN, SAID TO THE SERVER — the rule ReportFiguresAsKept applies in RAM, so a reading keeps its
// road whatever the ticks are. Each slot of a row is joined to its ACCOUNT's kinds-table row for the kind standing
// in it: none found — the slot is empty, or no breakdown of that account — and it cuts nothing; found — its tick
// says whether a figure is kept by it (KeptByBreakdownOnServer). One LEFT join per slot, against a table of a few
// rows per account: the cost does not grow with the movements. `kindAliases` names the joins.
ibQueryRelPtr JoinBreakdownKinds(const ibValueMetaObjectAccountingRegister* reg, ibQueryRelPtr rel,
	const std::shared_ptr<const ibBackendQueryColumn>& accountCol, const ibString& rowAlias,
	const std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>>& slotKinds,
	const ibString& prefix, std::vector<ibString>& kindAliases)
{
	// ⚠ THE OWNER IS ONE RAW KEY FIELD (KindsTableOf): paired by role with the account the join said nothing at all.
	const ibAcctKindsTable table = KindsTableOf(reg);
	const ibString accountId = accountCol != nullptr ? ibRegFieldOfRole(accountCol, ibColumnRole::ReferenceId) : ibString();
	if (table.m_rows == nullptr || accountId.IsEmpty())
		return rel;

	for (size_t i = 0; i < slotKinds.size(); ++i) {
		const ibString k = prefix + ibString::Format(ibT("_k%u"), static_cast<unsigned>(i));
		const ibQueryExprPtr sameAccount = ibBinOp(ibQueryBinOp::Eq, ibCol(rowAlias, accountId), ibCol(k, table.m_ownerField));
		const ibQueryExprPtr sameKind = slotKinds[i].first != nullptr
			? ibRegSameValueIR(slotKinds[i].first, rowAlias, table.m_kindCol, k)
			: ibRegCompositeIR(table.m_kindCol, reg->GetMetaData(), slotKinds[i].second, ibQueryBinOp::Eq, k);
		if (!sameAccount || !sameKind)
			continue;
		rel = ibJoin(rel, ibScan(table.m_rows->GetQueryTableName(), k), ibBinOp(ibQueryBinOp::And, sameAccount, sameKind),
			ibQueryJoinType::Left);
		kindAliases.push_back(k);
	}
	return rel;
}

// Kept by every breakdown its row stands on: each joined kinds row either absent or ticked for the resource's
// breakdown kind. Null where the resource names no such kind — nothing to judge.
ibQueryExprPtr KeptByBreakdownOnServer(const ibValueMetaObjectAccountingRegister* reg, const ibValueMetaObjectResource* resource,
	const std::vector<ibString>& kindAliases)
{
	const ibValueMetaObjectAttributeBase* flag = BreakdownKindOf(reg, resource);
	const ibAcctKindsTable table = KindsTableOf(reg);
	if (flag == nullptr || kindAliases.empty() || table.m_rows == nullptr)
		return nullptr;
	const std::shared_ptr<const ibBackendQueryColumn> flagCol = ColumnOn(table.m_rows, flag);
	const std::vector<ibString> kindFields = ColumnFieldNames(*table.m_kindCol);
	if (flagCol == nullptr || kindFields.empty())
		return nullptr;
	// "No such row" is asked of the kind's last field — the identity a joined row always has.
	const ibString presentField = kindFields.back();

	ibQueryExprPtr kept;
	for (const ibString& k : kindAliases) {
		const ibQueryExprPtr one = ibBinOp(ibQueryBinOp::Or, ibIsNull(ibCol(k, presentField)),
			ibRegCompositeIR(flagCol, reg->GetMetaData(), ibValue(true), ibQueryBinOp::Eq, k));
		kept = kept ? ibBinOp(ibQueryBinOp::And, kept, one) : one;
	}
	return kept;
}

// Both judgements of a figure — the account's kind and the breakdown's — as one condition; either may be absent.
ibQueryExprPtr BothKept(const ibQueryExprPtr& byAccount, const ibQueryExprPtr& byBreakdown)
{
	if (!byAccount) return byBreakdown;
	if (!byBreakdown) return byAccount;
	return ibBinOp(ibQueryBinOp::And, byAccount, byBreakdown);
}

} // namespace

// ============================================================================
// THE SHAPE — metadata plus the call's arguments, and no database
// ============================================================================

std::shared_ptr<const ibBackendQueryable> ibValueMetaObjectAccountingRegister::GetShapeQueryable(
	ibAcctShape shape, const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibRegFold& fold, const ibQueryReadColumns& read) const
{
	const bool correspondence = IsCorrespondence();

	// THE CACHE KEY IS THE WHOLE QUESTION, not just the shape: this register's virtual tables have a
	// different column set per CALL (the requested kinds decide how many breakdown columns there are),
	// and the granularity decides whether a period column exists at all. A key that ignored either
	// would hand a reader the shape built for somebody else's arguments.
	// A KIND CONTRIBUTES ITS HASH **AND ITS TYPE NUMBER**, not its text.
	//
	// This is a cache key, so a collision is not a slow path — it hands the reader a shape built for
	// somebody else's arguments. A hash alone can collide; the class id pins WHICH KIND OF VALUE
	// produced it, so two different kinds can no longer meet on one bucket by accident. Together they
	// identify the argument as tightly as the old text did, without rendering a reference through
	// wxString::Format to get there.
	ibString key = ibString::Format(ibT("%d|%d|%d|"), static_cast<int>(shape),
		static_cast<int>(fold.m_kind), static_cast<int>(fold.m_unit));
	const auto appendKind = [&key](const ibChar side, const ibValue& kind) {
		key += ibString::Format(ibT("%c%llu:%llu|"), side,
			static_cast<unsigned long long>(kind.GetValueHash()),
			static_cast<unsigned long long>(kind.GetClassType()));
	};
	for (const ibValue& kind : kindsDr) appendKind(ibT('d'), kind);
	for (const ibValue& kind : kindsCr) appendKind(ibT('c'), kind);

	// …and WHAT THE QUERY READS, as the columns it keeps: two queries that keep the same ones share a shape.
	if (!read.m_all) {
		const auto appendKept = [&key](bool kept) { key += kept ? ibT("1") : ibT("0"); };
		appendKept(read.Reads(PublishedAccountName(this, shape)));
		for (unsigned int no = 1; no <= GetAccountDimensionCount(); no++) {
			appendKept(ReadsBreakdown(read, AccountDimensionColumnName(SidePrefix(this, shape, /*creditSide*/ false), no)));
			appendKept(ReadsBreakdown(read, AccountDimensionColumnName(SidePrefix(this, shape, /*creditSide*/ true), no)));
			appendKept(ReadsBreakdown(read, CorrAccountDimensionColumnName(no)));
		}
		for (const auto dimension : GetDimensionArrayObject()) {
			if (dimension == nullptr)
				continue;
			appendKept(read.Reads(dimension->GetName()));
			appendKept(read.Reads(CorrFieldColumnName(dimension->GetName())));
			for (const bool creditSide : { false, true })
				if (const ibValueMetaObjectAttributeBase* side = GetFieldSide(creditSide, dimension))
					appendKept(read.Reads(side->GetName()));
		}
	}

	// …and WHAT IT WAS BUILT FROM is remembered beside it, so a register whose attributes changed
	// (a resource added, a dimension re-typed) rebuilds instead of answering from a stale shape. The
	// neighbour learned this one the hard way: a shape asked for before the metadata was read stayed
	// empty for the life of the session.
	ibString builtFrom;
	ibRegSignAttribute(builtFrom, GetRegisterPeriod());
	ibRegSignAttribute(builtFrom, GetRegisterAccount());
	ibRegSignAttribute(builtFrom, GetRegisterAccountCr());
	for (unsigned int idx = 0; idx < GetAccountDimensionCount(); idx++) {
		ibRegSignAttribute(builtFrom, GetRegisterAccountDimension(idx));
		ibRegSignAttribute(builtFrom, GetRegisterAccountDimensionCr(idx));
	}
	for (const auto dimension : GetDimensionArrayObject()) ibRegSignAttribute(builtFrom, dimension);
	for (const auto resource  : GetResourceArrayObject())  ibRegSignAttribute(builtFrom, resource);

	// ⚠ THE RELATION'S NAME IS NOT THE CACHE KEY. Several calls — different kinds, a different
	// granularity — are different SHAPES over the same named relation, which is exactly why the key is
	// the whole call while the name follows the shape alone.
	const ibString shapeName = ibString::Format(ibT("%s_%d"), GetRegisterTableNameDB(), static_cast<int>(shape));
	return m_surfaces.Obtain(key, builtFrom, shapeName, GetMetaData(),
		[&](std::vector<ibTempColumn>& columns)
	{

	// --- the period, when this reading has one ------------------------------------------------
	// A reading that folds the interval WHOLE carries no date: the row covers begin-to-end and was
	// written by no one document. Showing a Period column over it promises a value the rows will not
	// have — which is exactly the silent-empty this whole file is arranged to avoid.
	//
	// ⭐ A ROW AT A MOVEMENT'S OWN GRAIN HAS A DATE TOO. `Recorder` and `Record` fold no interval at
	// all — one row per document, per line — so the row genuinely carries the moment it happened. This
	// is the neighbour's rule said in this register's words (ibRegisterViewColumnFits): Recorder = the
	// period and the document, Record = the period, the document and the line within it.
	const bool atMovementGrain = fold.FromMovements();
	const bool withPeriod = (shape == ibAcctShape::Records) || fold.HasPeriod() || atMovementGrain;
	// …and it is the MOMENT a balance's first and last are counted by.
	if (withPeriod && GetRegisterPeriod() != nullptr)
		columns.push_back(ibRegAttributeColumn(GetRegisterPeriod()).PlaysInBalance(ibBalanceRole::Moment, g_registerPeriodRank));

	// --- the movement's own identity — where a row IS a movement, or a document's worth of them ---
	// …the recorder and the line are the junior PERIODS after it — what tells two documents of one second, and
	// two lines of one document, apart in time.
	if (shape == ibAcctShape::Records || atMovementGrain) {
		if (GetRegisterRecorder() != nullptr)
			columns.push_back(ibRegAttributeColumn(GetRegisterRecorder()).PlaysInBalance(ibBalanceRole::Moment, g_registerRecorderRank));
		if ((shape == ibAcctShape::Records || fold.HasLineNumber()) && GetRegisterLineNumber() != nullptr)
			columns.push_back(ibRegAttributeColumn(GetRegisterLineNumber()).PlaysInBalance(ibBalanceRole::Moment, g_registerLineNumberRank));
		// The side a LINE stands on. A total has none — it reports a debit figure and a credit figure
		// side by side — so this belongs to the movements listing alone.
		if (shape == ibAcctShape::Records && !correspondence && GetRegisterRecordType() != nullptr)
			columns.push_back(ibRegAttributeColumn(GetRegisterRecordType()));

		// ⭐ WHETHER THE LINE IS IN FORCE — published, because this listing does NOT filter by it.
		//
		// A total holds only what counts (the trigger's guard saw to that), so Active has no meaning on
		// one. A listing is the other case: it reports the lines as they were written, inactive ones
		// among them, and a reader who cannot see the flag cannot tell a posting in force from one that
		// was taken out of it. Reporting all the rows and saying nothing is the one combination that
		// misleads; the column costs a field and hands the decision back — show, filter, or grey.
		if (shape == ibAcctShape::Records && GetRegisterActive() != nullptr)
			columns.push_back(ibRegAttributeColumn(GetRegisterActive()));
	}

	// --- the accounts -------------------------------------------------------------------------
	// Under their own metaId, so a composed read reaches them by the attribute exactly as it would on
	// the movements table: a virtual table is interchangeable with the register as a source, never a
	// parallel vocabulary.
	const bool bothSides = PairedRow(this, shape);
	//
	// ⭐⭐ …UNLESS THE COLUMN IS NOT THE ATTRIBUTE. A row about one account of a correspondence register
	// reports `Account` filled from the debit account on one pass and from the credit account on the other:
	// neither attribute, so it takes an id of its own — the attribute's type and fields, the reading's
	// identity. Composed over the attribute's REAL metaId rather than a running ordinal: the same column
	// then has the same id in every shape and in the condition scope (ScopeFromAccountCondition), whatever
	// the call's arguments put before it, and two such columns cannot meet on one number.
	// The account, the analytics and the register's own dimensions are what keep one balance apart from
	// another — each is published as a DIMENSION of it.
	if (GetRegisterAccount() != nullptr && (bothSides || read.Reads(PublishedAccountName(this, shape))))   // …where it is read (ibAcctFoldedQueryable)
		columns.push_back((bothSides || !correspondence
			? ibRegAttributeColumn(GetRegisterAccount())
			: ibRegAttributeColumn(GetRegisterAccount(), PublishedAccountName(this, shape), AccountColumnSynonym(ibEmptyString),
			                       ibRegDerivedColumnId(GetRegisterAccount()->GetColumnId())))
			.PlaysInBalance(ibBalanceRole::Dimension));
	if (bothSides && GetRegisterAccountCr() != nullptr)
		columns.push_back(ibRegAttributeColumn(GetRegisterAccountCr()).PlaysInBalance(ibBalanceRole::Dimension));

	// ⭐⭐ THE CORRESPONDENT OF A TURNOVER — the account the row's account moved against, published beside
	// it as the reference publishes it. Synthetic like `Account` above: it is the credit account on the
	// debit pass and the debit account on the credit one. Always in the shape; the ROWS are cut by it only
	// when a query reads it (ibQueryReadColumns) — a turnover of 62 is one row until somebody asks what it
	// moved against.
	const bool withCorrespondent = shape == ibAcctShape::Turnovers && correspondence;
	if (withCorrespondent && GetRegisterAccountCr() != nullptr)
		columns.push_back(ibRegAttributeColumn(GetRegisterAccountCr(), CorrAccountColumnName(), _("Corresponding account"),
		                                       ibRegDerivedColumnId(GetRegisterAccountCr()->GetColumnId())));

	// --- the breakdown ------------------------------------------------------------------------
	// Positional names, the caller's order. The TYPE is the slot's — the chart of characteristic
	// types' own composition — so a column of this table admits exactly what a slot admits.
	// `corr` names the correspondent's breakdown: the credit slots, under `CorrAccountDimension<n>`.
	const auto addBreakdown = [&](bool creditSide, const std::vector<ibValue>& kinds, bool corr) {
		const ibString prefix = SidePrefix(this, shape, creditSide);
		const unsigned int width = BreakdownWidth(this, kinds);
		for (unsigned int no = 0; no < width; no++) {
			// The width never passes the slots (BreakdownWidth), so every column stands on a slot of its own.
			const ibValueMetaObjectAttributeBase* slot = GetAccountDimensionSlot(creditSide, no);
			if (slot == nullptr)
				continue;
			const ibString name = corr ? CorrAccountDimensionColumnName(no + 1) : AccountDimensionColumnName(prefix, no + 1);
			// What the query does not read is no column of this call and cuts no row of it.
			if (!ReadsBreakdown(read, name))
				continue;

			// ⭐ NUMBERED OVER THE SLOT'S REAL metaId, like the account above — a slot has an id of its own,
			// so the column's id is the same in every shape whatever stands before it.

			// ⭐⭐ THE KIND IS PART OF THE KEY, SO IT IS PART OF THE ANSWER.
			//
			// An UNREQUESTED breakdown column is a POSITION, and a position means different things on
			// different accounts: slot 1 is a counterparty on 62 and an item on 41. So every reading
			// that folds groups by the kind column beside the value — one kind per row by construction
			// — and puts it in the key. A shape that then keeps the kind to itself publishes a key it
			// does not report: the value is poured, the kind is dropped on the way (the pour finds no
			// such column and says nothing), and every reader downstream that needs it — the
			// turnovers-only suppression first of all — asks a table that has forgotten.
			//
			// A REQUESTED column needs none of this: it MEANS the kind the caller named, and a second
			// column saying so would be the same answer twice.
			const ibValueMetaObjectAttributeBase* kindSlot = GetAccountDimensionKindSlot(creditSide, no);
			if (kinds.empty() && kindSlot != nullptr)
				columns.push_back(ibTempColumn(name + ibT("Kind"), name + ibT("Kind"),
				                               kindSlot->GetTypeDesc(), ibRegDerivedColumnId(kindSlot->GetColumnId()), GetMetaData())
				                      .StandsFor(kindSlot->GetQueryColumn()));

			// What the slot HOLDS (GetTypeValueDesc), not what it declares: the declaration is the chart's
			// characteristic, one class no value carries, and a column of this table is a plain column with
			// no chart to expand it through — typed by the declaration, it could not be opened in a field
			// picker, offered no value to filter by, and adjusted every counterparty poured into it to
			// nothing (2026-09-15).
			columns.push_back(ibTempColumn(name, name, slot->GetTypeValueDesc(), ibRegDerivedColumnId(slot->GetColumnId()), GetMetaData())
				.StandsFor(slot->GetQueryColumn()).PlaysInBalance(ibBalanceRole::Dimension));
		}
	};
	addBreakdown(/*creditSide*/ false, kindsDr, /*corr*/ false);
	if (bothSides)
		addBreakdown(/*creditSide*/ true, kindsCr, /*corr*/ false);
	else if (withCorrespondent)
		addBreakdown(/*creditSide*/ true, kindsCr, /*corr*/ true);

	// --- the register's own dimensions — the standing cut, the same on every line ---------------
	// ⭐ ONE COLUMN OR TWO, AND THE SHAPE DECIDES WHICH. A reading about ONE ACCOUNT has already chosen
	// a side, so a split dimension appears once, under its own name, and each pass fills it from its own
	// half — the reference's Balance table publishes one Currency, not a pair. A reading whose row is about BOTH
	// sides (a movement line, a pair of accounts) publishes both, because the currency given is not the
	// currency taken.
	const bool bothSidesOnOneRow = (shape == ibAcctShape::Records || shape == ibAcctShape::DrCrTurnovers);
	// The field itself, or — on a row about both sides — its two side attributes when it is kept per side.
	const auto addField = [&](const ibValueMetaObjectAttributeBase* field) {
		const ibValueMetaObjectAttributeBase* debit  = bothSidesOnOneRow ? GetFieldSide(/*creditSide*/ false, field) : nullptr;
		const ibValueMetaObjectAttributeBase* credit = bothSidesOnOneRow ? GetFieldSide(/*creditSide*/ true, field) : nullptr;
		if (debit == nullptr || credit == nullptr) {
			if (read.Reads(field->GetName()))
				columns.push_back(ibRegAttributeColumn(field).PlaysInBalance(ibBalanceRole::Dimension));
			return;
		}
		for (const ibValueMetaObjectAttributeBase* side : { debit, credit })
			if (read.Reads(side->GetName()))
				columns.push_back(ibRegAttributeColumn(side).PlaysInBalance(ibBalanceRole::Dimension));
	};
	for (const auto dimension : GetDimensionArrayObject())
		if (dimension != nullptr)
			addField(dimension);
	// …and the correspondent's half of a dimension kept per side (`CurrencyCorr`): typed as the side, filled
	// from whichever side the correspondent stands on — so an id of its own, like `CorrAccount`.
	if (withCorrespondent)
		for (const auto dimension : GetDimensionArrayObject())
			if (const ibValueMetaObjectAttributeBase* credit = GetFieldSide(/*creditSide*/ true, dimension);
			    credit != nullptr && read.Reads(CorrFieldColumnName(dimension->GetName())))
				columns.push_back(ibRegAttributeColumn(credit, CorrFieldColumnName(dimension->GetName()),
					dimension->GetSynonym() + ibT(" ") + _("corr."), ibRegDerivedColumnId(credit->GetColumnId())));

	// --- the figures --------------------------------------------------------------------------
	//
	// ⭐ TAKEN AS (FIGURE, SIDE) RATHER THAN AS THE SPELLED SUFFIX — because the column owes THREE
	// names and two of them are built from that pair: `Resource1BalanceDr` for a query, and "Amount
	// Balance Dr" for whoever reads the column. Handed the finished suffix, this would have had to
	// recover the side by looking at the last two letters, which is classification by spelling —
	// right until a figure ends in "Cr" for a reason of its own.
	// …and a FOURTH thing the column owes: what it is OF. A figure is of its RESOURCE, and saying so is
	// what lets a field list draw it as one — a balance, a turnover and a gross balance are three
	// readings of one declared figure, and a reader picks them out of the cuts at a glance.
	//
	// 🛑 AND IT IS ONE FIELD — the neighbour's lesson (accumulationRegisterMetadataSchema.cpp: "a column
	// that still calls itself composite is asked for `Quantity_Turnover_N`"), learnt again here. The
	// server roads (GetSourceRelation of the balance, the turnovers, balance-and-turnovers, the Dr/Cr
	// turnovers) project each figure as ONE field; a composite `Amount_TurnoverDr` was spread into
	// `Amount_TurnoverDr_TYPE` / `…_N`, which no projection has. The RAM road never noticed — it pours by
	// name — so only the one-sided register, the one that stood on the server, failed: `-206
	// AMOUNT_TURNOVERDR_TYPE` on the Anglo-Saxon trial balance (2026-09-16). The field is kept under
	// FigureField, which says why not under the name.
	// Each numbered over its resource (ibRegDerivedColumnId, from 1); `figureNo` counts the figures of the resource
	// in hand and starts again with the next one.
	unsigned int figureNo = 0;
	const auto addFigure = [&](const ibValueMetaObjectAttributeBase* resource, const ibString& figure, bool credit) {
		const ibString suffix = ibRegSidedFigure(figure, credit);
		columns.push_back(ibTempColumn(FigureName(resource, suffix), FigureField(resource, suffix),
		                               resource->GetTypeDesc(), ibRegDerivedColumnId(resource->GetColumnId(), ++figureNo), GetMetaData(),
		                               ibRegColumnCaptionOf(resource->GetSynonym(), ibRegSidedCaption(figure, credit)),
		                               ibBackendQueryColumn::Kind::Computed).StandsFor(resource->GetQueryColumn())
		                  .PlaysInBalance(ibRegFigureBalanceRole(figure)));   // the figure's word, not the sided spelling
	};

	// A figure with NO side — one row is a pair of accounts, so there is one number and nothing to
	// tell apart. Same pairing of the names, minus the side.
	const auto addSidelessFigure = [&](const ibValueMetaObjectAttributeBase* resource, const ibString& figure) {
		columns.push_back(ibTempColumn(FigureName(resource, figure), FigureField(resource, figure),
		                               resource->GetTypeDesc(), ibRegDerivedColumnId(resource->GetColumnId(), ++figureNo), GetMetaData(),
		                               ibRegColumnCaptionOf(resource->GetSynonym(), ibRegFigureCaption(figure)),
		                               ibBackendQueryColumn::Kind::Computed).StandsFor(resource->GetQueryColumn())
		                  .PlaysInBalance(ibRegFigureBalanceRole(figure)));
	};

	// ⭐⭐ BALANCED OR NOT, A FIGURE IS REPORTED — what the flag decides is how many numbers it is.
	//
	// It used to decide whether the figure appeared at all: a quantity, being non-balance, was left out
	// of the balance columns and, in places, out of the reading entirely. That was a misreading of the
	// word. "Balance" says the two sides of an entry carry ONE value which they must agree on (the
	// amount); cleared, they carry two — the quantity that left the credit account and the quantity
	// that reached the debit one — and each side then has its own turnover AND its own balance, which
	// is exactly what `…Dr` / `…Cr` are. Excluded, "what is on hand in pieces" could not be asked at
	// all (Max, 2026-09-16: "I must see the debit quantity and the credit quantity, and I don't see it
	// here").
	//
	// The one shape that still differs is the account PAIR: balanced, what moved from that credit to
	// that debit is a single number; split, it is two, because what left is not what arrived.
	for (const auto resource : GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const bool keepsBalance = resource->IsBalanceResource();
		figureNo = 0;
		switch (shape) {
		// ⭐⭐ THREE READINGS OF ONE FIGURE, and the reference publishes all three: the balance as ONE
		// signed number (`<Res>Balance` — what is left, on whichever side it stands), the FOLDED pair
		// (`…Dr` / `…Cr`, the figure a bookkeeper signs), and the GROSS pair (the same before the fold
		// by account type — what each side actually holds). All of them are synthetic columns of this
		// surface: one set of numbers, three ways of reporting it, nothing stored twice.
		// …and a fourth, the EXPANDED pair: the balance split by its keys (ibRegFigure::ExpandedBalance).
		case ibAcctShape::Balance:
			addSidelessFigure(resource, ibRegFigure::Balance);
			addFigure(resource, ibRegFigure::Balance, /*credit*/ false);
			addFigure(resource, ibRegFigure::Balance, /*credit*/ true);
			addFigure(resource, ibRegFigure::GrossBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::GrossBalance, /*credit*/ true);
			addFigure(resource, ibRegFigure::ExpandedBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::ExpandedBalance, /*credit*/ true);
			break;
		case ibAcctShape::Turnovers:
			addSidelessFigure(resource, ibRegFigure::Turnover);
			addFigure(resource, ibRegFigure::Turnover, /*credit*/ false);
			addFigure(resource, ibRegFigure::Turnover, /*credit*/ true);
			// A figure the two sides do not agree on is two numbers on one line — and the correspondent's
			// is published beside the account's. A balanced one would be the same number again.
			if (withCorrespondent && !keepsBalance) {
				addSidelessFigure(resource, ibRegFigure::CorrTurnover);
				addFigure(resource, ibRegFigure::CorrTurnover, /*credit*/ false);
				addFigure(resource, ibRegFigure::CorrTurnover, /*credit*/ true);
			}
			break;
		// One row is a PAIR of accounts. Balanced, that pair moved ONE number and a "TurnoverDr" here
		// would be the same number under a second name; split, it moved two — what left the credit
		// account and what reached the debit one are different things and both are reported.
		case ibAcctShape::DrCrTurnovers:
			if (keepsBalance) {
				addSidelessFigure(resource, ibRegFigure::Turnover);
			}
			else {
				addFigure(resource, ibRegFigure::Turnover, /*credit*/ false);
				addFigure(resource, ibRegFigure::Turnover, /*credit*/ true);
			}
			break;
		// The same three readings of each of the three moments, in the order a person reads them:
		// what was there, what moved, what is left.
		case ibAcctShape::BalanceAndTurnovers:
			addSidelessFigure(resource, ibRegFigure::OpeningBalance);
			addFigure(resource, ibRegFigure::OpeningBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::OpeningBalance, /*credit*/ true);
			addFigure(resource, ibRegFigure::OpeningGrossBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::OpeningGrossBalance, /*credit*/ true);
			addSidelessFigure(resource, ibRegFigure::Turnover);
			addFigure(resource, ibRegFigure::Turnover, /*credit*/ false);
			addFigure(resource, ibRegFigure::Turnover, /*credit*/ true);
			addSidelessFigure(resource, ibRegFigure::ClosingBalance);
			addFigure(resource, ibRegFigure::ClosingBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::ClosingBalance, /*credit*/ true);
			addFigure(resource, ibRegFigure::ClosingGrossBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::ClosingGrossBalance, /*credit*/ true);
			// The expanded pairs of the two edges, numbered after the rest: the columns above keep their ids.
			addFigure(resource, ibRegFigure::OpeningExpandedBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::OpeningExpandedBalance, /*credit*/ true);
			addFigure(resource, ibRegFigure::ClosingExpandedBalance, /*credit*/ false);
			addFigure(resource, ibRegFigure::ClosingExpandedBalance, /*credit*/ true);
			break;
		// A movement line reports the resource ITSELF — it is not folded, so no figure suffix. Under its own
		// attribute, like every other field of the line: the resource, or its two sides when it is kept per
		// side (Max, 2026-09-16: "movements must show debit and credit everywhere, unless it is balanced").
		case ibAcctShape::Records:
			addField(resource);
			break;
		}
	}
	// …and what else its author keeps on a line - a note, a reason: the line is listed as it was written, folded by nothing.
	if (shape == ibAcctShape::Records)
		for (const auto attribute : GetAttributeArrayObject())
			if (attribute != nullptr && read.Reads(attribute->GetName()))
				columns.push_back(ibRegAttributeColumn(attribute));

	});
}

// ============================================================================
// The readings
// ============================================================================

namespace {

// Seed the returned table from the SHAPE — its column ids, names and types. Not invented here: the
// rows must be findable by exactly the columns the source publishes, and a second spelling survives
// only until somebody crosses between the query road and the runtime one.
void SeedFromShape(ibQueryRamTable& table, const std::shared_ptr<const ibBackendQueryable>& shape)
{
	if (shape == nullptr)
		return;
	// Typed by what the column HOLDS (GetTypeValueDesc): a cell of this table receives a stored value, and
	// a column typed by a characteristic's declaration adjusts every counterparty put into it to nothing.
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : shape->GetQueryColumns())
		if (col != nullptr)
			table.AddColumn(col->GetColumnId(), col->GetName(), col->GetTypeValueDesc());
}

// Pour the accumulated rows into the table, dropping the ones where nothing happened.
//
// ⚠ A KEY WHOSE EVERY FIGURE FOLDED TO NOTHING IS NOT A ROW — the same answer the accumulation
// register gives, and for the same reason: a balance of zero is the absence of stock, not a fact
// about it. The rule is "any figure non-zero", so a debit of 10 against a credit of 10 KEEPS the row
// (something did happen there), while a reversal that undid itself does not.
//
// ⚠ …AND IT IS NOT ALWAYS THIS PASS'S JUDGEMENT TO MAKE. A reading that still has a running step to
// perform (opening balances rolled forward through the periods) cannot tell an empty row from a full
// one until the roll has run: a key carried in with stock and untouched in this period has zeros in
// every movement figure and is a perfectly good row. Such a reading pours everything and prunes
// afterwards, which is what `dropEmpty` is for.
void PourRows(ibQueryRamTable& table,
              const std::vector<ibAcctKeyLayout>& layouts,
              const ibAcctRowList& rows,
              bool dropEmpty = true)
{
	if (layouts.empty())
		return;

	// ⭐ THE IDS THE NAMES LAND UNDER ARE FOUND ONCE (#646), not per cell per row: a lookup by name walks the table's
	// columns comparing names, and in the accumulation register's turnovers it stood in 5% of a report over 100 000
	// rows (2026-11-04, Debug). A pass's key names are known up front; a figure's, the first time it is met.
	std::vector<std::vector<ibQueryId>> keyIds(layouts.size());
	for (size_t l = 0; l < layouts.size(); ++l)
		for (const ibString& name : layouts[l].m_columns)
			keyIds[l].push_back(table.ColumnIdByName(name));
	std::map<ibString, ibQueryId> figureIds;
	// One buffer for every row, laid down whole (AppendRow): the figures are numbered below the keys, and set cell by
	// cell each went in ahead of them.
	std::vector<ibQueryId> ids;
	std::vector<ibValue> cells;

	for (const auto& entry : rows) {
		if (dropEmpty) {
			bool anyNonZero = false;
			for (const auto& figure : entry.second.m_figures)
				if (!(figure.second.GetNumber() == ibNumber()))
					anyNonZero = true;
			if (!entry.second.m_figures.empty() && !anyNonZero)
				continue;
		}

		// The names of the PASS that wrote this key, never the first pass's: two passes break down two
		// different sides by two lists the caller chose, and those lists need not be the same length.
		const std::vector<ibQueryId>& keyColumns = keyIds[entry.second.m_layout < layouts.size() ? entry.second.m_layout : 0];

		ids.clear();
		cells.clear();
		for (size_t i = 0; i < keyColumns.size() && i < entry.second.m_key.size(); i++) {
			ids.push_back(keyColumns[i]);
			cells.push_back(entry.second.m_key[i]);
		}
		for (const auto& figure : entry.second.m_figures) {
			auto id = figureIds.find(figure.first);
			if (id == figureIds.end())
				id = figureIds.emplace(figure.first, table.ColumnIdByName(figure.first)).first;
			ids.push_back(id->second);
			cells.push_back(figure.second);
		}
		table.AppendRow(ids, cells);
	}

}

// The key a balance is carried by, as the columns a reading of this shape publishes it under: the account, its
// breakdown, the register's dimensions — those the query reads. `layout` is the breakdown half as described.
std::vector<ibString> BalanceKeyNames(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                                      const std::vector<ibValue>& kinds, const ibQueryReadColumns& read,
                                      std::vector<ibAcctBreakdownColumn>& layout)
{
	std::vector<ibString> names;
	if (reg->GetRegisterAccount() != nullptr)
		names.push_back(PublishedAccountName(reg, shape));

	// The breakdown half, named by THE one rule — the same description the readings that queried for
	// these rows built their keys from, so what they wrote and what is read back cannot be two
	// spellings of one order.
	DescribeBreakdown(reg, shape, /*creditSide*/ false, kinds, read, layout);
	AppendBreakdownNames(layout, names);

	for (const auto dimension : reg->GetDimensionArrayObject())
		if (dimension != nullptr && read.Reads(dimension->GetName()))
			names.push_back(dimension->GetName());
	return names;
}

// Does the query read every column of that key? Then a row is one key — whatever figures it leaves out.
bool ReadsWholeKey(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                   const std::vector<ibValue>& kinds, const ibQueryReadColumns& read)
{
	if (read.m_all)
		return true;
	std::vector<ibAcctBreakdownColumn> readLayout, wholeLayout;
	return BalanceKeyNames(reg, shape, kinds, read, readLayout).size()
		== BalanceKeyNames(reg, shape, kinds, ibQueryReadColumns(), wholeLayout).size();
}

// ⭐⭐ THE EXPANDED PAIR — THE BALANCE SPLIT BY ITS KEYS (ibRegFigure::ExpandedBalance).
//
// One edge of one figure: the row's signed balance there, its two sides before the fold, and the pair the split
// fills. A balance reading has one edge; a balance and turnovers two, and a key's opening is what it enters the
// interval with.
struct ibAcctExpandedEdge
{
	ibString m_balance;
	ibString m_grossDr, m_grossCr;
	ibString m_debit, m_credit;
};

struct ibAcctExpandedFigure
{
	bool               m_opens = false;   // is there an opening edge?
	ibAcctExpandedEdge m_opening;
	ibAcctExpandedEdge m_closing;
};

std::vector<ibAcctExpandedFigure> ExpandedFiguresOf(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape)
{
	std::vector<ibAcctExpandedFigure> figures;
	if (shape != ibAcctShape::Balance && shape != ibAcctShape::BalanceAndTurnovers)
		return figures;
	for (const auto resource : reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		ibAcctExpandedFigure figure;
		if (shape == ibAcctShape::Balance) {
			figure.m_closing = { FigureName(resource, ibRegFigure::Balance),
				FigureName(resource, ibAcctFigure::GrossBalanceDr), FigureName(resource, ibAcctFigure::GrossBalanceCr),
				FigureName(resource, ibAcctFigure::ExpandedBalanceDr), FigureName(resource, ibAcctFigure::ExpandedBalanceCr) };
		}
		else {
			figure.m_opens = true;
			figure.m_opening = { FigureName(resource, ibRegFigure::OpeningBalance),
				FigureName(resource, ibAcctFigure::OpeningGrossBalanceDr), FigureName(resource, ibAcctFigure::OpeningGrossBalanceCr),
				FigureName(resource, ibAcctFigure::OpeningExpandedBalanceDr), FigureName(resource, ibAcctFigure::OpeningExpandedBalanceCr) };
			figure.m_closing = { FigureName(resource, ibRegFigure::ClosingBalance),
				FigureName(resource, ibAcctFigure::ClosingGrossBalanceDr), FigureName(resource, ibAcctFigure::ClosingGrossBalanceCr),
				FigureName(resource, ibAcctFigure::ClosingExpandedBalanceDr), FigureName(resource, ibAcctFigure::ClosingExpandedBalanceCr) };
		}
		figures.push_back(std::move(figure));
	}
	return figures;
}

// Does the query read an expanded figure?
bool ReadsExpandedBalance(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape, const ibQueryReadColumns& read)
{
	for (const ibAcctExpandedFigure& figure : ExpandedFiguresOf(reg, shape))
		for (const ibAcctExpandedEdge* edge : { &figure.m_opening, &figure.m_closing })
			if (!edge->m_debit.IsEmpty() && (read.Reads(edge->m_debit) || read.Reads(edge->m_credit)))
				return true;
	return false;
}

// …and from rows that stand across several keys of the balance? Then the split is made below them — on the server
// (SplitServerRead) or over the rows (ExpandBalanceByKeys).
bool ReadsExpandedAcrossKeys(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                             const std::vector<ibValue>& kinds, const ibQueryReadColumns& read)
{
	return ReadsExpandedBalance(reg, shape, read) && !ReadsWholeKey(reg, shape, kinds, read);
}

// A ROW THAT IS ONE KEY splits its own balance: on the debit what stands above zero, on the credit what stands
// below. A row that keeps no balance (a turnovers-only breakdown) has none to split and stays empty.
void ExpandBalanceByRow(ibQueryRamTable& table, const std::vector<ibAcctExpandedFigure>& figures)
{
	for (const ibAcctExpandedFigure& figure : figures)
		for (const ibAcctExpandedEdge* edge : { &figure.m_opening, &figure.m_closing }) {
			const ibQueryId balanceId = edge->m_balance.IsEmpty() ? 0 : table.ColumnIdByName(edge->m_balance);
			const ibQueryId debitId   = balanceId != 0 ? table.ColumnIdByName(edge->m_debit) : 0;
			const ibQueryId creditId  = balanceId != 0 ? table.ColumnIdByName(edge->m_credit) : 0;
			if (debitId == 0 || creditId == 0)
				continue;
			for (long row = 0; row < table.RowCount(); row++) {
				const ibValue balance = table.GetCell(row, balanceId);
				if (balance.GetType() != TYPE_NUMBER)   // no balance kept here; a zero is a balance
					continue;
				const ibNumber held = balance.GetNumber();
				table.SetCell(row, debitId,  ibValue(held > ibNumber() ? held : ibNumber()));
				table.SetCell(row, creditId, ibValue(held < ibNumber() ? -held : ibNumber()));
			}
		}
}

// ⭐⭐ THE ORDER OF THE MOMENTS — one, for the roll that carries a balance through them and for the split that counts the
// keys standing at each: the period; within one second the beginning of the interval, the documents by the recorder
// and the line, the end of the interval (ibAcctRow::m_boundary). Between documents it is the order a TOTALS fold
// counts moments in (ibMomentBefore), so the row it calls a key's first is the row the roll reached first (2026-09-29).
bool MomentBefore(std::span<const ibValue> a, int boundaryA, std::span<const ibValue> b, int boundaryB)
{
	if (a.empty() || b.empty())
		return false;
	if (const ibDateTime atA = a[0].GetDate(), atB = b[0].GetDate(); atA != atB)
		return atA < atB;
	if (boundaryA != boundaryB)
		return boundaryA < boundaryB;
	const ibValueEqual same;
	for (size_t i = 1; i < a.size() && i < b.size(); ++i)
		if (!same(a[i], b[i]))
			return a[i] < b[i];
	return false;
}

// The moments a reading is cut by: the columns that say one, and which of them are a row wherever a balance stands.
struct ibAcctMoments
{
	std::vector<ibString> m_names;                  // the period, then the recorder and the line at their grain
	bool                  m_everyPeriod = false;    // every period of the calendar
	bool                  m_boundaries  = false;    // the beginning and the end of the interval, read by document
};

// ⭐⭐ A ROW ACROSS SEVERAL KEYS takes the split from below it. `byKeys` is the same reading with every column
// read — one row per key of the balance (and per moment, where the reading is cut by one); `table` is what the
// query reads. Each key's balance goes to the side it stands on, and the sides are added up over the keys of a
// row's group: `keyNames` of both tables say which group a row is of, `allKeyNames` which key.
//
// ⭐ BY MOMENT, A KEY IS COUNTED WHERE IT HAS NO ROW. A reading cut by period or by document has a row of a key
// only where the key moved, and the group's row there still stands on every key of the group. So the keys are
// walked in the order of their moments, each holding what its last row closed with — before its first row, what
// that row opens with — and a group's row is the sides of all of them as they stand: before the moment's rows
// for its opening, after them for its closing.
//
// ⭐ A GROUP THAT NETS TO NOTHING IS STILL A ROW HERE. Two keys standing 100 on opposite sides fold to zero and
// the reading drops the row; expanded, the group holds 100 and 100. Such a row is added with the pair, the gross
// sides and zeros in `otherFigures` — where the reading has no row of the group at all, and at any moment that is a
// row wherever a balance stands (ibAcctMoments).
void ExpandBalanceByKeys(ibQueryRamTable& table, const ibQueryRamTable& byKeys,
                         const std::vector<ibString>& keyNames, const std::vector<ibString>& allKeyNames,
                         const ibAcctMoments& moments, const std::vector<ibAcctExpandedFigure>& figures,
                         const std::vector<ibString>& otherFigures)
{
	if (figures.empty())
		return;

	struct ibEdgeIds { ibQueryId m_balance = 0, m_grossDr = 0, m_grossCr = 0, m_debit = 0, m_credit = 0; };
	struct ibFigureIds { ibEdgeIds m_opening, m_closing; };
	const auto idsOf = [&figures](const ibQueryRamTable& of) {
		std::vector<ibFigureIds> ids;
		const auto edgeIds = [&of](const ibAcctExpandedEdge& edge) {
			ibEdgeIds found;
			if (edge.m_balance.IsEmpty())
				return found;
			found.m_balance = of.ColumnIdByName(edge.m_balance);
			found.m_grossDr = of.ColumnIdByName(edge.m_grossDr);
			found.m_grossCr = of.ColumnIdByName(edge.m_grossCr);
			found.m_debit   = of.ColumnIdByName(edge.m_debit);
			found.m_credit  = of.ColumnIdByName(edge.m_credit);
			return found;
		};
		for (const ibAcctExpandedFigure& figure : figures)
			ids.push_back({ edgeIds(figure.m_opening), edgeIds(figure.m_closing) });
		return ids;
	};
	const std::vector<ibFigureIds> ids = idsOf(table);
	const std::vector<ibFigureIds> keyIds = idsOf(byKeys);

	const auto columnIds = [](const ibQueryRamTable& of, const std::vector<ibString>& names) {
		std::vector<ibQueryId> found;
		for (const ibString& name : names)
			found.push_back(of.ColumnIdByName(name));
		return found;
	};
	const auto valuesOf = [](const ibQueryRamTable& of, long row, const std::vector<ibQueryId>& columns) {
		std::vector<ibValue> values;
		values.reserve(columns.size());
		for (const ibQueryId id : columns)
			values.push_back(id != 0 ? of.GetCell(row, id) : ibValue());
		return values;
	};
	const std::vector<ibQueryId> groupOfRow = columnIds(table, keyNames),    groupOfKey = columnIds(byKeys, keyNames);
	const std::vector<ibQueryId> momentOfRow = columnIds(table, moments.m_names), momentOfKey = columnIds(byKeys, moments.m_names);
	const std::vector<ibQueryId> keyOfKey = columnIds(byKeys, allKeyNames);

	// A row that keeps a balance says so by having one; the others (a turnovers-only breakdown) are no part of this.
	// ⚠ A ZERO IS A BALANCE: a key that enters with 100 and closes at nothing still opens the interval with its 100.
	const auto keepsBalance = [](const ibQueryRamTable& of, long row, const std::vector<ibFigureIds>& ofIds) {
		return ofIds.front().m_closing.m_balance != 0 && of.GetCell(row, ofIds.front().m_closing.m_balance).GetType() == TYPE_NUMBER;
	};

	// One row at its moment: the group's own, or a key's. Read by document, a row with none stands at a boundary of the
	// interval, and a table holds the rows of a key in the order of their moments: the key's first row is at the
	// beginning, a later one at the end (`m_boundary`, as ibAcctRow's).
	struct ibAtMoment { std::vector<ibValue> m_moment; int m_boundary = 0; bool m_ofKey = false; long m_row = 0; };
	const auto boundaryOf = [](const std::vector<ibValue>& moment, bool firstOfKey) {
		return moment.size() > 1 && moment[1].IsEmpty() ? (firstOfKey ? -1 : 1) : 0;
	};
	struct ibGroup { std::vector<ibAtMoment> m_rows; bool m_read = false; };
	std::unordered_map<ibAcctKey, size_t, ibValueSeqHash, ibValueSeqEqual> groupNo;
	std::vector<ibGroup> groups;   // in the order met, so the rows added come out in one order every time
	const auto groupOf = [&](const ibAcctKey& group) -> ibGroup& {
		const auto [found, inserted] = groupNo.try_emplace(group, groups.size());
		if (inserted)
			groups.emplace_back();
		return groups[found->second];
	};
	for (long row = 0; row < table.RowCount(); row++)
		if (keepsBalance(table, row, ids)) {
			ibGroup& group = groupOf(valuesOf(table, row, groupOfRow));
			std::vector<ibValue> moment = valuesOf(table, row, momentOfRow);
			const int boundary = boundaryOf(moment, /*firstOfKey*/ !group.m_read);
			group.m_rows.push_back({ std::move(moment), boundary, false, row });
			group.m_read = true;
		}
	std::unordered_set<ibAcctKey, ibValueSeqHash, ibValueSeqEqual> met;
	for (long row = 0; row < byKeys.RowCount(); row++)
		if (keepsBalance(byKeys, row, keyIds)) {
			std::vector<ibValue> moment = valuesOf(byKeys, row, momentOfKey);
			const int boundary = boundaryOf(moment, /*firstOfKey*/ met.insert(valuesOf(byKeys, row, keyOfKey)).second);
			groupOf(valuesOf(byKeys, row, groupOfKey)).m_rows.push_back({ std::move(moment), boundary, true, row });
		}

	const auto before = [](const ibAtMoment& a, const ibAtMoment& b) {
		return MomentBefore(a.m_moment, a.m_boundary, b.m_moment, b.m_boundary);
	};

	// What one key holds at an edge, and what the keys of a group hold together.
	struct ibHeld { ibNumber m_balance, m_grossDr, m_grossCr; };
	struct ibSides { ibNumber m_debit, m_credit, m_grossDr, m_grossCr; };
	const auto heldAt = [&byKeys](long row, const ibEdgeIds& edge) {
		ibHeld held;
		if (edge.m_balance == 0)
			return held;
		held.m_balance = byKeys.GetCell(row, edge.m_balance).GetNumber();
		held.m_grossDr = byKeys.GetCell(row, edge.m_grossDr).GetNumber();
		held.m_grossCr = byKeys.GetCell(row, edge.m_grossCr).GetNumber();
		return held;
	};
	const auto count = [](ibSides& sides, const ibHeld& held, bool in) {
		const ibNumber debit  = held.m_balance > ibNumber() ? held.m_balance : ibNumber();
		const ibNumber credit = held.m_balance < ibNumber() ? -held.m_balance : ibNumber();
		if (in) {
			sides.m_debit += debit;            sides.m_credit += credit;
			sides.m_grossDr += held.m_grossDr; sides.m_grossCr += held.m_grossCr;
		}
		else {
			sides.m_debit -= debit;            sides.m_credit -= credit;
			sides.m_grossDr -= held.m_grossDr; sides.m_grossCr -= held.m_grossCr;
		}
	};

	const std::vector<ibQueryId> otherIds = columnIds(table, otherFigures);
	std::vector<ibQueryId> addedIds;
	std::vector<ibValue> addedCells;

	for (ibGroup& group : groups) {
		std::stable_sort(group.m_rows.begin(), group.m_rows.end(), before);

		// Every key of the group enters with what its first row opens with.
		std::unordered_map<ibAcctKey, std::vector<ibHeld>, ibValueSeqHash, ibValueSeqEqual> holds;
		std::vector<ibSides> sides(figures.size());
		for (const ibAtMoment& at : group.m_rows) {
			if (!at.m_ofKey)
				continue;
			const auto [found, inserted] = holds.try_emplace(valuesOf(byKeys, at.m_row, keyOfKey));
			if (!inserted)
				continue;
			for (size_t f = 0; f < figures.size(); ++f) {
				found->second.push_back(figures[f].m_opens ? heldAt(at.m_row, keyIds[f].m_opening) : ibHeld());
				count(sides[f], found->second.back(), /*in*/ true);
			}
		}

		for (size_t first = 0; first < group.m_rows.size(); ) {
			size_t last = first + 1;
			while (last < group.m_rows.size() && !before(group.m_rows[first], group.m_rows[last]))
				++last;

			const std::vector<ibSides> opening = sides;
			long keyRow = -1;
			bool read = false;
			for (size_t i = first; i < last; ++i) {
				const ibAtMoment& at = group.m_rows[i];
				if (!at.m_ofKey) {
					read = true;
					continue;
				}
				keyRow = at.m_row;
				std::vector<ibHeld>& held = holds[valuesOf(byKeys, at.m_row, keyOfKey)];
				for (size_t f = 0; f < figures.size(); ++f) {
					count(sides[f], held[f], /*in*/ false);
					held[f] = heldAt(at.m_row, keyIds[f].m_closing);
					count(sides[f], held[f], /*in*/ true);
				}
			}

			const auto pairOf = [](const ibEdgeIds& edge, const ibSides& of, std::vector<ibQueryId>& toIds, std::vector<ibValue>& toCells, bool gross) {
				if (edge.m_debit == 0 || edge.m_credit == 0)
					return;
				toIds.push_back(edge.m_debit);  toCells.push_back(ibValue(of.m_debit));
				toIds.push_back(edge.m_credit); toCells.push_back(ibValue(of.m_credit));
				if (gross && edge.m_grossDr != 0 && edge.m_grossCr != 0) {
					toIds.push_back(edge.m_grossDr); toCells.push_back(ibValue(of.m_grossDr));
					toIds.push_back(edge.m_grossCr); toCells.push_back(ibValue(of.m_grossCr));
				}
			};

			if (read) {
				for (size_t i = first; i < last; ++i) {
					if (group.m_rows[i].m_ofKey)
						continue;
					addedIds.clear();
					addedCells.clear();
					for (size_t f = 0; f < figures.size(); ++f) {
						pairOf(ids[f].m_opening, opening[f], addedIds, addedCells, /*gross*/ false);
						pairOf(ids[f].m_closing, sides[f],   addedIds, addedCells, /*gross*/ false);
					}
					for (size_t c = 0; c < addedIds.size(); ++c)
						table.SetCell(group.m_rows[i].m_row, addedIds[c], addedCells[c]);
				}
			}
			else if (keyRow >= 0 && (!group.m_read || moments.m_everyPeriod || (moments.m_boundaries && group.m_rows[first].m_boundary != 0))) {
				bool stands = false;
				for (size_t f = 0; f < figures.size(); ++f)
					for (const ibSides& of : { opening[f], sides[f] })
						if (!of.m_debit.IsZero() || !of.m_credit.IsZero())
							stands = true;
				if (stands) {
					addedIds.clear();
					addedCells.clear();
					for (size_t c = 0; c < keyNames.size(); ++c)
						if (groupOfRow[c] != 0) {
							addedIds.push_back(groupOfRow[c]);
							addedCells.push_back(byKeys.GetCell(keyRow, groupOfKey[c]));
						}
					for (size_t c = 0; c < momentOfRow.size(); ++c)
						if (momentOfRow[c] != 0) {
							addedIds.push_back(momentOfRow[c]);
							addedCells.push_back(group.m_rows[first].m_moment[c]);
						}
					for (const ibQueryId other : otherIds)
						if (other != 0) {
							addedIds.push_back(other);
							addedCells.push_back(ibValue(ibNumber()));
						}
					for (size_t f = 0; f < figures.size(); ++f) {
						pairOf(ids[f].m_opening, opening[f], addedIds, addedCells, /*gross*/ true);
						pairOf(ids[f].m_closing, sides[f],   addedIds, addedCells, /*gross*/ true);
					}
					table.AppendRow(addedIds, addedCells);
				}
			}
			first = last;
		}
	}
}

} // namespace

// ⭐⭐ A BALANCE IS EVERY MOVEMENT UP TO A MOMENT, FOLDED BY ACCOUNT.
//
// Both sides are always reported — `<Resource>BalanceDr` and `<Resource>BalanceCr` — and they are NOT
// collapsed into one signed number here. Whether they may be collapsed is the ACCOUNT's business
// (active folds to debit, passive to credit, active-passive folds not at all — the same account can
// owe and be owed at once, and "zero" is the one answer that is wrong in a way no formatting can
// undo). That reading of the type is the next step of the arc; the shape it needs is this one.
ibQueryRamTable ibValueMetaObjectAccountingRegister::ComputeBalance(
	const ibRegBound& bound, const ibQueryPredicatePtr& accountDr, const ibQueryPredicatePtr& accountCr,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibValue& condition, const ibQueryReadColumns& read) const
{
	ibQueryRamTable retTable;
	const std::shared_ptr<const ibBackendQueryable> shape = GetShapeQueryable(ibAcctShape::Balance, kindsDr, kindsCr, ibRegFold(), read);
	SeedFromShape(retTable, shape);

	const std::shared_ptr<const ibBackendQueryable> movements = GetQueryable();
	if (movements == nullptr || shape == nullptr)
		return retTable;

	// ⭐ THE ACCOUNTS, AND HOW THEY WERE ASKED FOR. Named IN HIERARCHY, an account brings everything
	// subordinate to it AND reports it under itself — which is the one thing an accounting register
	// does that no other register does. The filter and the fold are two halves of that single word,
	// so they are built together, once, and read by every pass below.
	// ⭐ THE SUBTREE IS READ THROUGH THE ACCOUNT COLUMN, on the MOVEMENTS — deliberately, whichever
	// surface a given pass then reads. What the walk needs is the column's TARGET (the chart of
	// accounts) and the chart's own parent map, and neither depends on whether this pass stands on the
	// totals view or on the lines: the hierarchy is the chart's, not the surface's.
	//
	// ⭐⭐ AND THE ACCOUNT CONDITION IS THE ACCOUNT — the one whose balance is asked — so EVERY PASS reads
	// it on its OWN account column: the debit pass on the debit account, the credit pass on the credit
	// account, both reported under it. The correspondent (a reading that names one) is read on the OPPOSITE
	// column. It was tied to the COLUMN instead of the pass — the account condition always on the debit
	// column — so the credit pass of "the balance of 36" read the credit side of the entries DEBITING 36:
	// its correspondents (70, broken down by item), under their own accounts, and with no breakdown of 36's
	// credit at all. Nothing could see it while a breakdown by kind failed on Firebird (-104); the day it
	// ran, the balance of 36 by counterparty came back as one empty row and six rows of revenue
	// (2026-09-15).
	const ibQueryHierarchyScope scopeAccount = ScopeFromAccountCondition(movements, GetRegisterAccount()->GetQueryColumn(),   accountDr,
		shape->ResolveColumnByName(PublishedAccountName(this, ibAcctShape::Balance)));
	const ibQueryHierarchyScope scopeCorr    = ScopeFromAccountCondition(movements, GetRegisterAccountCr()->GetQueryColumn(), accountCr);
	ibAcctRowList rows;   // insertion-ordered; the map is the index into it
	ibAcctIndex index;
	std::vector<ibAcctKeyLayout> layouts;              // one per pass — see ibAcctKeyLayout

	for (const ibAcctPass& pass : PassesOf(this)) {
		if (pass.m_account == nullptr)
			continue;

		const size_t layoutIndex = layouts.size();

		// ⭐⭐ WHICH SURFACE THIS PASS READS — and the answer is not simply "the totals if they exist".
		//
		// The stored totals are keyed by ONE account per row, which is what makes them small. A question
		// about CORRESPONDENCE ("the balance of 51 against 62") asks about the OTHER account on the same
		// movement, and that account is not in this table — it never was, by construction. So a reading
		// that names a correspondent falls back to the movements, where both are present — in EITHER pass,
		// because the correspondent is the opposite account of both.
		//
		// This is a routing decision, not a limitation quietly admitted: answering it from the totals
		// would mean ignoring the filter and returning a plausible, wrong number.
		const ibQueryPredicatePtr oppositeFilter = accountCr;
		const bool useTotals = HasMaterializedViews() && (!IsCorrespondence() || oppositeFilter == nullptr);

		// This pass is about THE account, on its own side — so it reports under the account's scope.
		const ibQueryHierarchyScope& scope = scopeAccount;
		// The OTHER account of this pass's movements — the correspondent's column. None in a one-sided register.
		const ibValueMetaObjectAttributeBase* opposite = !IsCorrespondence() ? nullptr
			: (pass.m_creditSide ? GetRegisterAccount() : GetRegisterAccountCr());

		// ⭐ WHAT NARROWS THIS PASS, asked of the surface it stands on: "the balance of 51" on this pass's own account
		// column, "…in correspondence with 62" on the other, the condition, and its breakdown half asked of THIS pass's
		// slots. On the totals it rides inside every selection of the read (SideRead); on the movements it is the WHERE.
		const auto selectionOn = [&](const std::shared_ptr<const ibBackendQueryable>& on) {
			ibQueryPredicatePtr selection = AccountCondition(ColumnOn(on, pass.m_account), scopeAccount);
			if (opposite != nullptr)
				selection = AndWith(selection, AccountCondition(ColumnOn(on, opposite), scopeCorr));
			selection = AndWith(selection, ConditionOnPass(this, on, ibAcctShape::Balance, pass.m_creditSide, kindsDr, kindsCr, filter));
			return AndWith(selection, AccountDimensionCondition(this, on, pass.m_creditSide, condition));
		};

		// ⭐ THE TOTALS, READ AS THE SERVER ROAD READS THEM: the years, quarters, months and days up to the moment, and the
		// movements of the day it falls inside (SideRead). A side summed to zero is still a side — the fold by account
		// type below folds only a pair it was handed — so no row is dropped for being zero, as none was.
		std::shared_ptr<const ibBackendQueryable> totals;
		if (const std::shared_ptr<const ibBackendQueryable> view = useTotals ? GetTurnoverViewQueryable(pass.m_creditSide) : nullptr) {
			ibMaterializeReadSpec r;
			r.m_to = bound.m_date;   // a balance is open-ended below: everything up to the moment
			ibRegFillArmCut(r, this, bound);
			totals = SideRead(this, view, pass.m_creditSide, std::move(r), ibMaterializeWhen::UpToTo, selectionOn(view));
		}
		const std::shared_ptr<const ibBackendQueryable> source = totals != nullptr ? totals : movements;
		const std::shared_ptr<const ibBackendQueryColumn> accountCol = ColumnOn(source, pass.m_account);

		ibDataQueryBuilder b;
		b.From(source);
		// ⚠ NOT FILTERED BY THE CALLER'S RIGHTS. A total computed from the rows a particular user
		// happens to see is a wrong total, and a wrong total does not look like an error.
		b.WithAccessPolicy(nullptr);

		// On the movements the moment is an ordinary comparison and the totals' two guards are the reading's to say;
		// the read on the totals says all of it inside.
		if (totals == nullptr) {
			WherePeriodAtMost(b, ColumnOn(source, GetRegisterPeriod()), ColumnOn(source, GetRegisterRecorder()), bound);
			ibRegWhereActive(b, this, source, /*onMovements*/ true);
			WhereSideNamed(b, source, pass.m_account, /*onMovements*/ true);
			if (const ibQueryPredicatePtr selection = selectionOn(source))
				b.Where(selection);
		}

		b.GroupBy(accountCol);

		std::vector<ibAcctBreakdownColumn> breakdown;
		// EACH PASS BREAKS DOWN ITS OWN SIDE, by the kinds asked of THE account: its debit slots in the debit
		// pass, its credit slots in the credit pass. It is one account on two sides, so it is one list.
		AddBreakdown(b, this, source, ibAcctShape::Balance, pass.m_creditSide, kindsDr, /*group*/ true, read, breakdown);

		// …AND ITS OWN SIDE'S DIMENSIONS with it: a non-balance dimension holds a value per side, so the
		// credit pass reads the credit half — on the movements because that is where the credit value
		// is, and on the stored surface because that is the column its rows are keyed by.
		//
		// ⭐ READ BY THE SIDE'S COLUMN, REPORTED UNDER THE DIMENSION — the same split the ACCOUNT makes
		// two lines below, where the credit pass reads `AccountCr` and the key still says `Account`.
		// The two passes fill ONE result, so a pass naming its own halves would publish a second column
		// for what the reading calls one field.
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> dimensions;
		std::vector<ibString> dimensionNames;
		for (const auto dimension : GetDimensionArrayObject())
			if (std::shared_ptr<const ibBackendQueryColumn> here = ColumnOn(source, GetRegisterDimension(pass.m_creditSide, dimension));
			    here != nullptr && read.Reads(dimension->GetName())) {
				b.GroupBy(here);
				dimensions.push_back(here);
				dimensionNames.push_back(dimension->GetName());
			}

		// ⭐ THE FIGURE, ON WHICHEVER SURFACE. A stored total already holds the side apart
		// (`<Res>TurnoverDr` / `TurnoverCr` — that is what the trigger accumulated); the movements hold
		// the raw resource and the side has to be picked out of the row. Same sum, two spellings of what
		// is summed, and nothing above this lambda knows which one it got.
		const auto figureExpr = [&](const ibValueMetaObjectResource* resource, bool credit) -> ibQueryColumnExprPtr {
			if (totals != nullptr) {
				const std::shared_ptr<const ibBackendQueryColumn> stored = source->ResolveColumnByName(
					resource->GetName() + (credit ? ibAcctFigure::TurnoverCr : ibAcctFigure::TurnoverDr));
				return stored != nullptr ? ibQueryColumnExpr::Col(stored) : nullptr;
			}
			return SideFigure(this, resource, credit);
		};

		// Which figures this pass produces: one side in a correspondence register (the side IS the
		// account column it grouped by), both in a one-sided one (told apart by RecordType).
		std::vector<std::pair<ibString, const ibValueMetaObjectAttributeBase*>> figures;
		for (const auto resource : GetResourceArrayObject()) {
			// EVERY figure folds up to a moment, a split one by its own halves — "how much is on hand
			// in pieces" is the same question as "how much in money", asked of a figure that happens to
			// be kept per side. SideFigure reads the side's half; nothing else here changes.
			if (resource == nullptr)
				continue;
			if (pass.m_bothFigures) {
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, figureExpr(resource, false),
				            FigureName(resource, ibAcctFigure::BalanceDr));
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, figureExpr(resource, true),
				            FigureName(resource, ibAcctFigure::BalanceCr));
				figures.push_back({ FigureName(resource, ibAcctFigure::BalanceDr), resource });
				figures.push_back({ FigureName(resource, ibAcctFigure::BalanceCr), resource });
			}
			else {
				const ibString name = FigureName(resource,
					pass.m_creditFigure ? ibAcctFigure::BalanceCr : ibAcctFigure::BalanceDr);
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, figureExpr(resource, pass.m_creditFigure), name);
				figures.push_back({ name, resource });
			}
		}

		// THIS PASS'S NAMES, IN THE ORDER THIS PASS BUILDS ITS KEY.
		std::vector<ibString> keyColumns;
		keyColumns.push_back(PublishedAccountName(this, ibAcctShape::Balance));
		AppendBreakdownNames(breakdown, keyColumns);
		for (const ibString& dimensionName : dimensionNames)
			keyColumns.push_back(dimensionName);

		// The driver's own words reach the caller untouched — this level has nothing truer to say, so
		// there is nothing here to catch.
		ibDataQueryResult sel = b.SelectAggregate();
		while (sel.Next()) {
			std::vector<ibValue> key;
			// ⭐ REPORTED UNDER THE ACCOUNT THAT WAS NAMED. Where the argument named an account IN
			// HIERARCHY, every subordinate account's row is keyed by the named one, so the ten
			// accounts under "work in progress" become its parts rather than ten separate lines.
			// Asked plainly, or not asked at all, this is the row's own account and nothing folds.
			key.push_back(scope.ReportedUnder(sel.GetValue(accountCol)));
			AppendBreakdownValues(sel, breakdown, key);
			for (const auto dimension : dimensions)
				key.push_back(sel.GetValue(dimension));

			const ibAcctKey& identity = key;
			const auto [found, inserted] = index.try_emplace(identity, rows.size());
			if (inserted)
				rows.push_back({ identity, ibAcctRow{ key, {}, layoutIndex } });
			ibAcctRow& row = rows[found->second].second;
			// ⚠ ADDED, NOT ASSIGNED. Several groups now legitimately land on one row: an account named
			// in hierarchy folds its subordinates into itself, and each of them arrives as its own
			// group from the server. Assignment kept the last one and silently dropped the rest —
			// which reads as "this account has the balance of whichever subordinate came last".
			for (const auto& figure : figures) {
				ibValue& cell = row.m_figures[figure.first];
				const ibValue arriving = sel.GetColumn(figure.first);

				cell = cell.IsEmpty() ? arriving : ibValue(cell.GetNumber() + arriving.GetNumber());
			}
		}

		layouts.push_back(ibAcctKeyLayout{ std::move(keyColumns), std::move(breakdown) });
	}

	// ⭐ A BALANCE IS NOT KEPT ALONG EVERY BREAKDOWN. The kinds an account marks "turnovers only" leave
	// the key here, and the rows that then coincide are merged — otherwise the same balance would be
	// reported once per settlement document that touched it.
	FoldOutSummaryOnly(GetChartOfAccounts(), layouts, rows);

	// ⭐ AND NOW THE ACCOUNT SPEAKS. Up to here both sides were computed and kept apart, which is the
	// only honest way to compute them; the fold is a projection applied at READ time, per account, by
	// the type the account declares about itself. An active-passive one folds only on a row that stands on
	// one set of its analytics (AtFullAnalytics) — across its analytics it keeps both sides, which is what
	// it exists for.
	ibAcctTypeCache accountTypes;
	const ibAcctSummaryMap kindsByAccount       = KindsByAccount(GetChartOfAccounts(), /*onlySummary*/ false);
	const ibAcctSummaryMap summaryOnlyByAccount = KindsByAccount(GetChartOfAccounts(), /*onlySummary*/ true);
	// THE NAMES ONCE, NOT PER ROW — the register's resources (GetResourceArrayObject builds the list from the
	// metadata on every call) and their five figure names were spelled again for every row of the reading
	// (2026-11-16 — see the same pass in ComputeTurnover).
	struct ibBalanceNames { ibString m_dr, m_cr, m_grossDr, m_grossCr, m_balance; };
	std::vector<ibBalanceNames> balanceNames;
	for (const auto resource : GetResourceArrayObject())
		if (resource != nullptr)
			balanceNames.push_back({ FigureName(resource, ibAcctFigure::BalanceDr), FigureName(resource, ibAcctFigure::BalanceCr),
				FigureName(resource, ibAcctFigure::GrossBalanceDr), FigureName(resource, ibAcctFigure::GrossBalanceCr),
				FigureName(resource, ibRegFigure::Balance) });
	for (auto& entry : rows) {
		const ibValue account = entry.second.m_key.empty() ? ibValue() : entry.second.m_key.front();
		const int accountType = AccountTypeOf(account, accountTypes);
		const bool oneSet = AtFullAnalytics(account, kindsDr, kindsByAccount, summaryOnlyByAccount);
		for (const ibBalanceNames& name : balanceNames) {
			// ⚠ ONLY WHERE ONE WAS COMPUTED — `m_figures[name]` would CREATE the pair rather than find
			// it, and a figure this pass did not produce would acquire a `BalanceDr` of zero. Absent
			// and zero are different statements; this is the indexing that turns one into the other.
			const auto debit  = entry.second.m_figures.find(name.m_dr);
			const auto credit = entry.second.m_figures.find(name.m_cr);

			// ⭐ THE GROSS PAIR IS TAKEN BEFORE THE FOLD, which is the whole of what makes it gross —
			// the same two numbers, kept as they stood when each side was summed. Taken even where only
			// ONE side was produced (an account that was only ever debited): the missing half is a zero
			// of that side and not a reason to leave the reading blank.
			const ibValue grossDr = debit  != entry.second.m_figures.end() ? debit->second  : ibValue(ibNumber());
			const ibValue grossCr = credit != entry.second.m_figures.end() ? credit->second : ibValue(ibNumber());
			entry.second.m_figures[name.m_grossDr] = grossDr;
			entry.second.m_figures[name.m_grossCr] = grossCr;

			// …and the sideless one, read from the FOLDED pair — what is left, signed, on whichever side
			// it stands. Folded first, because that is the pair every other reading of this row shows.
			if (debit != entry.second.m_figures.end() && credit != entry.second.m_figures.end())
				FoldSideByAccountType(accountType, debit->second, credit->second, oneSet);

			const ibNumber foldedDr = debit  != entry.second.m_figures.end() ? debit->second.GetNumber()  : ibNumber();
			const ibNumber foldedCr = credit != entry.second.m_figures.end() ? credit->second.GetNumber() : ibNumber();
			entry.second.m_figures[name.m_balance] = ibValue(foldedDr - foldedCr);
		}
	}

	// ⭐ A ZERO BALANCE IS NO ROW — judged on the FOLDED pair, as the server road judges it (ibAcctBalanceQueryable):
	// a key debited 2 292 and credited 2 292 has two sides that fold to nothing, and it was handed back as a row of
	// zeros, which code walking the balance booked as an entry of 0 (#711).
	if (!balanceNames.empty())
		std::erase_if(rows, [&balanceNames](const auto& entry) {
			for (const ibBalanceNames& name : balanceNames)
				for (const ibString* side : { &name.m_dr, &name.m_cr }) {
					const auto figure = entry.second.m_figures.find(*side);
					if (figure != entry.second.m_figures.end() && !figure->second.GetNumber().IsZero())
						return false;
				}
			return true;
		});

	PourRows(retTable, layouts, rows);

	// ⭐ AND THE EXPANDED PAIR, AFTER THE FOLD — the split of the balance by its keys. A query that reads the whole key
	// has one key on a row and the row splits itself. One that reads less has rows across several keys: the reading
	// is asked once more with every column read, and the split is added up from there (ExpandBalanceByKeys). A query
	// that does not name the pair pays for neither.
	if (!ReadsExpandedBalance(this, ibAcctShape::Balance, read))
		return retTable;
	const std::vector<ibAcctExpandedFigure> expanded = ExpandedFiguresOf(this, ibAcctShape::Balance);
	if (ReadsWholeKey(this, ibAcctShape::Balance, kindsDr, read)) {
		ExpandBalanceByRow(retTable, expanded);
	}
	else {
		const ibQueryRamTable byKeys = ComputeBalance(bound, accountDr, accountCr, kindsDr, kindsCr, filter, condition, ibQueryReadColumns());
		std::vector<ibAcctBreakdownColumn> readLayout, wholeLayout;
		std::vector<ibString> folded;
		for (const ibBalanceNames& name : balanceNames)
			folded.insert(folded.end(), { name.m_dr, name.m_cr, name.m_balance });
		ExpandBalanceByKeys(retTable, byKeys,
			BalanceKeyNames(this, ibAcctShape::Balance, kindsDr, read, readLayout),
			BalanceKeyNames(this, ibAcctShape::Balance, kindsDr, ibQueryReadColumns(), wholeLayout),
			ibAcctMoments(), expanded, folded);
	}
	return retTable;
}

// Turnovers — the same fold over an INTERVAL rather than up to a moment, optionally cut into periods.
ibQueryRamTable ibValueMetaObjectAccountingRegister::ComputeTurnover(
	const ibRegBound& begin, const ibRegBound& end,
	const ibQueryPredicatePtr& accountDr, const ibQueryPredicatePtr& accountCr,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibRegFold& fold, const ibValue& condition,
	bool byCorrespondent, const ibQueryReadColumns& read) const
{
	ibQueryRamTable retTable;
	const std::shared_ptr<const ibBackendQueryable> shape = GetShapeQueryable(ibAcctShape::Turnovers, kindsDr, kindsCr, fold, read);
	SeedFromShape(retTable, shape);

	const std::shared_ptr<const ibBackendQueryable> movements = GetQueryable();
	if (movements == nullptr || shape == nullptr)
		return retTable;

	const ibString periodName = GetRegisterPeriod() != nullptr ? GetRegisterPeriod()->GetName() : ibString();

	// ⭐⭐ WHAT ONE ROW IS, WHEN THE FOLD STANDS AT A MOVEMENT'S OWN GRAIN.
	//
	// `Recorder` and `Record` are not calendar folds — they ask for a row per DOCUMENT and per LINE.
	// Routed to the movements and then grouped by neither, the reading answered for the whole interval
	// under a word that promised a document per row: one plausible number where tens were asked for.
	// So the movement's identity joins the grouping key, and the shape publishes it (the same rule
	// stated there) — a reader gets the rows the word named, or nothing is called by that word at all.
	const bool atMovementGrain = fold.FromMovements();
	const bool withLineNumber  = fold.HasLineNumber();
	const ibString recorderName = atMovementGrain && GetRegisterRecorder() != nullptr
		? GetRegisterRecorder()->GetName() : ibString();
	const ibString lineName = withLineNumber && GetRegisterLineNumber() != nullptr
		? GetRegisterLineNumber()->GetName() : ibString();
	// A document has a date of its own, so a movement-grained row carries the period too.
	const bool withPeriod = (fold.HasPeriod() || atMovementGrain) && !periodName.IsEmpty();

	ibAcctRowList rows;
	ibAcctIndex index;
	std::vector<ibAcctKeyLayout> layouts;              // one per pass — see ibAcctKeyLayout

	// The accounts as they were ASKED FOR — see ComputeBalance: named in hierarchy, an account brings
	// its subordinates and reports them under itself.
	// ⭐ THE SUBTREE IS READ THROUGH THE ACCOUNT COLUMN, on the MOVEMENTS — deliberately, whichever
	// surface a given pass then reads. What the walk needs is the column's TARGET (the chart of
	// accounts) and the chart's own parent map, and neither depends on whether this pass stands on the
	// totals view or on the lines: the hierarchy is the chart's, not the surface's.
	//
	// ⭐⭐ THE ACCOUNT CONDITION IS THE ACCOUNT, read by every pass on its OWN column; the correspondent on the
	// OPPOSITE one — see ComputeBalance, where the same mistake (the condition tied to the debit column)
	// turned the credit turnover of an account into its correspondents' (2026-09-15).
	const ibQueryHierarchyScope scopeAccount = ScopeFromAccountCondition(movements, GetRegisterAccount()->GetQueryColumn(),   accountDr,
		shape->ResolveColumnByName(PublishedAccountName(this, ibAcctShape::Turnovers)));
	const ibQueryHierarchyScope scopeCorr    = ScopeFromAccountCondition(movements, GetRegisterAccountCr()->GetQueryColumn(), accountCr,
		shape->ResolveColumnByName(CorrAccountColumnName()));

	// ⭐⭐ THE CORRESPONDENT IS STITCHED INTO THE ROW, NOT READ FROM A SECOND TABLE.
	//
	// Each pass groups by its own account AND by the account on the other side of the same postings — the
	// debit pass by the credit account, the credit pass by the debit one — with that side's breakdown and
	// that side's half of every field kept per side. Both passes write the key in one order (account,
	// breakdown, correspondent, its breakdown, dimensions, their other halves, period), so "62 against 51"
	// from the debit pass and "62 against 51" from the credit pass are ONE row with a debit turnover and a
	// credit turnover — the same stitching that makes an account one row without the correspondent.
	//
	// The correspondent's analytics are its slots AS THEY STAND — a turnover takes no list of kinds for them
	// (ibAcctArgs::For), so `kindsCr` arrives empty here. Only in correspondence: a one-sided line never names
	// the other account.
	byCorrespondent = byCorrespondent && IsCorrespondence() && GetRegisterAccountCr() != nullptr;

	for (const ibAcctPass& pass : PassesOf(this)) {
		if (pass.m_account == nullptr)
			continue;

		const size_t layoutIndex = layouts.size();

		// The same routing as the balance: the totals answer unless the question names a correspondent —
		// the OTHER account of the same movement, which a one-account-per-row table does not carry.
		//
		// ⚠ AND ONE MORE CASE BELONGS TO THE MOVEMENTS: a reading finer than the stored grain. Totals
		// are kept per DAY, so a fold below that — an hour; one per recorder, per line — cannot be
		// derived from them at all (ibRegFinerThanStored). Sending it to the totals anyway would answer at the wrong granularity,
		// which is a plausible wrong number rather than an error.
		const ibQueryPredicatePtr oppositeFilter = accountCr;
		const bool finerThanStored = ibRegFinerThanStored(this, fold)
			|| fold.FromMovements() || fold.m_kind == ibRegGranularity::Period;
		// …and a row cut by the correspondent is the movements' too: a stored row has one account.
		const bool useTotals = HasMaterializedViews()
			&& (!IsCorrespondence() || oppositeFilter == nullptr)
			&& !ConditionNamesCorrespondent(this, ibAcctShape::Turnovers, filter)
			&& !finerThanStored
			&& !byCorrespondent;

		// This pass is about THE account, on its own side — so it reports under the account's scope.
		const ibQueryHierarchyScope& scope = scopeAccount;
		// The OTHER account of this pass's movements — the correspondent's column. None in a one-sided register.
		const ibValueMetaObjectAttributeBase* opposite = !IsCorrespondence() ? nullptr
			: (pass.m_creditSide ? GetRegisterAccount() : GetRegisterAccountCr());

		// What narrows this pass, asked of the surface it stands on — see ComputeBalance.
		const auto selectionOn = [&](const std::shared_ptr<const ibBackendQueryable>& on) {
			ibQueryPredicatePtr selection = AccountCondition(ColumnOn(on, pass.m_account), scopeAccount);
			if (opposite != nullptr)
				selection = AndWith(selection, AccountCondition(ColumnOn(on, opposite), scopeCorr));
			selection = AndWith(selection, ConditionOnPass(this, on, ibAcctShape::Turnovers, pass.m_creditSide, kindsDr, kindsCr, filter));
			return AndWith(selection, AccountDimensionCondition(this, on, pass.m_creditSide, condition));
		};

		// ⭐ THE TOTALS OVER AN INTERVAL — whole units from the stored rows, the partial ends from the movements (SideRead).
		// Ask for whole months and the months answer alone; ask noon-to-noon and only the two ends come from the
		// movements. A calendar fold is the read's own grain, so a unit's rows are taken only where they nest in it, and
		// an all-zero row is no turnover — which is also what lets the read leave everything below the interval unread.
		std::shared_ptr<const ibBackendQueryable> totals;
		if (const std::shared_ptr<const ibBackendQueryable> view = useTotals ? GetTurnoverViewQueryable(pass.m_creditSide) : nullptr) {
			ibMaterializeReadSpec r;
			r.m_from         = begin.m_date;
			r.m_to           = end.m_date;
			r.m_dropZeroRows = true;
			if (fold.IsCalendar()) {
				r.m_grain      = ibMaterializeGrain::Calendar;
				r.m_periodUnit = fold.m_unit;
				r.m_fromGrain  = r.m_from.GetType() == TYPE_DATE
					? ibValue(r.m_from.GetDate().BeginOfPeriod(fold.m_unit)) : r.m_from;
			}
			ibRegFillArmCut(r, this, end, begin);
			totals = SideRead(this, view, pass.m_creditSide, std::move(r), ibMaterializeWhen::InRange, selectionOn(view));
		}
		const std::shared_ptr<const ibBackendQueryable> source = totals != nullptr ? totals : movements;
		const std::shared_ptr<const ibBackendQueryColumn> accountCol = ColumnOn(source, pass.m_account);
		const std::shared_ptr<const ibBackendQueryColumn> periodCol  = ColumnOn(source, GetRegisterPeriod());

		ibDataQueryBuilder b;
		b.From(source);
		b.WithAccessPolicy(nullptr);

		// On the movements the interval is two ordinary comparisons — see ComputeBalance.
		if (totals == nullptr) {
			WherePeriodRange(b, periodCol, ColumnOn(source, GetRegisterRecorder()), begin, end);
			ibRegWhereActive(b, this, source, /*onMovements*/ true);
			WhereSideNamed(b, source, pass.m_account, /*onMovements*/ true);
			if (const ibQueryPredicatePtr selection = selectionOn(source))
				b.Where(selection);
		}

		b.GroupBy(accountCol);

		std::vector<ibAcctBreakdownColumn> breakdown;
		// Each pass breaks down its own side by the kinds asked of THE account (see ComputeBalance).
		AddBreakdown(b, this, source, ibAcctShape::Turnovers, pass.m_creditSide, kindsDr, /*group*/ true, read, breakdown);

		// …the correspondent on the other side of the same postings, with ITS breakdown by the kinds asked
		// of the correspondent (see the note above the loop).
		const std::shared_ptr<const ibBackendQueryColumn> corrAccountCol = byCorrespondent ? ColumnOn(source, opposite) : nullptr;
		std::vector<ibAcctBreakdownColumn> corrBreakdown;
		if (corrAccountCol != nullptr) {
			b.GroupBy(corrAccountCol);
			AddBreakdown(b, this, source, ibAcctShape::Turnovers, !pass.m_creditSide, kindsCr, /*group*/ true,
				read, corrBreakdown, /*corr*/ true);
		}

		// …and its own side's dimensions with it, read by the side's column and reported under the
		// dimension — see ComputeBalance. A dimension kept per side then gives its OTHER half to the
		// correspondent (`CurrencyCorr`).
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> dimensions;
		std::vector<ibString> dimensionNames;
		for (const auto dimension : GetDimensionArrayObject())
			if (std::shared_ptr<const ibBackendQueryColumn> here = ColumnOn(source, GetRegisterDimension(pass.m_creditSide, dimension));
			    here != nullptr && read.Reads(dimension->GetName())) {
				b.GroupBy(here);
				dimensions.push_back(here);
				dimensionNames.push_back(dimension->GetName());
			}
		if (corrAccountCol != nullptr)
			for (const auto dimension : GetDimensionArrayObject())
				if (GetFieldSide(/*creditSide*/ true, dimension) != nullptr && read.Reads(CorrFieldColumnName(dimension->GetName())))
					if (std::shared_ptr<const ibBackendQueryColumn> other = ColumnOn(source, GetRegisterDimension(!pass.m_creditSide, dimension))) {
						b.GroupBy(other);
						dimensions.push_back(other);
						dimensionNames.push_back(CorrFieldColumnName(dimension->GetName()));
					}

		// ⭐ THE PERIODICITY IS THE GROUPING KEY OF THE FOLD, not a filter applied after it. A calendar
		// unit TRUNCATES the period; the register's own period groups by the column as it stands; a
		// movement-grained fold groups by it whole (a document happened at one moment); the interval
		// read whole groups by neither and carries no date at all.
		if (periodCol != nullptr) {
			if (fold.IsCalendar())
				b.GroupByExpr(ibQueryColumnExpr::PeriodTrunc(ibQueryColumnExpr::Col(periodCol), fold.m_unit), periodName);
			else if (fold.m_kind == ibRegGranularity::Period || atMovementGrain)
				b.GroupBy(periodCol);
		}

		// …and the movement's own identity, where the fold asked for it.
		const std::shared_ptr<const ibBackendQueryColumn> recorderCol = recorderName.IsEmpty() ? nullptr : ColumnOn(source, GetRegisterRecorder());
		const std::shared_ptr<const ibBackendQueryColumn> lineCol     = lineName.IsEmpty()     ? nullptr : ColumnOn(source, GetRegisterLineNumber());
		if (recorderCol != nullptr)
			b.GroupBy(recorderCol);
		if (lineCol != nullptr)
			b.GroupBy(lineCol);

		// The same two spellings of "what is summed" as the balance uses — stored side columns on the
		// totals, a side picked out of the row on the movements.
		const auto figureExpr = [&](const ibValueMetaObjectResource* resource, bool credit) -> ibQueryColumnExprPtr {
			if (totals != nullptr) {
				const std::shared_ptr<const ibBackendQueryColumn> stored = source->ResolveColumnByName(
					resource->GetName() + (credit ? ibAcctFigure::TurnoverCr : ibAcctFigure::TurnoverDr));
				return stored != nullptr ? ibQueryColumnExpr::Col(stored) : nullptr;
			}
			return SideFigure(this, resource, credit);
		};

		std::vector<std::pair<ibString, const ibValueMetaObjectAttributeBase*>> figures;
		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;
			if (pass.m_bothFigures) {
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, figureExpr(resource, false),
				            FigureName(resource, ibAcctFigure::TurnoverDr));
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, figureExpr(resource, true),
				            FigureName(resource, ibAcctFigure::TurnoverCr));
				figures.push_back({ FigureName(resource, ibAcctFigure::TurnoverDr), resource });
				figures.push_back({ FigureName(resource, ibAcctFigure::TurnoverCr), resource });
			}
			else {
				const ibString name = FigureName(resource,
					pass.m_creditFigure ? ibAcctFigure::TurnoverCr : ibAcctFigure::TurnoverDr);
				b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, figureExpr(resource, pass.m_creditFigure), name);
				figures.push_back({ name, resource });

				// ⭐ …AND WHAT THE CORRESPONDENT MOVED ON THE SAME POSTINGS, where the two sides do not agree on
				// the figure. Said from the correspondent's side, as its own turnover would be: the debit pass
				// (the correspondent on credit) sums the credit half into `CorrTurnoverCr`, the credit pass the
				// debit half into `CorrTurnoverDr`. Read on the movements only — a stored side keeps its own half.
				if (totals == nullptr && !resource->IsBalanceResource() && GetFieldSide(/*creditSide*/ true, resource) != nullptr) {
					const bool corrCredit = !pass.m_creditFigure;
					const ibString corrName = FigureName(resource,
						corrCredit ? ibAcctFigure::CorrTurnoverCr : ibAcctFigure::CorrTurnoverDr);
					b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, SideFigure(this, resource, corrCredit), corrName);
					figures.push_back({ corrName, resource });
				}
			}
		}

		// THIS PASS'S NAMES, IN THE ORDER THIS PASS BUILDS ITS KEY — and the two passes need not agree
		// on the breakdown, so the names go with the rows rather than with the reading.
		std::vector<ibString> keyColumns;
		keyColumns.push_back(PublishedAccountName(this, ibAcctShape::Turnovers));
		AppendBreakdownNames(breakdown, keyColumns);
		if (corrAccountCol != nullptr) {
			keyColumns.push_back(CorrAccountColumnName());
			AppendBreakdownNames(corrBreakdown, keyColumns);
		}
		for (const ibString& dimensionName : dimensionNames)
			keyColumns.push_back(dimensionName);
		if (withPeriod)
			keyColumns.push_back(periodName);
		if (recorderCol != nullptr)
			keyColumns.push_back(recorderName);
		if (lineCol != nullptr)
			keyColumns.push_back(lineName);

		// ⭐ NOTHING DROPS OUT HERE. "Turnovers only" narrows the BALANCE key, never the turnover one —
		// that is the whole point of the flag: a breakdown along which no balance is kept still takes
		// part in turnover, and a reader may unfold by it.
		ibDataQueryResult sel = b.SelectAggregate();
		while (sel.Next()) {
			std::vector<ibValue> key;
			// ⭐ REPORTED UNDER THE ACCOUNT THAT WAS NAMED. Where the argument named an account IN
			// HIERARCHY, every subordinate account's row is keyed by the named one, so the ten
			// accounts under "work in progress" become its parts rather than ten separate lines.
			// Asked plainly, or not asked at all, this is the row's own account and nothing folds.
			key.push_back(scope.ReportedUnder(sel.GetValue(accountCol)));
			AppendBreakdownValues(sel, breakdown, key);
			// The correspondent likewise, under the account named in its own condition.
			if (corrAccountCol != nullptr) {
				key.push_back(scopeCorr.ReportedUnder(sel.GetValue(corrAccountCol)));
				AppendBreakdownValues(sel, corrBreakdown, key);
			}
			for (const auto dimension : dimensions)
				key.push_back(sel.GetValue(dimension));
			// A calendar fold reports the TRUNCATED period, which is an aggregate alias; every other
			// reading of it groups by the column itself and reads it as one.
			// ⚠ AND IT IS A DATE WHATEVER THE PROVIDER HANDED BACK: one that answers a truncated period as text
			// made a second row of every period the calendar then filled in (ComputeBalanceAndTurnover asks
			// which periods a key has by value).
			if (withPeriod) {
				ibValue period = fold.IsCalendar() ? sel.GetColumn(periodName) : sel.GetValue(periodCol);
				if (fold.IsCalendar() && !period.IsEmpty() && period.GetType() != TYPE_DATE)
					period = ibValue(period.GetDate());
				key.push_back(period);
			}
			if (recorderCol != nullptr)
				key.push_back(sel.GetValue(recorderCol));
			if (lineCol != nullptr)
				key.push_back(sel.GetValue(lineCol));

			const ibAcctKey& identity = key;
			const auto [found, inserted] = index.try_emplace(identity, rows.size());
			if (inserted)
				rows.push_back({ identity, ibAcctRow{ key, {}, layoutIndex } });
			ibAcctRow& row = rows[found->second].second;
			// ⚠ ADDED, NOT ASSIGNED. Several groups now legitimately land on one row: an account named
			// in hierarchy folds its subordinates into itself, and each of them arrives as its own
			// group from the server. Assignment kept the last one and silently dropped the rest —
			// which reads as "this account has the balance of whichever subordinate came last".
			for (const auto& figure : figures) {
				ibValue& cell = row.m_figures[figure.first];
				const ibValue arriving = sel.GetColumn(figure.first);

				cell = cell.IsEmpty() ? arriving : ibValue(cell.GetNumber() + arriving.GetNumber());
			}
		}

		layouts.push_back(ibAcctKeyLayout{ std::move(keyColumns), std::move(breakdown) });
	}

	// ⚠ THE NAMES ONCE, NOT PER ROW: the register's resources (GetResourceArrayObject builds the list from the
	// metadata on every call) and six names a resource were spelled again for every row — a year's ledger with
	// correspondence is 40 thousand rows, and that walk was a tenth of reading it (Debug, 2026-11-16).
	struct ibNetNames { ibString m_debit, m_credit, m_into; };
	std::vector<ibNetNames> netNames;
	for (const auto resource : GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		netNames.push_back({ FigureName(resource, ibAcctFigure::TurnoverDr), FigureName(resource, ibAcctFigure::TurnoverCr),
			FigureName(resource, ibRegFigure::Turnover) });
		netNames.push_back({ FigureName(resource, ibAcctFigure::CorrTurnoverDr), FigureName(resource, ibAcctFigure::CorrTurnoverCr),
			FigureName(resource, ibRegFigure::CorrTurnover) });
	}

	// The sideless readings, from the stitched pair: what moved on balance, the account's and the
	// correspondent's. The server road projects the same difference.
	for (auto& entry : rows) {
		std::map<ibString, ibValue>& figures = entry.second.m_figures;
		const auto net = [&figures](const ibString& debit, const ibString& credit, const ibString& into) {
			const auto dr = figures.find(debit);
			const auto cr = figures.find(credit);
			if (dr == figures.end() && cr == figures.end())
				return;
			const ibNumber drNumber = dr != figures.end() ? dr->second.GetNumber() : ibNumber();
			const ibNumber crNumber = cr != figures.end() ? cr->second.GetNumber() : ibNumber();
			figures[into] = ibValue(drNumber - crNumber);
		};
		for (const ibNetNames& names : netNames)
			net(names.m_debit, names.m_credit, names.m_into);
	}

	PourRows(retTable, layouts, rows);
	return retTable;
}

// ⭐⭐ THE CORRESPONDENCE MATRIX — one row per (debit account, credit account) pair.
//
// EXISTS ONLY WHERE A LINE NAMES BOTH SIDES, and that is a decision rather than a gap. A one-sided
// register discards the pairing at WRITE time: three debits and two credits under one recorder are
// five rows, and nothing in them says which debit answered which credit. The old code obtained the
// pair by self-joining the movements on the recorder — which yields M x N pairs and counts each debit
// amount N times. That is not a cheaper equivalent; it is a wrong number that looks like an answer.
ibQueryRamTable ibValueMetaObjectAccountingRegister::ComputeDrCrTurnover(
	const ibRegBound& begin, const ibRegBound& end,
	const ibQueryPredicatePtr& accountDr, const ibQueryPredicatePtr& accountCr,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibRegFold& fold, const ibValue& condition, const ibQueryReadColumns& read) const
{
	ibQueryRamTable retTable;
	if (!IsCorrespondence())
		return retTable;   // the pairing was never written down; see above

	const std::shared_ptr<const ibBackendQueryable> shape = GetShapeQueryable(ibAcctShape::DrCrTurnovers, kindsDr, kindsCr, fold, read);
	SeedFromShape(retTable, shape);

	const std::shared_ptr<const ibBackendQueryable> movements = GetQueryable();
	if (movements == nullptr || shape == nullptr || GetRegisterAccountCr() == nullptr)
		return retTable;

	// The accounts as they were ASKED FOR — see ComputeBalance: named in hierarchy, an account brings
	// its subordinates and reports them under itself.
	// ⭐ THE SUBTREE IS READ THROUGH THE ACCOUNT COLUMN, on the MOVEMENTS — deliberately, whichever
	// surface a given pass then reads. What the walk needs is the column's TARGET (the chart of
	// accounts) and the chart's own parent map, and neither depends on whether this pass stands on the
	// totals view or on the lines: the hierarchy is the chart's, not the surface's.
	const ibQueryHierarchyScope scopeDr = ScopeFromAccountCondition(movements, GetRegisterAccount()->GetQueryColumn(),   accountDr);
	const ibQueryHierarchyScope scopeCr = ScopeFromAccountCondition(movements, GetRegisterAccountCr()->GetQueryColumn(), accountCr);
	ibDataQueryBuilder b;
	b.From(movements);
	b.WithAccessPolicy(nullptr);

	WherePeriodRange(b, GetRegisterPeriod()->GetQueryColumn(), RecorderColumnOf(this), begin, end);
	ibRegWhereActive(b, this, movements, /*onMovements*/ true);
	WhereAccount(b, GetRegisterAccount()->GetQueryColumn(),   scopeDr);
	WhereAccount(b, GetRegisterAccountCr()->GetQueryColumn(), scopeCr);
	WhereCondition(b, this, movements, ibAcctShape::DrCrTurnovers, /*creditSide*/ false, kindsDr, kindsCr, filter);

	// ⭐⭐ A PAIRED ROW HAS TWO SETS OF SLOTS, AND THE CONDITION IS ABOUT THE ROW.
	//
	// A line here names both accounts and files its breakdown twice — once per side — so "the entries
	// on contractor X" is answered by EITHER side carrying it. Asked of the debit slots alone, the
	// credit half of every question was silently dropped; demanded of both, the answer would be almost
	// always empty, because the two sides of a posting rarely keep the same analytics (51 keeps no
	// contractor at all). So the two halves are joined by OR, which is what the question means.
	if (const ibQueryPredicatePtr slots = OrWith(
			AccountDimensionCondition(this, movements, /*creditSide*/ false, condition),
			AccountDimensionCondition(this, movements, /*creditSide*/ true,  condition)))
		b.Where(slots);

	b.GroupBy(GetRegisterAccount()->GetQueryColumn());
	b.GroupBy(GetRegisterAccountCr()->GetQueryColumn());

	std::vector<ibAcctBreakdownColumn> breakdownDr, breakdownCr;
	AddBreakdown(b, this, movements, ibAcctShape::DrCrTurnovers, /*creditSide*/ false, kindsDr, /*group*/ true, read, breakdownDr);
	AddBreakdown(b, this, movements, ibAcctShape::DrCrTurnovers, /*creditSide*/ true,  kindsCr, /*group*/ true, read, breakdownCr);

	// A PAIRED ROW CARRIES BOTH HALVES OF A SPLIT FIELD, and both are reported: the currency given and
	// the currency taken are what make the pair what it is. A balanced one is a single value of the
	// line and appears once. (The reference publishes a debit Currency and a credit Currency here, against a
	// single Organization.)
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> dimensions;
	for (const auto dimension : GetDimensionArrayObject()) {
		if (dimension == nullptr)
			continue;
		for (const bool credit : { false, true }) {
			const std::shared_ptr<const ibBackendQueryColumn> column = GetRegisterDimension(credit, dimension);
			if (column == nullptr || std::find(dimensions.begin(), dimensions.end(), column) != dimensions.end())
				continue;   // a balanced dimension is one column on both sides — grouped once
			if (!read.Reads(column->GetName()))
				continue;
			b.GroupBy(column);
			dimensions.push_back(column);
		}
	}

	// ⭐ THE PERIODICITY IS A KEY OF THE PAIR, as it is of a turnover (ComputeTurnover). This reading always stands on the
	// movements, so every grain is there to group by.
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cuts = GroupByFold(b, this, fold);

	// ONE figure per BALANCED resource: a pair of accounts has no sides of its own — what moved from
	// that credit to that debit is a single number, and calling it TurnoverDr would be the same value
	// twice. A SPLIT figure is two numbers even here, because what left is not what arrived.
	std::vector<ibString> figures;
	for (const auto resource : GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		if (resource->IsBalanceResource()) {
			const ibString name = FigureName(resource, ibAcctFigure::Turnover);
			b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, ibQueryColumnExpr::Col(resource->GetQueryColumn()), name);
			figures.push_back(name);
			continue;
		}
		const ibString debitName  = FigureName(resource, ibAcctFigure::TurnoverDr);
		const ibString creditName = FigureName(resource, ibAcctFigure::TurnoverCr);
		b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, SideFigure(this, resource, /*credit*/ false), debitName);
		b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, SideFigure(this, resource, /*credit*/ true),  creditName);
		figures.push_back(debitName);
		figures.push_back(creditName);
	}

	// ONE PASS, so one layout — a paired row names both accounts at once and breaks both sides down in
	// the same read.
	std::vector<ibAcctKeyLayout> layouts(1);
	std::vector<ibString>& keyColumns = layouts.front().m_columns;
	keyColumns.push_back(GetRegisterAccount()->GetName());
	keyColumns.push_back(GetRegisterAccountCr()->GetName());
	AppendBreakdownNames(breakdownDr, keyColumns);
	AppendBreakdownNames(breakdownCr, keyColumns);
	for (const auto dimension : dimensions) keyColumns.push_back(dimension->GetName());
	for (const auto& cut : cuts) keyColumns.push_back(cut->GetName());

	ibAcctRowList rows;

	ibDataQueryResult sel = b.SelectAggregate();
	while (sel.Next()) {
		std::vector<ibValue> key;
		key.push_back(sel.GetValue(GetRegisterAccount()->GetQueryColumn()));
		key.push_back(sel.GetValue(GetRegisterAccountCr()->GetQueryColumn()));
		AppendBreakdownValues(sel, breakdownDr, key);
		AppendBreakdownValues(sel, breakdownCr, key);
		for (const auto dimension : dimensions) key.push_back(sel.GetValue(dimension));
		// A calendar fold reports the TRUNCATED period, read by its alias; every other grain reads the column.
		for (const auto& cut : cuts) key.push_back(fold.IsCalendar() ? sel.GetColumn(cut->GetName()) : sel.GetValue(cut));

		ibAcctRow row{ key, {}, 0 };
		for (const ibString& figure : figures)
			row.m_figures[figure] = sel.GetColumn(figure);
		rows.push_back({ key, row });
	}

	PourRows(retTable, layouts, rows);
	return retTable;
}

// ⭐⭐ THE SAME READING, ENDED AS A RELATION. Every line above that TOUCHES THE QUERY is repeated here
// and nothing that touches the ROWS is — which is the honest split, because the two endings genuinely
// differ in nothing else.
//
// ⚠ AND IT IS BUILT BY CALLING THE SAME STEPS IN THE SAME ORDER, deliberately, rather than by
// factoring the two into one function with a flag. The reason is what the flag would have to skip:
// the row loop needs the breakdown DESCRIPTIONS (which column reads back which slot), and the
// relation needs none of them — a shared builder would carry that machinery for a caller that throws
// it away, and the day somebody edits one ending, "the same order" is checkable by reading two
// adjacent functions rather than by trusting a boolean.
ibQueryRelPtr ibValueMetaObjectAccountingRegister::BuildDrCrTurnoverRelation(
	const ibRegBound& begin, const ibRegBound& end,
	const ibQueryPredicatePtr& accountDr, const ibQueryPredicatePtr& accountCr,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibRegFold& fold, const ibValue& condition, const ibQueryReadColumns& read) const
{
	if (!IsCorrespondence())
		return nullptr;   // the pairing was never written down

	const std::shared_ptr<const ibBackendQueryable> movements = GetQueryable();
	if (movements == nullptr || GetRegisterAccountCr() == nullptr)
		return nullptr;

	const ibQueryHierarchyScope scopeDr = ScopeFromAccountCondition(movements, GetRegisterAccount()->GetQueryColumn(),   accountDr);
	const ibQueryHierarchyScope scopeCr = ScopeFromAccountCondition(movements, GetRegisterAccountCr()->GetQueryColumn(), accountCr);

	ibDataQueryBuilder b;
	b.From(movements);
	// ⚠ NOT FILTERED BY THE CALLER'S RIGHTS — a total computed from the rows a particular user happens
	// to see is a wrong total, and a wrong total does not look like an error. A relation under a policy
	// would be exactly that: the door folds the reader's restriction into it (BuildRelation).
	b.WithAccessPolicy(nullptr);

	WherePeriodRange(b, GetRegisterPeriod()->GetQueryColumn(), RecorderColumnOf(this), begin, end);
	ibRegWhereActive(b, this, movements, /*onMovements*/ true);
	WhereAccount(b, GetRegisterAccount()->GetQueryColumn(),   scopeDr);
	WhereAccount(b, GetRegisterAccountCr()->GetQueryColumn(), scopeCr);
	WhereCondition(b, this, movements, ibAcctShape::DrCrTurnovers, /*creditSide*/ false, kindsDr, kindsCr, filter);

	if (const ibQueryPredicatePtr slots = OrWith(
			AccountDimensionCondition(this, movements, /*creditSide*/ false, condition),
			AccountDimensionCondition(this, movements, /*creditSide*/ true,  condition)))
		b.Where(slots);

	b.GroupBy(GetRegisterAccount()->GetQueryColumn());
	b.GroupBy(GetRegisterAccountCr()->GetQueryColumn());

	std::vector<ibAcctBreakdownColumn> breakdownDr, breakdownCr;
	AddBreakdown(b, this, movements, ibAcctShape::DrCrTurnovers, /*creditSide*/ false, kindsDr, /*group*/ true, read, breakdownDr);
	AddBreakdown(b, this, movements, ibAcctShape::DrCrTurnovers, /*creditSide*/ true,  kindsCr, /*group*/ true, read, breakdownCr);

	// ⭐ A ROW IS A PAIR, SO A SPLIT FIELD IS BOTH OF ITS COLUMNS — the currency given and the currency
	// taken, the quantity that left and the quantity that arrived. The shape publishes exactly that
	// (`bothSidesOnOneRow`), and a relation that grouped by the debit side alone and summed the debit
	// quantity as the pair's one turnover answered a different question under the right names.
	for (const auto dimension : GetDimensionArrayObject()) {
		if (dimension == nullptr)
			continue;
		const std::shared_ptr<const ibBackendQueryColumn> debit  = GetRegisterDimension(/*creditSide*/ false, dimension);
		const std::shared_ptr<const ibBackendQueryColumn> credit = GetRegisterDimension(/*creditSide*/ true, dimension);
		if (debit != nullptr && read.Reads(debit->GetName()))
			b.GroupBy(debit);
		if (credit != nullptr && credit != debit && read.Reads(credit->GetName()))
			b.GroupBy(credit);   // a balanced dimension is one column on both sides — grouped once
	}

	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cuts = GroupByFold(b, this, fold);

	for (const auto resource : GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		if (resource->IsBalanceResource()) {
			b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, ibQueryColumnExpr::Col(resource->GetQueryColumn()),
				FigureField(resource, ibAcctFigure::Turnover));
			continue;
		}
		b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
			ibQueryColumnExpr::Col(GetRegisterResource(/*creditSide*/ false, resource)),
			FigureField(resource, ibAcctFigure::TurnoverDr));
		b.Aggregate(ibDataQueryBuilder::AggregateFn::Sum,
			ibQueryColumnExpr::Col(GetRegisterResource(/*creditSide*/ true, resource)),
			FigureField(resource, ibAcctFigure::TurnoverCr));
	}

	const ibQueryRelPtr folded = b.BuildRelation();
	const std::shared_ptr<const ibBackendQueryable> published = GetShapeQueryable(ibAcctShape::DrCrTurnovers, kindsDr, kindsCr, fold, read);
	if (folded == nullptr || published == nullptr)
		return folded;

	// ⭐⭐ THE RELATION ANSWERS UNDER THE NAMES THE SHAPE PUBLISHES — and a GROUP BY writes three kinds of
	// name that are not those. A key column comes out under its own fields, which is right for the
	// accounts and the dimensions and wrong for a SLOT, published as `AccountDimensionDr1`; a slot asked
	// for BY KIND and every sum come out under the statement's own spelling (ibSqlAliasOf — `out_…`).
	// Read by the published names, the sums came back as zero and a walk through the account refused
	// the statement (measured 2026-09-16 — this road had not been read through since the names moved).
	const ibString inner = ibT("drcr");
	std::unordered_map<ibString, ibString> labelOf;   // published field -> what the statement wrote
	std::vector<ibAcctServerKey> slots;
	for (const std::vector<ibAcctBreakdownColumn>* side : { &breakdownDr, &breakdownCr })
		for (const ibAcctBreakdownColumn& column : *side) {
			if (column.m_byKind) {
				if (std::shared_ptr<const ibBackendQueryColumn> out = published->ResolveColumnByName(column.m_alias))
					for (const ibColumnSlot& slot : DescribeColumnLayout(*out))
						labelOf[slot.m_name] = ibSqlAliasOf(out->GetPhysicalName()) + ibFieldSuffix(slot.m_role);
				continue;
			}
			if (column.m_kindSlot != nullptr)
				PairByRole(slots, column.m_kindSlot, published->ResolveColumnByName(column.m_kindAlias));
			if (column.m_slot != nullptr)
				PairByRole(slots, column.m_slot, published->ResolveColumnByName(column.m_alias));
		}
	for (const ibAcctServerKey& key : slots)
		labelOf[key.m_published] = key.m_stored;
	// A truncated period is a computed key, written under the statement's spelling of its alias.
	if (fold.IsCalendar())
		for (const std::shared_ptr<const ibBackendQueryColumn>& cut : cuts)
			for (const ibColumnSlot& slot : DescribeColumnLayout(*cut))
				labelOf[slot.m_name] = ibSqlAliasOf(cut->GetName());
	for (const auto resource : GetResourceArrayObject())
		if (resource != nullptr)
			for (const ibString& figure : { ibString(ibAcctFigure::Turnover), ibString(ibAcctFigure::TurnoverDr), ibString(ibAcctFigure::TurnoverCr) })
				labelOf[FigureField(resource, figure)] = ibSqlAliasOf(FigureField(resource, figure));

	std::vector<ibQueryProjItem> projection;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : published->GetQueryColumns())
		for (const ibColumnSlot& slot : DescribeColumnLayout(*column)) {
			const auto found = labelOf.find(slot.m_name);
			projection.push_back({ ibCol(inner, found != labelOf.end() ? found->second : slot.m_name), slot.m_name });
		}
	const ibQueryRelPtr renamed = ibProject(ibSubquery(folded, inner), std::move(projection));

	// Each figure with the resource it is of and the side that judges it: the debit turnover by the debit
	// account, the credit one by the credit account, a pair's single turnover by either (ReportFiguresAsKept).
	// (One pair is one row of the GROUP BY above: an empty value is stored one way. Until 2026-11-18 it was
	// two — an untagged cell and the typed empty — and the pairs were summed again by the key as read.)
	struct ibPairFigure { const ibValueMetaObjectResource* m_resource; int m_side; };   // 0 either, 1 Dr, 2 Cr
	std::map<ibString, ibPairFigure> figureOf;
	for (const auto resource : GetResourceArrayObject())
		if (resource != nullptr) {
			figureOf[FigureField(resource, ibAcctFigure::Turnover)]   = { resource, 0 };
			figureOf[FigureField(resource, ibAcctFigure::TurnoverDr)] = { resource, 1 };
			figureOf[FigureField(resource, ibAcctFigure::TurnoverCr)] = { resource, 2 };
		}

	// …AND A FIGURE IS EMPTY WHERE ITS ACCOUNT KEEPS NO SUCH ACCOUNTING. A pair has two accounts, so the
	// chart is joined twice.
	const ibValueMetaObjectChartOfAccounts* chart = GetChartOfAccounts();
	const bool byAccount  = AnyFigureKeptByKind(this);
	const bool byBreakdown = AnyFigureKeptByBreakdown(this);
	if ((!byAccount && !byBreakdown) || chart == nullptr || chart->GetDataReference() == nullptr || chart->GetQueryable() == nullptr)
		return renamed;

	const ibString pairs = ibT("drcr_k"), debitChart = ibT("drcr_ad"), creditChart = ibT("drcr_ac");
	const ibString chartTable = chart->GetQueryable()->GetQueryTableName();
	const std::shared_ptr<const ibBackendQueryColumn> chartRef = chart->GetDataReference()->GetQueryColumn();
	ibQueryRelPtr withCharts = ibSubquery(renamed, pairs);
	if (byAccount)
		withCharts = ibJoin(
			ibJoin(withCharts, ibScan(chartTable, debitChart),
				ibRegSameValueIR(GetRegisterAccount()->GetQueryColumn(), pairs, chartRef, debitChart), ibQueryJoinType::Left),
			ibScan(chartTable, creditChart),
			ibRegSameValueIR(GetRegisterAccountCr()->GetQueryColumn(), pairs, chartRef, creditChart), ibQueryJoinType::Left);
	// …and each side's breakdown slots to ITS account's kinds rows: the debit slots belong to the debit account.
	std::vector<ibString> breakdownsDr, breakdownsCr;
	if (byBreakdown) {
		withCharts = JoinBreakdownKinds(this, withCharts, GetRegisterAccount()->GetQueryColumn(), pairs,
			SlotKindsOf(this, published, ibAcctShape::DrCrTurnovers, /*creditSide*/ false, kindsDr, read), ibT("drcr_sd"), breakdownsDr);
		withCharts = JoinBreakdownKinds(this, withCharts, GetRegisterAccountCr()->GetQueryColumn(), pairs,
			SlotKindsOf(this, published, ibAcctShape::DrCrTurnovers, /*creditSide*/ true, kindsCr, read), ibT("drcr_sc"), breakdownsCr);
	}

	std::vector<ibQueryProjItem> judged;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : published->GetQueryColumns())
		for (const ibColumnSlot& slot : DescribeColumnLayout(*column)) {
			const ibQueryExprPtr value = ibCol(pairs, slot.m_name);
			const auto figure = figureOf.find(slot.m_name);
			if (figure == figureOf.end()) {
				judged.push_back({ value, slot.m_name });
				continue;
			}
			const ibQueryExprPtr byDebit  = BothKept(byAccount ? KindKeptOnServer(this, figure->second.m_resource, debitChart) : nullptr,
				KeptByBreakdownOnServer(this, figure->second.m_resource, breakdownsDr));
			const ibQueryExprPtr byCredit = BothKept(byAccount ? KindKeptOnServer(this, figure->second.m_resource, creditChart) : nullptr,
				KeptByBreakdownOnServer(this, figure->second.m_resource, breakdownsCr));
			const ibQueryExprPtr kept = figure->second.m_side == 1 ? byDebit
				: figure->second.m_side == 2 ? byCredit
				: (byDebit && byCredit ? ibBinOp(ibQueryBinOp::Or, byDebit, byCredit) : nullptr);
			judged.push_back({ FigureWhereKept(kept, value), slot.m_name });
		}
	return ibProject(withCharts, std::move(judged));
}

// ⭐ OPENING, TURNOVER, CLOSING — three questions of the same data, in one row.
//
// The opening balance is the balance as it stood entering the interval, the turnover is what moved
// inside it, and the closing is the two put together. With a periodicity asked for, each period opens
// where the previous one closed — a running step that walks PERIODS (tens), not movements, and it is
// the SAME fold the accumulation register uses (FoldBalancesForward, deliberately not a private helper
// of one register: an accumulation register signs its movements by record type and this one by side,
// but by the time rows reach the fold that difference is already spent).
ibQueryRamTable ibValueMetaObjectAccountingRegister::ComputeBalanceAndTurnover(
	const ibRegBound& begin, const ibRegBound& end,
	const ibQueryPredicatePtr& accountDr, const ibQueryPredicatePtr& accountCr,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibRegFold& fold, ibTurnoverFillMethod fill, const ibValue& condition,
	const ibQueryReadColumns& read) const
{
	ibQueryRamTable retTable;
	const std::shared_ptr<const ibBackendQueryable> shape = GetShapeQueryable(ibAcctShape::BalanceAndTurnovers, kindsDr, kindsCr, fold, read);
	SeedFromShape(retTable, shape);
	if (shape == nullptr)
		return retTable;

	// The opening balance is a BALANCE READING at the interval's lower edge — the same function, asked
	// one moment earlier. Written as a call rather than as a fourth copy of the aggregate: two spellings
	// of "the balance entering this interval" is how the opening and the closing come to disagree.
	//
	// ⚠ THE WHOLE QUESTION TRAVELS, the condition included. Its breakdown half is asked of the slots
	// per side, so it has to reach the reading that knows which side it is on — dropped here, the
	// opening answered a wider question than the turnover and the closing was the difference of two
	// different reports.
	ibRegBound openingAt;
	openingAt.m_date      = begin.m_date;
	openingAt.m_excluding = !begin.m_excluding;   // the balance BEFORE the interval starts
	const ibQueryRamTable opening = begin.IsEmpty()
		? ibQueryRamTable()
		: ComputeBalance(openingAt, accountDr, accountCr, kindsDr, kindsCr, filter, condition, read);

	const ibQueryRamTable turnover = ComputeTurnover(begin, end, accountDr, accountCr,
	                                                 kindsDr, kindsCr, filter, fold, condition, /*byCorrespondent*/ false, read);

	// ⭐⭐ TWO IDENTITIES, AND THEY ANSWER TWO DIFFERENT QUESTIONS.
	//
	//   the BALANCE key   the account, its breakdown, the register's dimensions. What a balance is
	//                     carried BY. An opening balance has no period and no document, so this is the
	//                     key it is found by, and the key the running roll carries forward.
	//   the ROW key       that, plus whatever makes one output ROW — the period a fold cuts the
	//                     interval into, and the movement's own identity where the fold stands at that
	//                     grain. Two periods of one account are two rows and must be told apart.
	//
	// ⚠ BOTH ARE COMPLETE BEFORE ANYTHING READS BY THEM. Appended afterwards, a period column is
	// missing from every key already built — every period of a key then lands on one row (the last one
	// written wins) and the column the periodicity was asked for is never filled at all.
	std::vector<ibAcctBreakdownColumn> layout;
	const std::vector<ibString> keyColumns = BalanceKeyNames(this, ibAcctShape::BalanceAndTurnovers, kindsDr, read, layout);

	const ibString periodName = GetRegisterPeriod() != nullptr ? GetRegisterPeriod()->GetName() : ibString();
	const bool withPeriod = (fold.HasPeriod() || fold.FromMovements()) && !periodName.IsEmpty();

	std::vector<ibString> rowColumns = keyColumns;
	if (withPeriod)
		rowColumns.push_back(periodName);
	if (fold.FromMovements() && GetRegisterRecorder() != nullptr)
		rowColumns.push_back(GetRegisterRecorder()->GetName());
	if (fold.HasLineNumber() && GetRegisterLineNumber() != nullptr)
		rowColumns.push_back(GetRegisterLineNumber()->GetName());

	const auto cellByName = [](const ibQueryRamTable& table, long row, const ibString& name) {
		for (const ibQueryRamColumn& col : table.Columns())
			if (col.m_name == name)
				return table.GetCell(row, col.m_id);
		return ibValue();
	};

	// The identity of a row over a NAMED list of columns. A column the table does not carry contributes
	// an EMPTY value rather than nothing at all — which is what lets the opening (which has no period
	// and no document) be found by the balance key while the two lists stay the same length.
	// The key of a row as the TUPLE OF ITS VALUES — what the balance seed and the fold both index by
	// (ibBalanceOpening / ibValueSeqHash). No text conversion: the values are compared as values.
	const auto identityValuesOf = [&](const ibQueryRamTable& table, long row, const std::vector<ibString>& names) {
		std::vector<ibValue> values;
		values.reserve(names.size());
		for (const ibString& name : names)
			values.push_back(cellByName(table, row, name));
		return values;
	};
	// Opening balances by the BALANCE key, so a row that carried stock in but saw no movement still reports.
	std::unordered_map<ibAcctKey, long, ibValueSeqHash, ibValueSeqEqual> openingByKey;
	for (long row = 0; row < opening.RowCount(); row++)
		openingByKey[identityValuesOf(opening, row, keyColumns)] = row;

	ibAcctRowList rows;
	ibAcctIndex index;

	std::vector<ibAcctKeyLayout> layouts(1);
	layouts.front().m_columns   = rowColumns;
	layouts.front().m_breakdown = layout;

	const auto rowFor = [&](const ibAcctKey& identity, const std::vector<ibValue>& key) -> ibAcctRow& {
		const auto [found, inserted] = index.try_emplace(identity, rows.size());
		if (inserted)
			rows.push_back({ identity, ibAcctRow{ key, {}, 0 } });
		return rows[found->second].second;
	};

	const auto keyValues = [&](const ibQueryRamTable& table, long row) {
		std::vector<ibValue> key;
		for (const ibString& name : rowColumns)
			key.push_back(cellByName(table, row, name));
		return key;
	};

	// ⭐⭐ A TURNOVERS-ONLY BREAKDOWN SHOWS NO BALANCE — only the movement part of the period.
	//
	// It is stated here rather than left to happen: the opening reading has already dropped those
	// breakdowns from its key, so a turnover row that carries one would simply fail to find its opening
	// and report zeros. Same numbers, but by accident — and an accident holds only until somebody makes
	// the keys line up again. So the row is ASKED whether it stands on a turnovers-only breakdown, and
	// if it does, the balance columns stay empty on purpose: along that cut no balance is kept, and a
	// zero would claim one was and came to nothing.
	//
	// ⭐ AND THE KIND IS ASKED OF THE LAYOUT, which is the only place that knows it. A column selected
	// BY a kind MEANS that kind and says so itself; a column left to the account was grouped by its
	// kind column and reports it under that column's own alias. Spelling `<name>Kind` out here a second
	// time is how the question came to be asked of a column the shape did not publish — no error, no
	// row, just a flag that never fired.
	const ibAcctSummaryMap summaryOnlyByAccount = KindsByAccount(GetChartOfAccounts(), /*onlySummary*/ true);
	const auto standsOnTurnoversOnly = [&](const ibQueryRamTable& table, long row) {
		static const ibAcctKindSet s_none;
		const ibValue account = GetRegisterAccount() != nullptr
			? cellByName(table, row, PublishedAccountName(this, ibAcctShape::BalanceAndTurnovers)) : ibValue();
		const auto foundKinds = summaryOnlyByAccount.find(account);
		const ibAcctKindSet& summaryOnly = foundKinds != summaryOnlyByAccount.end() ? foundKinds->second : s_none;
		if (summaryOnly.empty())
			return false;

		for (const ibAcctBreakdownColumn& column : layout) {
			const ibValue kind = column.m_byKind
				? column.m_requestedKind
				: (column.m_kindAlias.IsEmpty() ? ibValue() : cellByName(table, row, column.m_kindAlias));
			if (kind.IsEmpty() || !summaryOnly.contains(kind))
				continue;
			// …and an entry that left the value empty stands on it all the same: "no flow named" is a turnover of the
			// breakdown, as the server takes it. Taken for a balance's own row, a desk that ended at 75 closed at 5
			// (2026-12-29). A kind asked for and carried by no slot of the row is NULL: the row is not on it.
			const ibValue value = cellByName(table, row, column.m_alias);
			if (!column.m_byKind || (!value.IsNull() && value.GetType() != ibValueTypes::TYPE_EMPTY))
				return true;
		}
		return false;
	};

	// The rows of one balance key, kept together: the running roll below walks them, and it can only
	// walk what is grouped. `balanceless` runs parallel to `rows` — a row standing on a turnovers-only
	// breakdown keeps no balance and must not be rolled one forward either.
	std::unordered_map<ibAcctKey, std::vector<size_t>, ibValueSeqHash, ibValueSeqEqual> byKey;
	std::vector<bool> balanceless;

	for (long row = 0; row < turnover.RowCount(); row++) {
		const ibAcctKey identity   = identityValuesOf(turnover, row, rowColumns);
		const ibAcctKey balanceKey = identityValuesOf(turnover, row, keyColumns);
		const bool turnoversOnlyRow = standsOnTurnoversOnly(turnover, row);

		const size_t before = rows.size();
		ibAcctRow& out = rowFor(identity, keyValues(turnover, row));
		if (rows.size() != before) {
			byKey[balanceKey].push_back(rows.size() - 1);
			balanceless.push_back(turnoversOnlyRow);
		}

		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;
			const ibValue turnDr = cellByName(turnover, row, FigureName(resource, ibAcctFigure::TurnoverDr));
			const ibValue turnCr = cellByName(turnover, row, FigureName(resource, ibAcctFigure::TurnoverCr));

			// EVERY figure has a balance — a split one keeps it per side, which is what these columns
			// are (§ the shape). What still has none is a TURNOVERS-ONLY breakdown: nothing is carried
			// along it by declaration, and a zero there would say a balance was kept and came to
			// nothing.
			// ⚠ THE OPENING IS CARRIED IN GROSS. The balance reading has already folded its pair by the account's
			// type; taken folded, a receivable and a payable of one row entered here as their difference, the
			// closing added the turnovers to that, and the gross pair reported below was a net one (the RAM road's
			// `OpeningGrossBalanceDr` of 36 was 1140 where 31140 stood — measured 2026-09-17). The fold is
			// applied once, at the end, to the pair as it stands.
			ibValue openDr, openCr;
			const auto found = openingByKey.find(balanceKey);
			if (!turnoversOnlyRow && found != openingByKey.end()) {
				openDr = cellByName(opening, found->second, FigureName(resource, ibAcctFigure::GrossBalanceDr));
				openCr = cellByName(opening, found->second, FigureName(resource, ibAcctFigure::GrossBalanceCr));
			}

			// The turnover part is always reported; the balance columns are left EMPTY along a
			// turnovers-only breakdown — no balance is kept there, and a zero would say one was kept
			// and came to nothing.
			out.m_figures[FigureName(resource, ibAcctFigure::TurnoverDr)] = turnDr;
			out.m_figures[FigureName(resource, ibAcctFigure::TurnoverCr)] = turnCr;
			if (turnoversOnlyRow)
				continue;

			// The interval's opening on every row of the key; the roll below corrects each period to
			// the one before it, and where there is no periodicity there is nothing to correct.
			out.m_figures[FigureName(resource, ibAcctFigure::OpeningBalanceDr)] = openDr;
			out.m_figures[FigureName(resource, ibAcctFigure::OpeningBalanceCr)] = openCr;
			out.m_figures[FigureName(resource, ibAcctFigure::ClosingBalanceDr)] = ibValue(openDr.GetNumber() + turnDr.GetNumber());
			out.m_figures[FigureName(resource, ibAcctFigure::ClosingBalanceCr)] = ibValue(openCr.GetNumber() + turnCr.GetNumber());
		}
	}

	// A key that carried a balance IN and saw nothing move is still a row — it is exactly the row a
	// report shows as "opening = closing". Judged by the movements alone, every one of those vanishes.
	//
	// ⚠ ASKED OF THE BALANCE KEY. With a periodicity the row identities carry a period the opening
	// never has, so no opening would ever be recognised as already reported and every one of them
	// would come back a second time as a period-less duplicate.
	//
	// ⭐ AND WITH A CALENDAR PERIODICITY IT STANDS IN THE FIRST PERIOD OF THE INTERVAL — the period the
	// balance is carried into. Built from the opening, which has no period, it used to come out with an
	// empty one (measured 2026-09-16: fixed assets on 10 read by month from August).
	const bool everyPeriod = withPeriod && fold.m_kind == ibRegGranularity::Calendar && !fold.FromMovements()
		&& begin.m_date.GetType() == TYPE_DATE;
	const ibDateTime firstPeriod = everyPeriod ? begin.m_date.GetDate().BeginOfPeriod(fold.m_unit) : ibDateTime();
	// …and at movement grain (Recorder / Record) at the interval's beginning, as the accumulation register stands
	// it: no document wrote the row, but a report by period still has to find it somewhere — with no date it
	// made a month heading of its own with none (2026-09-29, the ROLE battery).
	const bool atBeginning = withPeriod && fold.FromMovements() && begin.m_date.GetType() == TYPE_DATE;
	// ⭐⭐ THE BOUNDARIES OF THE INTERVAL, WHERE THEY WERE ASKED FOR (#985). Read by document, a key that enters the
	// interval with a balance is a row at the beginning only when nothing moves on it — the one above — and the
	// reading never says what a key leaves with. `MovementsAndBoundaries` makes both rows for every key: at the
	// beginning what it enters with, at the end (below) what it leaves with, turnovers nothing. By a calendar
	// period every period where a balance stands is a row already, and the word changes nothing there.
	const bool boundaries = fill == eTurnoverMovementsAndBoundaries && withPeriod && fold.FromMovements();
	for (const auto& entry : openingByKey) {
		if (byKey.contains(entry.first) && !(boundaries && atBeginning))
			continue;

		ibAcctKey identity = entry.first;
		std::vector<ibValue> key = keyValues(opening, entry.second);
		if (everyPeriod) {
			identity.push_back(ibValue(firstPeriod));
			if (keyColumns.size() < key.size())
				key[keyColumns.size()] = ibValue(firstPeriod);
		}
		else if (atBeginning) {
			identity.push_back(begin.m_date);
			if (keyColumns.size() < key.size())
				key[keyColumns.size()] = begin.m_date;
		}

		const size_t before = rows.size();
		ibAcctRow& out = rowFor(identity, key);
		if (rows.size() != before) {
			byKey[entry.first].push_back(rows.size() - 1);
			balanceless.push_back(false);
			if (atBeginning)
				out.m_boundary = -1;
		}
		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;
			const ibValue openDr = cellByName(opening, entry.second, FigureName(resource, ibAcctFigure::GrossBalanceDr));   // gross — see above
			const ibValue openCr = cellByName(opening, entry.second, FigureName(resource, ibAcctFigure::GrossBalanceCr));
			out.m_figures[FigureName(resource, ibAcctFigure::OpeningBalanceDr)] = openDr;
			out.m_figures[FigureName(resource, ibAcctFigure::OpeningBalanceCr)] = openCr;
			out.m_figures[FigureName(resource, ibAcctFigure::ClosingBalanceDr)] = openDr;
			out.m_figures[FigureName(resource, ibAcctFigure::ClosingBalanceCr)] = openCr;
		}
	}

	// ⭐⭐ EVERY PERIOD OF THE INTERVAL, FOR EVERY KEY — and the pruning at the end decides which of them is a
	// row (Max, 2026-09-16: "if a month has no turnover but has balances, you must show them with zero
	// turnovers — in effect nothing changed; if there are no balances and no turnovers, there is nothing to output").
	//
	// A key that stood still through March has no March row in what was read, and a report then shows
	// February and April side by side as though nothing existed in between — wrong in the one way this
	// table exists to prevent, because what a balance says about an empty period is precisely that it did
	// not change. So the missing periods are added with zero turnover and no balance of their own; the
	// roll below carries the previous closing into each, and a period whose balance and turnover are all
	// zero is dropped by the pruning after it — a closed account reports nothing.
	//
	// ⚠ ADDED BEFORE THE ORDERING, NOT AFTER IT. The roll walks the rows of a key in the order they are
	// poured; rows appended to the table after the pour were walked last whatever their period, and a
	// March row filled after April carried April's closing. That is how the boundaries option used to do
	// it, and it is the reason this is the one place the periods are filled now.
	// Only between two ends: with no upper one there is no last period to stop at, and the loop below would
	// walk the calendar for ever — the server road does not invent periods there either.
	// ⭐⭐ THE BALANCE OF A TURNOVERS-ONLY BREAKDOWN STILL MOVES. Its turnovers are reported by the breakdown and its
	// balance without it — and the balance row CLOSES ON THOSE TURNOVERS, or the reading says the account ended
	// where it began: 36 kept by counterparty "turnovers only" read 29 580 at the end of September while its balance
	// was 44 880 (measured 2026-09-17). So each such row lends its turnovers to the balance row of its key with the
	// breakdown left out — built here if nothing else made it — for the closing (and the roll through the periods)
	// to count; they are taken back after the roll, and the balance row reports turnovers of its own only (Max: the
	// report would count them twice otherwise).
	const auto summaryFolded = [&](const ibQueryRamTable& table, long row, const std::vector<ibString>& names) {
		std::vector<ibValue> values = identityValuesOf(table, row, names);
		const ibValue account = GetRegisterAccount() != nullptr
			? cellByName(table, row, PublishedAccountName(this, ibAcctShape::BalanceAndTurnovers)) : ibValue();
		const auto foundKinds = summaryOnlyByAccount.find(account);
		if (foundKinds == summaryOnlyByAccount.end())
			return values;
		for (const ibAcctBreakdownColumn& column : layout) {
			const ibValue kind = column.m_byKind
				? column.m_requestedKind
				: (column.m_kindAlias.IsEmpty() ? ibValue() : cellByName(table, row, column.m_kindAlias));
			if (kind.IsEmpty() || !foundKinds->second.contains(kind))
				continue;
			for (size_t i = 0; i < names.size(); ++i)
				if (names[i] == column.m_alias || (!column.m_kindAlias.IsEmpty() && names[i] == column.m_kindAlias))
					values[i] = ibValue(ibValueTypes::TYPE_NULL);   // …as the opening's key has it (FoldOutSummaryOnly)
		}
		return values;
	};
	std::unordered_map<size_t, std::map<ibString, ibNumber>> borrowedOf;   // row -> figure -> lent turnover
	for (long row = 0; row < turnover.RowCount(); row++) {
		if (!standsOnTurnoversOnly(turnover, row))
			continue;
		const ibAcctKey identity   = summaryFolded(turnover, row, rowColumns);
		const ibAcctKey balanceKey = summaryFolded(turnover, row, keyColumns);

		const size_t before = rows.size();
		rowFor(identity, identity);
		const size_t at = index[identity];
		ibAcctRow& out = rows[at].second;
		if (rows.size() != before) {
			byKey[balanceKey].push_back(at);
			balanceless.push_back(false);
			// Nothing moved on this key by itself and, read whole, nothing was carried in either: the opening is
			// its key's (in periods the roll seeds it), its own turnovers nothing.
			const auto found = openingByKey.find(balanceKey);
			for (const auto resource : GetResourceArrayObject()) {
				if (resource == nullptr)
					continue;
				const ibValue openDr = !withPeriod && found != openingByKey.end()
					? cellByName(opening, found->second, FigureName(resource, ibAcctFigure::GrossBalanceDr)) : ibValue(ibNumber());
				const ibValue openCr = !withPeriod && found != openingByKey.end()
					? cellByName(opening, found->second, FigureName(resource, ibAcctFigure::GrossBalanceCr)) : ibValue(ibNumber());
				out.m_figures[FigureName(resource, ibAcctFigure::TurnoverDr)] = ibValue(ibNumber());
				out.m_figures[FigureName(resource, ibAcctFigure::TurnoverCr)] = ibValue(ibNumber());
				out.m_figures[FigureName(resource, ibAcctFigure::OpeningBalanceDr)] = openDr;
				out.m_figures[FigureName(resource, ibAcctFigure::OpeningBalanceCr)] = openCr;
				out.m_figures[FigureName(resource, ibAcctFigure::ClosingBalanceDr)] = openDr;
				out.m_figures[FigureName(resource, ibAcctFigure::ClosingBalanceCr)] = openCr;
			}
		}
		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;
			for (const ibString& side : { ibString(ibAcctFigure::TurnoverDr), ibString(ibAcctFigure::TurnoverCr) }) {
				const ibString name = FigureName(resource, side);
				const ibNumber lent = cellByName(turnover, row, name).GetNumber();
				borrowedOf[at][name] = borrowedOf[at][name] + lent;
				ibValue& cell = out.m_figures[name];
				cell = ibValue(cell.GetNumber() + lent);
				if (!withPeriod) {
					const ibString closing = FigureName(resource, side == ibAcctFigure::TurnoverDr
						? ibAcctFigure::ClosingBalanceDr : ibAcctFigure::ClosingBalanceCr);
					ibValue& closeCell = out.m_figures[closing];
					closeCell = ibValue(closeCell.GetNumber() + lent);
				}
			}
		}
	}

	if (everyPeriod && end.m_date.GetType() == TYPE_DATE) {
		const std::vector<ibDateTime> calendar = ibRegCalendarOf(ibValue(firstPeriod), end.m_date, fold.m_unit, /*maxPeriods*/ 0);
		// …to its ceiling (ibRegMaxLiveRows): every key in every period, counted before any of them is made.
		if (!calendar.empty() && byKey.size() > ibRegMaxLiveRows / calendar.size())
			ibBackendRuntimeException::Error(_("%s: the balance and turnovers by period would make %llu rows (%zu keys over "
				"%zu periods), more than a reading folded in memory may hold (%zu). Narrow the interval, read by a longer "
				"period, or filter by the dimensions."), GetSynonym(),
				static_cast<unsigned long long>(byKey.size()) * calendar.size(), byKey.size(), calendar.size(), ibRegMaxLiveRows);
		const size_t slot = keyColumns.size();
		for (auto& group : byKey) {
			if (group.second.empty())
				continue;
			std::unordered_set<ibValue, ibValueHash, ibValueEqual> present;
			for (const size_t member : group.second)
				if (slot < rows[member].second.m_key.size())
					present.insert(rows[member].second.m_key[slot]);

			const size_t templateRow = group.second.front();
			const bool templateBalanceless = balanceless[templateRow];
			for (const ibDateTime& period : calendar) {
				const ibValue value(period);
				if (!present.contains(value)) {
					ibAcctRow added = rows[templateRow].second;   // the key as it stands on a row that exists
					added.m_figures.clear();
					if (slot < added.m_key.size())
						added.m_key[slot] = value;
					ibAcctKey identity = group.first;
					identity.push_back(value);
					group.second.push_back(rows.size());
					rows.push_back({ identity, std::move(added) });
					balanceless.push_back(templateBalanceless);
				}
			}
		}
	}

	// …and the row at the END of the interval, for every key that keeps a balance: no figures of its own — the roll
	// below carries the key's last closing into it, and one that leaves with nothing is pruned after it.
	if (boundaries && end.m_date.GetType() == TYPE_DATE) {
		const size_t slot = keyColumns.size();
		for (auto& group : byKey) {
			if (group.second.empty() || balanceless[group.second.front()])
				continue;
			ibAcctRow added = rows[group.second.front()].second;   // the key as it stands on a row that exists
			added.m_figures.clear();
			added.m_boundary = 1;
			for (size_t i = slot; i < added.m_key.size(); ++i)
				added.m_key[i] = i == slot ? end.m_date : ibValue();   // the end, and no document
			ibAcctKey identity = group.first;
			identity.push_back(end.m_date);
			group.second.push_back(rows.size());
			rows.push_back({ identity, std::move(added) });
			balanceless.push_back(false);
		}
	}

	// ⭐⭐ POURED IN THE ORDER THE ROLL NEEDS — every row of one balance key together, and the periods
	// of a key ascending. The running step is sequential by nature (a period's opening IS the previous
	// period's closing), and the order a GROUP BY answers in is the engine's business, not a promise.
	const auto momentOf = [&](const ibAcctRow& row) {   // the slots after the balance key: the period, the recorder, the line
		return std::span<const ibValue>(row.m_key).subspan(std::min(keyColumns.size(), row.m_key.size()));
	};

	ibAcctRowList ordered;
	std::vector<bool> orderedBalanceless;
	std::vector<const std::map<ibString, ibNumber>*> orderedBorrowed;   // the turnovers a balance row was lent (above)
	ordered.reserve(rows.size());
	orderedBalanceless.reserve(rows.size());
	for (auto& group : byKey) {
		if (withPeriod)
			std::stable_sort(group.second.begin(), group.second.end(), [&](size_t a, size_t b) {
				const ibAcctRow& ra = rows[a].second;
				const ibAcctRow& rb = rows[b].second;
				return MomentBefore(momentOf(ra), ra.m_boundary, momentOf(rb), rb.m_boundary);
			});
		for (const size_t member : group.second) {
			ordered.push_back(std::move(rows[member]));
			orderedBalanceless.push_back(balanceless[member]);
			const auto lent = borrowedOf.find(member);
			orderedBorrowed.push_back(lent != borrowedOf.end() ? &lent->second : nullptr);
		}
	}

	// ⚠ EVERY ROW GOES IN, EMPTY ONES INCLUDED. Until the roll has run, a row with nothing in its
	// movement figures may still be the row a report shows as "opening = closing" — judged one pass
	// earlier, every one of those disappears. The pruning is below, after the roll.
	PourRows(retTable, layouts, ordered, /*dropEmpty*/ false);

	// ⭐⭐ AND NOW THE PERIODS ARE ROLLED THROUGH — the SAME step the accumulation register takes, in
	// the one place it lives (FoldBalancesForward). What differs between the two registers is how a
	// movement is signed — by record type there, by side here — and that difference is already spent
	// by the time rows reach the fold: each side arrives as its own figure per period.
	//
	// ⚠ ONE SIDE IS ONE SLOT, and the two are handed over as a receipt with no expense EACH. An
	// accounting row does not net its sides: a debit balance and a credit balance are two answers, and
	// an active-passive account keeps both at once. The fold carries its running total per slot, so
	// two slots roll independently and neither is subtracted from the other.
	std::vector<ibBalanceFoldSlot> slots;
	ibBalanceOpening openingSeed;   // keyed by the key TUPLE — see ibBalanceOpening (queryRamTable.h)
	if (withPeriod) {
		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;
			ibBalanceFoldSlot debit;
			debit.m_receipt  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::TurnoverDr));
			debit.m_turnover = debit.m_receipt;   // rewritten with receipt - expense, i.e. with itself
			debit.m_opening  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::OpeningBalanceDr));
			debit.m_closing  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::ClosingBalanceDr));

			ibBalanceFoldSlot credit;
			credit.m_receipt  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::TurnoverCr));
			credit.m_turnover = credit.m_receipt;
			credit.m_opening  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::OpeningBalanceCr));
			credit.m_closing  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::ClosingBalanceCr));

			slots.push_back(debit);
			slots.push_back(credit);

			// The seed is keyed by the slot the fold carries its running total under — its TURNOVER
			// column, which is what FoldBalancesForward reads back. Keyed by anything else, the seed is
			// never found and every key appears to start at zero: correct turnovers on top of balances
			// that all begin at nothing.
			for (long row = 0; row < opening.RowCount(); row++) {
				std::map<ibQueryId, ibNumber>& seed = openingSeed[identityValuesOf(opening, row, keyColumns)];
				seed[debit.m_turnover]  = cellByName(opening, row, FigureName(resource, ibAcctFigure::GrossBalanceDr)).GetNumber();   // gross, folded once at the end
				seed[credit.m_turnover] = cellByName(opening, row, FigureName(resource, ibAcctFigure::GrossBalanceCr)).GetNumber();
			}
		}

		std::vector<ibQueryId> foldKey;
		for (const ibString& name : keyColumns)
			foldKey.push_back(retTable.ColumnIdByName(name));

		const ibQueryId periodId = retTable.ColumnIdByName(periodName);

		// The periods nothing moved in are already among the rows — filled before the ordering (see
		// `everyPeriod` above), whatever fill method the call named: which of them is a row is decided by
		// the pruning at the end, and the answer is the same for both methods (ibAcctParseCall).

		FoldBalancesForward(retTable, foldKey, periodId, slots, openingSeed);
	}

	// ⭐ THE BALANCES FOLD, THE TURNOVERS DO NOT. Opening and closing are balances and obey the
	// account's type; debit and credit turnover are two different figures about what MOVED and stay
	// apart on every kind of account — folding them would answer "nothing happened" for a month in
	// which a hundred went in and a hundred went out.
	//
	// ⚠ AFTER THE ROLL, NOT BEFORE. The roll rewrites every opening and closing from its running total,
	// so a fold applied first is simply overwritten; and the closing must be folded once it is
	// assembled, since it is opening plus turnover on each side and netting either half first nets the
	// sides at the wrong moment.
	//
	// ⚠ AND ONLY WHERE A BALANCE IS ACTUALLY KEPT. A turnovers-only row was rolled along with the rest
	// — the roll knows nothing about the flag — so its balance cells are unsaid here rather than left
	// carrying a running total of a breakdown that keeps none.
	// The lent turnovers go back: the closing (and every period's roll) has counted them, and the balance row of a
	// turnovers-only breakdown reports turnovers of its own only.
	for (size_t row = 0; row < orderedBorrowed.size(); ++row) {
		if (orderedBorrowed[row] == nullptr)
			continue;
		for (const auto& lent : *orderedBorrowed[row])
			if (const ibQueryId id = retTable.ColumnIdByName(lent.first))
				retTable.SetCell(static_cast<long>(row), id, ibValue(retTable.GetCell(static_cast<long>(row), id).GetNumber() - lent.second));
	}

	ibAcctTypeCache accountTypes;
	const ibString accountName = PublishedAccountName(this, ibAcctShape::BalanceAndTurnovers);
	// An active-passive balance folds only on a row that stands on one set of its analytics (AtFullAnalytics).
	const ibAcctSummaryMap kindsByAccount = KindsByAccount(GetChartOfAccounts(), /*onlySummary*/ false);
	for (long row = 0; row < retTable.RowCount(); row++) {
		const bool keepsBalanceHere = static_cast<size_t>(row) >= orderedBalanceless.size()
			|| !orderedBalanceless[static_cast<size_t>(row)];
		const ibValue account = cellByName(retTable, row, accountName);
		const int accountType = AccountTypeOf(account, accountTypes);
		const bool oneSet = AtFullAnalytics(account, kindsDr, kindsByAccount, summaryOnlyByAccount);

		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;

			// ⭐ ONE PASS FILLS ALL THREE READINGS of a moment: the GROSS pair as the numbers stand,
			// the folded pair, and the sideless net taken from the folded one. A row that keeps no
			// balance here (a turnovers-only breakdown) empties them all rather than showing zeros.
			const auto foldPair = [&](const ibString& debitSuffix, const ibString& creditSuffix,
				const ibString& grossDebitSuffix, const ibString& grossCreditSuffix, const ibString& netFigure) {
				const ibQueryId debitId  = retTable.ColumnIdByName(FigureName(resource, debitSuffix));
				const ibQueryId creditId = retTable.ColumnIdByName(FigureName(resource, creditSuffix));
				const ibQueryId grossDebitId  = retTable.ColumnIdByName(FigureName(resource, grossDebitSuffix));
				const ibQueryId grossCreditId = retTable.ColumnIdByName(FigureName(resource, grossCreditSuffix));
				const ibQueryId netId = retTable.ColumnIdByName(FigureName(resource, netFigure));
				if (debitId == 0 || creditId == 0)
					return;
				if (!keepsBalanceHere) {
					retTable.SetCell(row, debitId,  ibValue());
					retTable.SetCell(row, creditId, ibValue());
					if (grossDebitId  != 0) retTable.SetCell(row, grossDebitId,  ibValue());
					if (grossCreditId != 0) retTable.SetCell(row, grossCreditId, ibValue());
					if (netId != 0) retTable.SetCell(row, netId, ibValue());
					return;
				}
				ibValue debit  = retTable.GetCell(row, debitId);
				ibValue credit = retTable.GetCell(row, creditId);
				if (grossDebitId  != 0) retTable.SetCell(row, grossDebitId,  debit);
				if (grossCreditId != 0) retTable.SetCell(row, grossCreditId, credit);
				FoldSideByAccountType(accountType, debit, credit, oneSet);
				retTable.SetCell(row, debitId,  debit);
				retTable.SetCell(row, creditId, credit);
				if (netId != 0)
					retTable.SetCell(row, netId, ibValue(debit.GetNumber() - credit.GetNumber()));
			};

			foldPair(ibAcctFigure::OpeningBalanceDr, ibAcctFigure::OpeningBalanceCr,
				ibAcctFigure::OpeningGrossBalanceDr, ibAcctFigure::OpeningGrossBalanceCr, ibRegFigure::OpeningBalance);
			foldPair(ibAcctFigure::ClosingBalanceDr, ibAcctFigure::ClosingBalanceCr,
				ibAcctFigure::ClosingGrossBalanceDr, ibAcctFigure::ClosingGrossBalanceCr, ibRegFigure::ClosingBalance);

			// The turnover has no fold and no gross form — it is what moved, per side — but it does
			// have a sideless reading: what moved on balance.
			const ibQueryId turnDrId  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::TurnoverDr));
			const ibQueryId turnCrId  = retTable.ColumnIdByName(FigureName(resource, ibAcctFigure::TurnoverCr));
			const ibQueryId turnNetId = retTable.ColumnIdByName(FigureName(resource, ibRegFigure::Turnover));
			if (turnDrId != 0 && turnCrId != 0 && turnNetId != 0)
				retTable.SetCell(row, turnNetId, ibValue(
					retTable.GetCell(row, turnDrId).GetNumber() - retTable.GetCell(row, turnCrId).GetNumber()));
		}
	}

	// ⚠ AND NOW A ROW WITH NOTHING TO REPORT IS NOT A ROW — the same rule PourRows applies for the
	// other readings, said here because only now is it answerable: a key carried in with stock and
	// untouched inside the interval has zeros in every movement figure and is a perfectly good row.
	std::vector<ibQueryId> figureIds;
	for (const auto resource : GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		for (const ibString& suffix : { ibAcctFigure::TurnoverDr, ibAcctFigure::TurnoverCr,
		                                ibAcctFigure::OpeningBalanceDr, ibAcctFigure::OpeningBalanceCr,
		                                ibAcctFigure::ClosingBalanceDr, ibAcctFigure::ClosingBalanceCr })
			if (const ibQueryId id = retTable.ColumnIdByName(FigureName(resource, suffix)))
				figureIds.push_back(id);
	}
	for (long row = retTable.RowCount() - 1; row >= 0 && !figureIds.empty(); --row) {
		bool anyNonZero = false;
		for (const ibQueryId id : figureIds)
			if (!(retTable.GetCell(row, id).GetNumber() == ibNumber()))
				anyNonZero = true;
		if (!anyNonZero)
			retTable.EraseRow(row);
	}

	// ⭐ AND THE EXPANDED PAIRS OF THE TWO EDGES, as the balance reading makes its own (ComputeBalance): a row that
	// is one key splits itself, and rows across several keys take the split from the same reading with every
	// column read — by moment, where this one is cut by one.
	if (!ReadsExpandedBalance(this, ibAcctShape::BalanceAndTurnovers, read))
		return retTable;
	const std::vector<ibAcctExpandedFigure> expanded = ExpandedFiguresOf(this, ibAcctShape::BalanceAndTurnovers);
	if (ReadsWholeKey(this, ibAcctShape::BalanceAndTurnovers, kindsDr, read)) {
		ExpandBalanceByRow(retTable, expanded);
	}
	else {
		const ibQueryRamTable byKeys = ComputeBalanceAndTurnover(begin, end, accountDr, accountCr, kindsDr, kindsCr,
			filter, fold, fill, condition, ibQueryReadColumns());
		ibAcctMoments moments;
		moments.m_names.assign(rowColumns.begin() + static_cast<std::ptrdiff_t>(keyColumns.size()), rowColumns.end());
		moments.m_everyPeriod = everyPeriod;
		moments.m_boundaries  = boundaries;
		std::vector<ibAcctBreakdownColumn> wholeLayout;
		std::vector<ibString> folded;
		for (const auto resource : GetResourceArrayObject()) {
			if (resource == nullptr)
				continue;
			for (const ibString& suffix : { ibString(ibAcctFigure::OpeningBalanceDr), ibString(ibAcctFigure::OpeningBalanceCr), ibString(ibRegFigure::OpeningBalance),
			                                ibString(ibAcctFigure::TurnoverDr), ibString(ibAcctFigure::TurnoverCr), ibString(ibRegFigure::Turnover),
			                                ibString(ibAcctFigure::ClosingBalanceDr), ibString(ibAcctFigure::ClosingBalanceCr), ibString(ibRegFigure::ClosingBalance) })
				folded.push_back(FigureName(resource, suffix));
		}
		ExpandBalanceByKeys(retTable, byKeys, keyColumns,
			BalanceKeyNames(this, ibAcctShape::BalanceAndTurnovers, kindsDr, ibQueryReadColumns(), wholeLayout),
			moments, expanded, folded);
	}

	return retTable;
}

// ⭐⭐ ZERO AND EMPTY ARE TWO ANSWERS (Max, 2026-09-16). A figure the row's account KEEPS is a number,
// and a zero is a legitimate one — a month with a balance and no movement, a turnover on one side and
// nothing on the other. A figure the account keeps NO accounting for — a quantity on a supplier account, a
// currency amount on a goods one — has no place on that row, and says so by being EMPTY. The server road
// says the same with a CASE over the chart's flag (KindKeptOnServer); this is the RAM road's pass, asked of the
// account through the same question a write empties a figure by.
//
// Judged per ROW by the row's account — and on a PAIR of accounts by the side the figure is of: the debit
// turnover by the debit account, the credit one by the credit account, a pair's single turnover by either.
void ibValueMetaObjectAccountingRegister::ReportFiguresAsKept(ibQueryRamTable& table, ibAcctShape shape,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr) const
{
	if (shape == ibAcctShape::Records || GetRegisterAccount() == nullptr)
		return;   // a movement line is the resource itself, emptied at write already

	const bool paired = PairedRow(this, shape);
	const ibQueryId accountId   = table.ColumnIdByName(PublishedAccountName(this, shape));
	const ibQueryId accountCrId = paired && GetRegisterAccountCr() != nullptr
		? table.ColumnIdByName(GetRegisterAccountCr()->GetName()) : 0;
	if (accountId == 0)
		return;
	// The correspondent of a turnover row — its figures are judged by IT, not by the row's account.
	const ibQueryId corrAccountId = shape == ibAcctShape::Turnovers ? table.ColumnIdByName(CorrAccountColumnName()) : 0;

	// `m_byBreakdown` — the tick of the kinds table this figure is kept BY (a breakdown's accounting kind), or null.
	struct ibFigureCell { ibQueryId m_id; ibAppMetaId m_kind; ibAcctJudgedBy m_by; bool m_balance; size_t m_resource;
	                      const ibValueMetaObjectAttributeBase* m_byBreakdown; };
	std::vector<ibFigureCell> cells;
	size_t resourceNo = 0;
	for (const auto resource : GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const ibMetaDescription& kind = resource->GetAccountingKind();
		const ibAppMetaId kindId = kind.IsOk() ? kind.GetByIdx(0) : ibAppMetaId();   // a column of the chart's, read inside it
		const ibValueMetaObjectAttributeBase* byBreakdown = BreakdownKindOf(this, resource);
		const size_t thisResource = resourceNo++;
		const auto add = [&](const ibString& suffix, ibAcctJudgedBy by, bool balance) {
			if (const ibQueryId id = table.ColumnIdByName(FigureName(resource, suffix)))
				cells.push_back({ id, kindId, by, balance, thisResource, byBreakdown });
		};
		add(ibAcctFigure::TurnoverDr, ibAcctJudgedBy::Account, false);
		add(ibAcctFigure::TurnoverCr, paired ? ibAcctJudgedBy::CreditAccount : ibAcctJudgedBy::Account, false);
		add(ibRegFigure::Turnover,    paired ? ibAcctJudgedBy::EitherAccount : ibAcctJudgedBy::Account, false);
		add(ibAcctFigure::CorrTurnoverDr, ibAcctJudgedBy::CorrAccount, false);
		add(ibAcctFigure::CorrTurnoverCr, ibAcctJudgedBy::CorrAccount, false);
		add(ibRegFigure::CorrTurnover,    ibAcctJudgedBy::CorrAccount, false);
		for (const ibString& suffix : { ibString(ibAcctFigure::BalanceDr), ibString(ibAcctFigure::BalanceCr), ibString(ibRegFigure::Balance),
		                                ibString(ibAcctFigure::GrossBalanceDr), ibString(ibAcctFigure::GrossBalanceCr),
		                                ibString(ibAcctFigure::OpeningBalanceDr), ibString(ibAcctFigure::OpeningBalanceCr), ibString(ibRegFigure::OpeningBalance),
		                                ibString(ibAcctFigure::OpeningGrossBalanceDr), ibString(ibAcctFigure::OpeningGrossBalanceCr),
		                                ibString(ibAcctFigure::ClosingBalanceDr), ibString(ibAcctFigure::ClosingBalanceCr), ibString(ibRegFigure::ClosingBalance),
		                                ibString(ibAcctFigure::ClosingGrossBalanceDr), ibString(ibAcctFigure::ClosingGrossBalanceCr),
		                                ibString(ibAcctFigure::ExpandedBalanceDr), ibString(ibAcctFigure::ExpandedBalanceCr),
		                                ibString(ibAcctFigure::OpeningExpandedBalanceDr), ibString(ibAcctFigure::OpeningExpandedBalanceCr),
		                                ibString(ibAcctFigure::ClosingExpandedBalanceDr), ibString(ibAcctFigure::ClosingExpandedBalanceCr) })
			add(suffix, ibAcctJudgedBy::Account, true);
	}
	if (cells.empty())
		return;

	std::map<ibAppMetaId, std::unordered_map<ibValue, bool, ibValueHash, ibValueEqual>> memory;
	const auto keeps = [&](const ibValue& account, const ibAppMetaId& kind) {
		return !kind.IsOk() || IsAccountingKindKept(account, kind, memory[kind]);
	};

	// ⭐⭐ KEPT BY A BREAKDOWN — the second half of a kind of accounting. The account says it keeps quantity; each
	// row of its kinds table says whether the quantity is kept BY that breakdown. A row of this reading broken
	// down by a breakdown of the account that is not ticked has no quantity to report — it is EMPTY, however many
	// pieces its movements carry — while the same figure by the ticked breakdown alone, or by the account whole,
	// is there. A kind the account does not keep at all breaks nothing down on its row and is not asked about.
	// Which kinds a row is broken down by: the call's list, or the kind each slot stands in on that row.
	struct ibBreakdownCell { ibQueryId m_kindId; ibValue m_requested; };
	const auto breakdownOf = [&](bool creditSide, const std::vector<ibValue>& kinds) {
		std::vector<ibAcctBreakdownColumn> layout;
		DescribeBreakdown(this, shape, creditSide, kinds, ibQueryReadColumns(), layout);
		std::vector<ibBreakdownCell> out;
		for (const ibAcctBreakdownColumn& column : layout)
			if (table.ColumnIdByName(column.m_alias) != 0)   // a breakdown the query does not read cuts no row
				out.push_back({ column.m_kindAlias.IsEmpty() ? 0 : table.ColumnIdByName(column.m_kindAlias), column.m_requestedKind });
		return out;
	};
	const bool anyByBreakdown = std::any_of(cells.begin(), cells.end(), [](const ibFigureCell& c) { return c.m_byBreakdown != nullptr; });
	const std::vector<ibBreakdownCell> breakdownDr = anyByBreakdown ? breakdownOf(false, kindsDr) : std::vector<ibBreakdownCell>();
	const std::vector<ibBreakdownCell> breakdownCr = anyByBreakdown && paired ? breakdownOf(true, kindsCr) : std::vector<ibBreakdownCell>();
	const ibAcctSummaryMap kindsOfAccount = anyByBreakdown ? KindsByAccount(GetChartOfAccounts(), static_cast<const ibValueMetaObjectAttributeBase*>(nullptr))
	                                                       : ibAcctSummaryMap();
	std::map<const ibValueMetaObjectAttributeBase*, ibAcctSummaryMap> tickedBy;
	for (const ibFigureCell& cell : cells)
		if (cell.m_byBreakdown != nullptr && !tickedBy.contains(cell.m_byBreakdown))
			tickedBy[cell.m_byBreakdown] = KindsByAccount(GetChartOfAccounts(), cell.m_byBreakdown);

	const auto keptByBreakdown = [&](long row, const ibValue& account, const std::vector<ibBreakdownCell>& breakdown,
	                                 const ibValueMetaObjectAttributeBase* flag) {
		if (flag == nullptr)
			return true;
		const auto all = kindsOfAccount.find(account);
		if (all == kindsOfAccount.end())
			return true;   // the account keeps no analytics — nothing on its row is a breakdown of it
		const ibAcctSummaryMap& ticked = tickedBy[flag];
		const auto mine = ticked.find(account);
		for (const ibBreakdownCell& slot : breakdown) {
			const ibValue kind = !slot.m_requested.IsEmpty() ? slot.m_requested
			                   : slot.m_kindId != 0 ? table.GetCell(row, slot.m_kindId) : ibValue();
			if (kind.IsEmpty() || !all->second.contains(kind))
				continue;
			if (mine == ticked.end() || !mine->second.contains(kind))
				return false;
		}
		return true;
	};

	for (long row = 0; row < table.RowCount(); ++row) {
		const ibValue account   = table.GetCell(row, accountId);
		const ibValue accountCr = accountCrId != 0 ? table.GetCell(row, accountCrId) : ibValue();
		const ibValue corrAccount = corrAccountId != 0 ? table.GetCell(row, corrAccountId) : ibValue();

		// ⚠ A TURNOVERS-ONLY BREAKDOWN LEAVES ITS BALANCES EMPTY ON PURPOSE (ComputeBalanceAndTurnover): no
		// balance is kept along it, and a zero would say one was. Such a row is recognised by exactly that —
		// every balance cell empty — and its balances are left as they are.
		bool balancesSaid = false;
		for (const ibFigureCell& cell : cells)
			if (cell.m_balance && !table.GetCell(row, cell.m_id).IsEmpty())
				balancesSaid = true;
		const bool balancelessRow = shape == ibAcctShape::BalanceAndTurnovers && !balancesSaid;

		// ⭐ A FIGURE THAT IS THERE IS KEPT. A row reported UNDER an account (`IN HIERARCHY` — 632 under 63)
		// carries its subordinates' figures, and the named account may keep no such accounting itself; a
		// non-zero currency amount then says by itself that it has a place on this row.
		// (Not on a PAIR: there each side is judged by its own account, and the quantity that reached the
		// goods account says nothing about a place for one on the supplier's side.)
		// ⚠ EACH BY ITS OWN FIGURES — the account's by what the account moved, the correspondent's by what the
		// correspondent moved. What the correspondent moved says nothing about a place on the account's side, and the
		// account's quantity nothing about one on a correspondent that keeps none: the correspondent's figures took the
		// account's and reported a zero where the correspondent has no place for the figure (2026-11-18).
		std::vector<bool> moved(resourceNo, false), movedCorr(resourceNo, false);
		for (const ibFigureCell& cell : cells) {
			if (paired)
				break;
			const ibValue value = table.GetCell(row, cell.m_id);
			if (value.GetType() == TYPE_NUMBER && !value.GetNumber().IsZero())
				(cell.m_by == ibAcctJudgedBy::CorrAccount ? movedCorr : moved)[cell.m_resource] = true;
		}

		for (const ibFigureCell& cell : cells) {
			bool kept = (cell.m_by == ibAcctJudgedBy::CorrAccount ? movedCorr : moved)[cell.m_resource];
			if (!kept) switch (cell.m_by) {
			case ibAcctJudgedBy::Account:       kept = keeps(account, cell.m_kind); break;
			case ibAcctJudgedBy::CreditAccount: kept = keeps(accountCr, cell.m_kind); break;
			case ibAcctJudgedBy::EitherAccount: kept = keeps(account, cell.m_kind) || keeps(accountCr, cell.m_kind); break;
			// Not cut by the correspondent, the row has none — the figure is every correspondent's, and kept.
			case ibAcctJudgedBy::CorrAccount:   kept = corrAccount.IsEmpty() || keeps(corrAccount, cell.m_kind); break;
			}
			// …and by the breakdown the row is broken down by — asked even of a figure that moved: pieces summed
			// across a breakdown the quantity is not kept by are not a quantity of that breakdown.
			if (kept && cell.m_byBreakdown != nullptr) switch (cell.m_by) {
			case ibAcctJudgedBy::Account:       kept = keptByBreakdown(row, account, breakdownDr, cell.m_byBreakdown); break;
			case ibAcctJudgedBy::CreditAccount: kept = keptByBreakdown(row, accountCr, breakdownCr, cell.m_byBreakdown); break;
			case ibAcctJudgedBy::EitherAccount: kept = keptByBreakdown(row, account, breakdownDr, cell.m_byBreakdown)
			                                        || keptByBreakdown(row, accountCr, breakdownCr, cell.m_byBreakdown); break;
			case ibAcctJudgedBy::CorrAccount:   break;   // the correspondent's own breakdown is not this row's
			}
			if (!kept)
				table.SetCell(row, cell.m_id, ibValue());
			else if (!(cell.m_balance && balancelessRow) && table.GetCell(row, cell.m_id).GetType() != TYPE_NUMBER)
				table.SetCell(row, cell.m_id, ibValue(ibNumber()));
		}
	}
}

// The movement LINES themselves, with the dimension slots widened into a column per requested kind.
// Not a total and never will be: recorder and line number are precisely what a fold discards, so a
// table that reports them can only be the movements. It therefore needs no trigger, no bundle and no
// parity check — it is a projection of a table that is already queryable.
ibQueryRamTable ibValueMetaObjectAccountingRegister::ComputeRecords(
	const ibRegBound& begin, const ibRegBound& end,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibValue& condition) const
{
	ibQueryRamTable retTable;
	// A row here IS a movement line, so it carries the period, the document and the line within it.
	ibRegFold recordFold;
	recordFold.m_kind = ibRegGranularity::Record;

	const std::shared_ptr<const ibBackendQueryable> shape = GetShapeQueryable(ibAcctShape::Records, kindsDr, kindsCr, recordFold);
	SeedFromShape(retTable, shape);

	const std::shared_ptr<const ibBackendQueryable> movements = GetQueryable();
	if (movements == nullptr || shape == nullptr)
		return retTable;

	ibDataQueryBuilder b;
	b.From(movements);
	WherePeriodRange(b, GetRegisterPeriod()->GetQueryColumn(), RecorderColumnOf(this), begin, end);
	WhereCondition(b, this, movements, ibAcctShape::Records, /*creditSide*/ false, kindsDr, kindsCr, filter);

	// Both sides of a paired line answer the same question — see the correspondence matrix above. A
	// one-sided register has one set of slots and there is no second half to ask.
	if (const ibQueryPredicatePtr slots = OrWith(
			AccountDimensionCondition(this, movements, /*creditSide*/ false, condition),
			IsCorrespondence() ? AccountDimensionCondition(this, movements, /*creditSide*/ true, condition)
			                   : ibQueryPredicatePtr()))
		b.Where(slots);

	// The breakdown is REPORTED, not grouped — a movement line is already as fine as this gets.
	std::vector<ibAcctBreakdownColumn> breakdownDr, breakdownCr;
	AddBreakdown(b, this, movements, ibAcctShape::Records, /*creditSide*/ false, kindsDr, /*group*/ false, ibQueryReadColumns(), breakdownDr);
	if (IsCorrespondence())
		AddBreakdown(b, this, movements, ibAcctShape::Records, /*creditSide*/ true, kindsCr, /*group*/ false, ibQueryReadColumns(), breakdownCr);

	// Everything else the line carries, straight through — under the same metaIds the shape published,
	// so a reader reaches them exactly as on the movements table.
	// A field kept per side is carried as its two side attributes, each under its own id — which is also
	// how the shape published them.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> straight;
	const auto carry = [this, &straight](const ibValueMetaObjectAttributeBase* attribute) {
		const ibValueMetaObjectAttributeBase* debit  = GetFieldOnSide(/*creditSide*/ false, attribute);
		const ibValueMetaObjectAttributeBase* credit = GetFieldOnSide(/*creditSide*/ true, attribute);
		if (debit != nullptr)
			straight.push_back(debit->GetQueryColumn());
		if (credit != nullptr && credit != debit)
			straight.push_back(credit->GetQueryColumn());
	};
	carry(GetRegisterPeriod());
	carry(GetRegisterRecorder());
	carry(GetRegisterLineNumber());
	// Reported, never filtered on: this reading answers "what was written", and whether a line is in
	// force is one of the things that were written. The shape publishes the column for the same reason.
	carry(GetRegisterActive());
	carry(GetRegisterAccount());
	if (IsCorrespondence()) carry(GetRegisterAccountCr());
	else                    carry(GetRegisterRecordType());
	// Each field of the line — and one kept per side carries two values.
	for (const auto dimension : GetDimensionArrayObject())
		carry(dimension);
	for (const auto resource : GetResourceArrayObject())
		carry(resource);
	for (const auto attribute : GetAttributeArrayObject())
		carry(attribute);

	// The ids a breakdown lands under — its kind's (0: it carries none) and its value's — found once, not by name per
	// row (#646, as PourRows).
	const auto idsOf = [&retTable](const std::vector<ibAcctBreakdownColumn>& breakdown) {
		std::vector<std::pair<ibQueryId, ibQueryId>> ids;
		for (const ibAcctBreakdownColumn& column : breakdown)
			ids.emplace_back(BreakdownCarriesKind(column) ? retTable.ColumnIdByName(column.m_kindAlias) : 0,
			                 retTable.ColumnIdByName(column.m_alias));
		return ids;
	};
	const std::vector<std::pair<ibQueryId, ibQueryId>> idsDr = idsOf(breakdownDr), idsCr = idsOf(breakdownCr);

	// One buffer for every row, laid down whole (AppendRow): a breakdown is numbered below the line's own columns, and
	// set cell by cell each went in ahead of them.
	std::vector<ibQueryId> ids;
	std::vector<ibValue> cells;
	ibDataQueryResult sel = b.Execute(ibReadPageRequest{});
	while (sel.Next()) {
		ids.clear();
		cells.clear();
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : straight) {
			ids.push_back(column->GetColumnId());
			cells.push_back(sel.GetValue(column));
		}
		const auto pourBreakdown = [&](const std::vector<ibAcctBreakdownColumn>& breakdown,
		                               const std::vector<std::pair<ibQueryId, ibQueryId>>& breakdownIds) {
			for (size_t i = 0; i < breakdown.size(); ++i) {
				if (breakdownIds[i].first != 0) {
					ids.push_back(breakdownIds[i].first);
					cells.push_back(ReadBreakdownKind(sel, breakdown[i]));
				}
				if (breakdownIds[i].second != 0) {
					ids.push_back(breakdownIds[i].second);
					cells.push_back(ReadBreakdown(sel, breakdown[i]));
				}
			}
		};
		pourBreakdown(breakdownDr, idsDr);
		pourBreakdown(breakdownCr, idsCr);
		retTable.AppendRow(ids, cells);
	}

	return retTable;
}

// ⭐⭐ THE SAME LISTING, ENDED AS A RELATION — and here the door lowers it through the READ path, not
// the GROUP BY one. A movement line is already as fine as this data gets: there is nothing to fold,
// so what leaves is a projection with a WHERE, which is exactly the tree `BuildPageIR` builds.
//
// ⚠ AND WITHOUT A PAGE. Paging belongs to whoever composes with this relation; a LIMIT baked in here
// would cap a join's input to one screenful and read as "the register has forty movements".
ibQueryRelPtr ibValueMetaObjectAccountingRegister::BuildRecordsRelation(
	const ibRegBound& begin, const ibRegBound& end,
	const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
	const ibQueryPredicatePtr& filter, const ibValue& condition) const
{
	const std::shared_ptr<const ibBackendQueryable> movements = GetQueryable();
	if (movements == nullptr)
		return nullptr;

	ibDataQueryBuilder b;
	b.From(movements);
	b.WithAccessPolicy(nullptr);
	WherePeriodRange(b, GetRegisterPeriod()->GetQueryColumn(), RecorderColumnOf(this), begin, end);
	WhereCondition(b, this, movements, ibAcctShape::Records, /*creditSide*/ false, kindsDr, kindsCr, filter);

	if (const ibQueryPredicatePtr slots = OrWith(
			AccountDimensionCondition(this, movements, /*creditSide*/ false, condition),
			IsCorrespondence() ? AccountDimensionCondition(this, movements, /*creditSide*/ true, condition)
			                   : ibQueryPredicatePtr()))
		b.Where(slots);

	const ibQueryRelPtr lines = b.BuildRelation();
	ibRegFold recordFold;
	recordFold.m_kind = ibRegGranularity::Record;
	const std::shared_ptr<const ibBackendQueryable> published = GetShapeQueryable(ibAcctShape::Records, kindsDr, kindsCr, recordFold);
	if (lines == nullptr || published == nullptr)
		return nullptr;

	// ⭐⭐ THE BREAKDOWN UNDER THE NAMES THE SHAPE PUBLISHES — what ComputeRecords pours by name. The read
	// relation carries the movements' own fields and drops an expression projection, so the slots answered
	// under their physical names and `AccountDimensionDr1` read EMPTY on every line of this road (2026-09-17).
	// So the lines are wrapped: every field as it stands, and beside them each breakdown column spelled out —
	// a slot and its kind under the published names, or, by kind, a CASE over the slots per field.
	const ibString a = ibT("records");
	std::vector<ibQueryProjItem> projection{ { ibCol(a, ibT("*")), ibString() } };
	for (const bool creditSide : IsCorrespondence() ? std::vector<bool>{ false, true } : std::vector<bool>{ false }) {
		std::vector<ibAcctBreakdownColumn> layout;
		DescribeBreakdown(this, ibAcctShape::Records, creditSide, creditSide ? kindsCr : kindsDr, ibQueryReadColumns(), layout);
		for (const ibAcctBreakdownColumn& column : layout) {
			const std::shared_ptr<const ibBackendQueryColumn> out = published->ResolveColumnByName(column.m_alias);
			if (out == nullptr)
				continue;
			const std::vector<ibColumnSlot> outSlots = DescribeColumnLayout(*out);
			if (!column.m_byKind) {
				// the slot and its kind as they stand, field by field under the published spelling
				const auto spell = [&](const ibValueMetaObjectAttributeBase* attribute, const std::shared_ptr<const ibBackendQueryColumn>& to) {
					if (attribute == nullptr || to == nullptr)
						return;
					const std::vector<ibColumnSlot> from = DescribeColumnLayout(*attribute->GetQueryColumn());
					const std::vector<ibColumnSlot> into = DescribeColumnLayout(*to);
					for (size_t f = 0; f < from.size() && f < into.size(); ++f)
						projection.push_back({ ibCol(a, from[f].m_name), into[f].m_name });
				};
				spell(column.m_kindAttribute, column.m_kindAlias.IsEmpty() ? nullptr : published->ResolveColumnByName(column.m_kindAlias));
				spell(column.m_attribute, out);
				continue;
			}
			std::vector<std::vector<std::pair<ibQueryExprPtr, ibQueryExprPtr>>> cases(outSlots.size());
			for (unsigned int idx = 0; idx < GetAccountDimensionCount(); ++idx) {
				const ibValueMetaObjectAttributeBase* kindSlot = GetAccountDimensionKindSlot(creditSide, idx);
				const ibValueMetaObjectAttributeBase* slot     = GetAccountDimensionSlot(creditSide, idx);
				if (kindSlot == nullptr || slot == nullptr)
					continue;
				const ibQueryExprPtr when = ibRegCompositeIR(kindSlot->GetQueryColumn(), GetMetaData(), column.m_requestedKind, ibQueryBinOp::Eq, a);
				const std::vector<ibColumnSlot> from = DescribeColumnLayout(*slot->GetQueryColumn());
				for (size_t f = 0; when && f < from.size() && f < outSlots.size(); ++f)
					cases[f].push_back({ when, ibCol(a, from[f].m_name) });
			}
			for (size_t f = 0; f < outSlots.size(); ++f)
				if (!cases[f].empty())
					projection.push_back({ ibCase(std::move(cases[f]), nullptr), outSlots[f].m_name });
		}
	}

	return ibProject(ibSubquery(lines, a), std::move(projection));
}

// ============================================================================
// The companions — each publishes a shape and runs one compute
// ============================================================================

ibQueryRamTable ibAcctBalanceQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	ibQueryRamTable table = m_reg->ComputeBalance(m_bound, m_accountDr, m_accountCr, m_kindsDr, m_kindsCr, m_filter, m_condition, m_read);
	m_reg->ReportFiguresAsKept(table, m_shape, m_kindsDr, m_kindsCr);
	return table;
}

ibQueryRamTable ibAcctTurnoverQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	ibQueryRamTable table = m_reg->ComputeTurnover(m_begin, m_end, m_accountDr, m_accountCr, m_kindsDr, m_kindsCr, m_filter, m_fold, m_condition,
		m_byCorrespondent, m_read);
	m_reg->ReportFiguresAsKept(table, m_shape, m_kindsDr, m_kindsCr);
	return table;
}

// ============================================================================
//  THE SERVER ROAD — the accumulation register's mechanism, carried over
// ============================================================================
//
// Nothing here is new machinery. The read spec, the arm cut between the stored rows and the
// movements, and the boundary tuple are the neighbour's (registerQueryLowering.h,
// databaseMaterializeBuilder.h); what this file supplies is the accounting register's own names —
// which view, which account column, which figures.
//
// ⚠ AND IT ENGAGES ONLY WHERE THE STORED SURFACE CAN ANSWER THE WHOLE QUESTION. Each gate below is a
// question the totals cannot hold, and each one falls back to the RAM reading that answers it today.
// Falling back is not a defeat: the numbers are the same either way, and an answer built from a
// surface that does not carry the question is a plausible wrong number, which is worse than slow.
namespace {

// ⭐⭐ THE KEY A SERVER READ GROUPS BY IS THE KEY THE SHAPE PUBLISHES — THE BREAKDOWN INCLUDED.
//
// 🛑 These readings stood on the ACCOUNT grain, on the reasoning that a call naming no kinds asks for no
// analytics. But the shape publishes `AccountDimension<i>` and `…Kind` whether or not kinds were named
// — the slots AS THEY STAND, which is what the RAM road groups by in that case. So the key without the slots answered right only for a
// query that happened not to name them: a trial balance by analytics over a one-sided register failed
// with `-206 ACCOUNTDIMENSION1_TYPE` (2026-09-16), and a balance folded per ACCOUNT where the RAM road
// folds per set of analytics. Every figure is kept at the breakdown grain too (see the declaration), so
// that grain answers both questions, and the two roads now answer the same one. What the query does not read is no
// column of the shape, and so no part of the key (ReadOfShape, #848).
//
// ⭐⭐ ONE VALUE, ONE KEY — the stored fields. A GROUP BY compares fields, and a value is stored one way, its empty
// value as the column's write spells it (a field holds its DEFAULT, a type change writes the empty value —
// structureBatch.cpp, 2026-11-18). Until then a cell nobody wrote held no tag (`_TYPE` NULL or 0) beside the typed
// empty a writer put, and the key was grouped as the codec reads it: "28 / Coffee" came back as two rows on a ledger
// whose currency was added after its first postings (2026-09-16).

// WHAT A SHAPE PUBLISHES IS WHAT A READING IS KEYED BY — its columns, said as what is read of it. A slot or a dimension
// the query left out is no column of the shape, and so no part of the key.
ibQueryReadColumns ReadOfShape(const std::shared_ptr<const ibBackendQueryable>& published)
{
	ibQueryReadColumns read;
	read.m_all = false;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : published->GetQueryColumns())
		read.m_names.push_back(column->GetName());
	return read;
}

// What the slots AS THEY STAND are read with, for a reading that re-keys them: every slot when kinds are asked — any of
// them may hold a kind — and what the query reads otherwise.
ibQueryReadColumns ReadAsSlotsStand(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                                    const std::vector<ibValue>& kinds, const ibQueryReadColumns& read)
{
	ibQueryReadColumns out = read;
	if (!kinds.empty() && !out.m_all)
		for (unsigned int no = 1; no <= reg->GetAccountDimensionCount(); no++)
			out.m_names.push_back(ibValueMetaObjectAccountingRegister::AccountDimensionColumnName(SidePrefix(reg, shape, /*creditSide*/ false), no));
	return out;
}

// The key of ONE SIDE's stored surface, answering under the names the shape publishes. The side's own
// account, its own slots and its own half of every dimension — the same split the RAM road's credit pass
// makes when it reads `AccountCr` and reports under `Account`.
std::vector<ibAcctServerKey> ServerKeys(const ibValueMetaObjectAccountingRegister* reg,
                                        const std::shared_ptr<const ibBackendQueryable>& published, ibAcctShape shape, bool creditSide)
{
	std::vector<ibAcctServerKey> keys;

	const ibValueMetaObjectAttributeBase* account     = reg->GetRegisterAccount();
	const ibValueMetaObjectAttributeBase* sideAccount = creditSide ? reg->GetRegisterAccountCr() : account;
	if (account != nullptr && sideAccount != nullptr)
		PairByRole(keys, sideAccount->GetQueryColumn(), published->ResolveColumnByName(PublishedAccountName(reg, shape)));

	std::vector<ibAcctBreakdownColumn> layout;
	DescribeBreakdown(reg, shape, creditSide, /*kinds*/ {}, ReadOfShape(published), layout);
	for (const ibAcctBreakdownColumn& column : layout) {
		if (BreakdownCarriesKind(column))
			PairByRole(keys, column.m_kindAttribute->GetQueryColumn(), published->ResolveColumnByName(column.m_kindAlias));
		PairByRole(keys, column.m_attribute->GetQueryColumn(), published->ResolveColumnByName(column.m_alias));
	}

	for (const auto dimension : reg->GetDimensionArrayObject())
		if (dimension != nullptr)
			if (const std::shared_ptr<const ibBackendQueryColumn> column = published->ResolveColumnByName(dimension->GetName()))
				PairByRole(keys, reg->GetRegisterDimension(creditSide, dimension), column);

	return keys;
}

// ⭐⭐ THE CORRESPONDENT'S KEY ON ONE SIDE'S MOVEMENTS, under the names the turnovers publish it by — the other side's
// account as `CorrAccount`, its slots as they stand as `CorrAccountDimension<n>` with their kinds, the other half of a
// field kept per side as `<field>Corr`. The debit side reads the credit ones and the credit side the debit ones, so
// "62 against 51" from either side is ONE key — the pair ComputeTurnover stitches in RAM. The view's movement arm keeps
// them under the register's own fields (ContributeTables); no stored row carries them.
std::vector<ibAcctServerKey> ServerCorrespondentKeys(const ibValueMetaObjectAccountingRegister* reg,
                                                     const std::shared_ptr<const ibBackendQueryable>& published, bool creditSide)
{
	using Reg = ibValueMetaObjectAccountingRegister;
	std::vector<ibAcctServerKey> keys;
	const bool other = !creditSide;

	if (const ibValueMetaObjectAttributeBase* account = other ? reg->GetRegisterAccountCr() : reg->GetRegisterAccount())
		PairByRole(keys, account->GetQueryColumn(), published->ResolveColumnByName(Reg::CorrAccountColumnName()));

	std::vector<ibAcctBreakdownColumn> layout;
	DescribeBreakdown(reg, ibAcctShape::Turnovers, other, /*kinds*/ {}, ReadOfShape(published), layout, /*corr*/ true);
	for (const ibAcctBreakdownColumn& column : layout) {
		if (BreakdownCarriesKind(column))
			PairByRole(keys, column.m_kindAttribute->GetQueryColumn(), published->ResolveColumnByName(column.m_kindAlias));
		PairByRole(keys, column.m_attribute->GetQueryColumn(), published->ResolveColumnByName(column.m_alias));
	}

	for (const auto dimension : reg->GetDimensionArrayObject())
		if (const ibValueMetaObjectAttributeBase* half = reg->GetFieldSide(other, dimension))
			if (const std::shared_ptr<const ibBackendQueryColumn> column = published->ResolveColumnByName(Reg::CorrFieldColumnName(dimension->GetName())))
				PairByRole(keys, half->GetQueryColumn(), column);

	return keys;
}

// ⭐ WHAT A SIDE'S READ IS FILTERED BY — the caller's condition over the dimensions, each leaf asked of
// the side's own half (a non-balance dimension is two columns, and the credit surface has only the
// credit one), and the account condition as the accounts it names, on the side's own account column.
//
// The dimension is recognised by the COLUMN'S ID, which a published column keeps as its dimension's own
// metaId — not by the name, which two things may share.
//
// ⭐⭐ THE WHOLE CONDITION, NOT ITS FLAT EQUALITIES. This took the leaves an AND of `=` holds and dropped the
// rest without a word — a NOT, an OR, a walk through the account were simply not asked, and the read came
// back wider than the question. The condition is now found again on the side's surface (ConditionOnPass —
// the same finding the RAM passes make) and lowered whole by the door that writes every other WHERE.
std::vector<ibQueryExprPtr> ServerFilters(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                                          const ibQueryPredicatePtr& filter, const std::vector<ibValue>& kinds,
                                          const ibQueryHierarchyScope& accounts, bool creditSide, const ibString& rows)
{
	std::vector<ibQueryExprPtr> out;
	const ibMetaData* metaData = reg->GetMetaData();

	// Lowered under the name the rows are read by (ibMaterializeReadSpec::m_rowsAlias): a walk through a
	// reference finds its outer row under it in either half of the cut.
	const std::shared_ptr<const ibBackendQueryable> view = reg->GetTurnoverViewQueryable(creditSide);
	if (const ibQueryPredicatePtr here = ConditionOnPass(reg, view, shape, creditSide, kinds, {}, filter))
		if (const ibQueryExprPtr lowered = ibDbTableProvider::BuildPredicateIR(view, here, rows))
			out.push_back(lowered);

	const ibValueMetaObjectAttributeBase* account = creditSide ? reg->GetRegisterAccountCr() : reg->GetRegisterAccount();
	if (!accounts.IsEmpty() && account != nullptr) {
		ibQueryExprPtr any;
		for (const ibValue& value : accounts.Accepted())
			if (const ibQueryExprPtr one = ibRegCompositeIR(account->GetQueryColumn(), metaData, value, ibQueryBinOp::Eq))
				any = any ? ibBinOp(ibQueryBinOp::Or, any, one) : one;
		if (any)
			out.push_back(any);
	}
	return out;
}

// Does the account condition REPORT rows under another account? `IN HIERARCHY` does — the subordinates
// add up into the one named — and a stored row cannot be re-keyed under a value the server would have to
// be handed per account, so such a call keeps the RAM road. A plain `IN` or `=` names the rows it wants
// and nothing more, which is an ordinary filter. Asked of the predicate, so the gate reads nothing.
bool AccountConditionFoldsHierarchy(const ibQueryPredicatePtr& condition)
{
	if (!condition)
		return false;
	if (condition->m_kind == ibQueryPredicateKind::Leaf)
		return condition->m_leaf.m_unfold != ibQueryDimUnfold::Elements;
	for (const ibQueryPredicatePtr& child : condition->m_children)
		if (AccountConditionFoldsHierarchy(child))
			return true;
	return false;
}


// ⭐⭐ TWO SIDES, ONE ANSWER. A correspondence register keeps a surface per side — the debit one keyed
// by the debit account, the credit one by the credit account — and "the balance of 63" is both at once:
// what 63 took in as a debit account and what it gave out as a credit one. Each side is read on its own,
// answering under the same names; the two are laid one under the other and summed by the key, so an
// account that moved on both sides is one row. What is folded by the account's type is that sum —
// exactly the pair the RAM road folds after its two passes.
//
// ONE SIDE GOES THROUGH THE SAME SUM, so every reader above gets one shape. Its read is grouped by the key
// already: a sum of one row each. (Until 2026-11-18 it was more — an empty value stored two ways was two rows
// of one key as read, and this is where they became one.)
ibQueryRelPtr SumOfSides(const std::vector<ibQueryRelPtr>& sides, const std::vector<ibString>& keyNames,
                         const std::vector<ibString>& figureNames, const ibString& alias)
{
	ibQueryRelPtr all = sides.front();
	for (size_t i = 1; i < sides.size(); ++i)
		all = ibUnionAll(all, sides[i]);

	const ibString unionAlias = alias + ibT("_u");
	std::vector<ibQueryProjItem> projection;
	std::vector<ibQueryExprPtr>  groupKeys;
	for (const ibString& name : keyNames) {
		projection.push_back({ ibCol(unionAlias, name), name });
		groupKeys.push_back(ibCol(unionAlias, name));
	}
	for (const ibString& name : figureNames)
		projection.push_back({ ibCast(ibFunc(ibT("SUM"), { ibCol(unionAlias, name) }), ibTypeNumber(18, 6)), name });

	return ibAggregate(ibSubquery(all, unionAlias), std::move(projection), std::move(groupKeys));
}

// The sides a server read stands on: both surfaces of a correspondence register, the one of a one-sided.
std::vector<bool> SidesOf(const ibValueMetaObjectAccountingRegister* reg)
{
	return reg->IsCorrespondence() ? std::vector<bool>{ false, true } : std::vector<bool>{ false };
}

// One figure a server read asks for: the name it answers under, which side it is, how it is summed and
// over which rows, and the stored turnover it is summed from.
struct ibAcctServerFigure
{
	ibString          m_name;
	bool              m_credit;      // the side whose rows it is summed on — a correspondent's figure is the other side's half
	ibMaterializeAgg  m_agg;
	ibMaterializeWhen m_when;
	ibString          m_from;    // the stored turnover's logical name, asked of the side's view
};

// ⭐ ONE SIDE'S READ, ANSWERING UNDER THE PUBLISHED NAMES. The spec arrives with what does not depend on
// the side — the period, the interval, the grain, the arm cut — and this adds the side's surface, key,
// filters and figures. A figure the side does not store (the credit turnover on the debit surface of a
// correspondence register) is a typed zero, so both sides answer with the same columns. `keyNames` comes
// back as the names the key answers under, the period among them when the read is cut into periods.
ibQueryRelPtr ServerSideRead(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& published,
                             ibAcctShape shape, bool creditSide, ibMaterializeReadSpec spec,
                             const ibQueryPredicatePtr& filter, const std::vector<ibValue>& kinds,
                             const ibQueryHierarchyScope& accounts, bool byCorrespondent,
                             const std::vector<ibAcctServerFigure>& figures, const ibString& alias,
                             std::vector<ibString>& keyNames)
{
	const std::shared_ptr<const ibBackendQueryable> view = reg->GetTurnoverViewQueryable(creditSide);
	if (view == nullptr)
		return nullptr;

	// The side's rows as they stand — the accumulation register's road: the totals and the movements, each half
	// of a cut read from its own relation, and no dressed view between them.
	if (!ibRegFillTotalsRows(spec, reg, creditSide))
		return nullptr;
	spec.m_rowsAlias = alias + ibT("_rows");

	std::vector<ibAcctServerKey> keys = ServerKeys(reg, published, shape, creditSide);
	// ⭐ BY THE MOVEMENT its own fields are a key as well: the recorder, and the line where the shape publishes it
	// (`Record`). The view's movement arm keeps them under the register's own fields (#646).
	if (spec.m_grain == ibMaterializeGrain::Movements)
		for (const ibValueMetaObjectAttributePredefined* movement : { reg->GetRegisterRecorder(), reg->GetRegisterLineNumber() })
			if (movement != nullptr)
				if (std::shared_ptr<const ibBackendQueryColumn> answer = published->ResolveColumnByName(movement->GetName()))
					PairByRole(keys, movement->GetQueryColumn(), answer);
	// ⭐⭐ CUT BY THE CORRESPONDENT the key holds the other side of each posting as well, and no stored row carries it:
	// the rows are the movements alone, folded to the reading's own grain (ibMaterializeReadSpec::m_storedRows).
	if (byCorrespondent) {
		for (ibAcctServerKey& key : ServerCorrespondentKeys(reg, published, creditSide))
			keys.push_back(std::move(key));
		spec.m_storedRows.reset();
	}
	for (const ibAcctServerKey& key : keys)
		spec.m_keyColumns.push_back(key.m_stored);

	// The filters ride INSIDE the subquery, so the selection happens on the server before the outer
	// query sees a row — which is the whole point of handing the door a relation instead of rows.
	spec.m_filters = ServerFilters(reg, shape, filter, kinds, accounts, creditSide, spec.m_rowsAlias);

	// ⭐ THE PHYSICAL NAMES ARE ASKED FOR, NOT SPELLED — a read spec naming a column the view does not
	// have returns NULLs rather than an error. The logical side is `ibAcctFigure`; the physical side is
	// the view's business.
	const auto storedHere = [reg, creditSide](const ibAcctServerFigure& figure) {
		return !reg->IsCorrespondence() || figure.m_credit == creditSide;
	};
	for (const ibAcctServerFigure& figure : figures)
		if (storedHere(figure))
			spec.m_columns.push_back({ figure.m_name, ibRegPhysicalOf(view, figure.m_from), ibString(),
			                           figure.m_agg, figure.m_when, true });

	std::vector<ibQueryProjItem> projection;
	keyNames.clear();
	for (const ibAcctServerKey& key : keys) {
		projection.push_back({ ibCol(alias, key.m_stored), key.m_published });
		keyNames.push_back(key.m_published);
	}
	// ⚠ THE PERIOD IS A COLUMN OF THE ANSWER when the read is cut into periods — the read puts it into
	// the grouping itself, and a projection built from the key alone would group by the month and
	// decline to say which month.
	if (spec.m_grain != ibMaterializeGrain::Whole) {
		projection.push_back({ ibCol(alias, spec.m_periodColumn), spec.m_periodColumn });
		keyNames.push_back(spec.m_periodColumn);
	}
	// ⚠ A SUM OF NOTHING IS ZERO. A figure added to a register that already had postings is NULL in every
	// stored row written before it, and a sum over only those is NULL — which reads as "no such accounting
	// here" where the account does keep it and nothing moved (measured 2026-09-16: the quantity of goods
	// account 28 inside a July day). Coalesced where the side answers, so the zero is said once.
	for (const ibAcctServerFigure& figure : figures)
		projection.push_back({ storedHere(figure) ? ibFunc(ibT("COALESCE"), { ibCol(alias, figure.m_name), ibRegTypedZero() }) : ibRegTypedZero(),
		                       figure.m_name });

	return ibProject(RenderMaterializedRead(spec, alias), std::move(projection));
}

// Every side of the register read, and the sides summed into one answer — a relation under `alias`'s
// sub-aliases, with the key under the names in `keyNames` and the figures under their own. Null when a
// side has no surface to read.
ibQueryRelPtr ServerRead(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& published,
                         ibAcctShape shape, const ibMaterializeReadSpec& spec,
                         const ibQueryPredicatePtr& filter, const std::vector<ibValue>& kinds,
                         const ibQueryHierarchyScope& accounts, bool byCorrespondent,
                         const std::vector<ibAcctServerFigure>& figures, const ibString& alias,
                         std::vector<ibString>& keyNames)
{
	std::vector<ibQueryRelPtr> sides;
	for (bool creditSide : SidesOf(reg)) {
		ibQueryRelPtr side = ServerSideRead(reg, published, shape, creditSide, spec, filter, kinds, accounts, byCorrespondent, figures,
			alias + (creditSide ? ibT("_cr") : ibT("_dr")), keyNames);
		if (side == nullptr)
			return nullptr;
		sides.push_back(side);
	}

	std::vector<ibString> figureNames;
	for (const ibAcctServerFigure& figure : figures)
		figureNames.push_back(figure.m_name);
	return SumOfSides(sides, keyNames, figureNames, alias);
}

// ⭐⭐ THE CALL'S BREAKDOWN, RE-KEYED OVER A READ OF THE SLOTS AS THEY STAND — a breakdown BY KIND and a
// TURNOVERS-ONLY breakdown, answered by the server. The stored surface is keyed by the slots (their kinds beside
// them), and so is its read; over it each row is re-keyed the way the RAM road keys it, and summed again:
//
//   by kind        a column per asked kind: the value of the slot that kind stands in, a CASE over the slots —
//                  ProjectDimensionByKind, applied to what the surface already grouped
//   turnovers-only a BALANCE is not kept along such a breakdown: the slot leaves the key, value and kind
//                  (FoldOutSummaryOnly). Which slot that is, is DATA — the flag on the row of the account's kinds
//                  table for the kind standing in it — so it is asked per row, once per slot, and carried up as a
//                  0/1 column the levels above test
//
// Three levels: the flags, the keys (a GROUP BY over a CASE that holds a subquery is refused by Firebird), the sums.
enum class ibAcctTake
{
	AsRead,                 // the figure as the read holds it
	Zero,                   // a typed zero — the half a UNION arm does not report
	UnlessTurnoversOnly,    // zero on a row standing on a turnovers-only breakdown: a balance row's own turnovers
};

struct ibAcctTakeFigure
{
	ibString   m_name;      // what the re-keyed read answers under
	ibString   m_from;      // the read's figure it is taken from
	ibAcctTake m_take;
};

struct ibAcctRegroup
{
	std::shared_ptr<const ibBackendQueryable> m_asStand;                       // the shape the read was keyed by (no kinds asked)
	std::shared_ptr<const ibBackendQueryable> m_published;                     // the call's shape — the names the key answers under
	std::shared_ptr<const ibBackendQueryable> m_reported;                      // the query's own shape, where the key is wider than it reads (SplitServerRead); null = the same
	ibAcctShape                               m_shape = ibAcctShape::Balance;
	std::vector<ibValue>                      m_kinds;                         // asked; empty = the slots as they stand
	bool                                      m_foldTurnoversOnly = false;     // a balance key: turnovers-only slots leave it
	bool                                      m_onlyTurnoversOnly = false;     // keep only the rows standing on such a slot
};

// The name the turnovers-only flag of slot `i` is carried under between the levels.
ibString TurnoversOnlyFlagName(size_t i)
{
	return ibString::Format(ibT("TurnoversOnly%u"), static_cast<unsigned>(i + 1));
}

// Every figure the takes read, once — what the lower levels carry up.
std::vector<ibString> TakenFrom(const std::vector<ibAcctTakeFigure>& figures)
{
	std::vector<ibString> out;
	for (const ibAcctTakeFigure& figure : figures)
		if (std::find(out.begin(), out.end(), figure.m_from) == out.end())
			out.push_back(figure.m_from);
	return out;
}

// The column a balance-and-turnovers row says it stands on a turnovers-only breakdown by (BalanceAndTurnoverArms).
const ibString& StandsOnTurnoversOnlyName()
{
	static const ibString s_name(ibT("StandsOnTurnoversOnly"));
	return s_name;
}

// `keyNames` in: the read's key; out: the key the re-keyed read answers under.
ibQueryRelPtr RegroupServerRead(const ibValueMetaObjectAccountingRegister* reg, const ibQueryRelPtr& read,
	const ibAcctRegroup& how, const std::vector<ibAcctTakeFigure>& figures, std::vector<ibString>& keyNames,
	const ibString& alias)
{
	const ibMetaData* metaData = reg->GetMetaData();
	const ibString r = alias + ibT("_r"), s = alias + ibT("_s"), g = alias + ibT("_g");
	const std::vector<ibString> carried = TakenFrom(figures);

	std::vector<ibAcctBreakdownColumn> stand, asked;
	DescribeBreakdown(reg, how.m_shape, /*creditSide*/ false, {}, ReadOfShape(how.m_asStand), stand);
	if (!how.m_kinds.empty())
		DescribeBreakdown(reg, how.m_shape, /*creditSide*/ false, how.m_kinds, ReadOfShape(how.m_published), asked);

	std::set<ibString> slotFields;   // re-keyed below, never passed through
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> kindOf(stand.size(), nullptr), valueOf(stand.size(), nullptr);
	for (size_t i = 0; i < stand.size(); ++i) {
		kindOf[i]  = stand[i].m_kindAlias.IsEmpty() ? nullptr : how.m_asStand->ResolveColumnByName(stand[i].m_kindAlias);
		valueOf[i] = how.m_asStand->ResolveColumnByName(stand[i].m_alias);
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : { kindOf[i], valueOf[i] })
			if (column != nullptr)
				for (const ibString& field : ColumnFieldNames(*column))
					slotFields.insert(field);
	}

	// --- the flags: is slot i a turnovers-only breakdown of the row's account ---------------------------------------
	bool asksTurnoversOnly = how.m_foldTurnoversOnly || how.m_onlyTurnoversOnly;
	for (const ibAcctTakeFigure& figure : figures)
		asksTurnoversOnly = asksTurnoversOnly || figure.m_take == ibAcctTake::UnlessTurnoversOnly;
	const ibAcctKindsTable kinds = KindsTableOf(reg);
	const std::shared_ptr<const ibBackendQueryColumn> accountCol = how.m_asStand->ResolveColumnByName(PublishedAccountName(reg, how.m_shape));
	const ibString accountId = accountCol != nullptr ? ibRegFieldOfRole(accountCol, ibColumnRole::ReferenceId) : ibString();
	std::vector<bool> flagged(stand.size(), false);
	ibQueryRelPtr source = ibSubquery(read, r);
	ibString below = r;
	if (asksTurnoversOnly && kinds.m_rows != nullptr && kinds.m_summaryCol != nullptr && !accountId.IsEmpty()) {
		std::vector<ibQueryProjItem> level;
		for (const ibString& name : keyNames)
			level.push_back({ ibCol(r, name), name });
		for (const ibString& name : carried)
			level.push_back({ ibCol(r, name), name });
		for (size_t i = 0; i < stand.size(); ++i) {
			if (kindOf[i] == nullptr)
				continue;
			const ibString k = alias + ibString::Format(ibT("_to%u"), static_cast<unsigned>(i));
			const ibQueryExprPtr summary = ibBinOp(ibQueryBinOp::And, ibRegSameValueIR(kindOf[i], r, kinds.m_kindCol, k),
				ibRegCompositeIR(kinds.m_summaryCol, metaData, ibValue(true), ibQueryBinOp::Eq, k));
			level.push_back({ ibAcctOneIf(KindsRowExists(kinds, r, accountId, summary, k)), TurnoversOnlyFlagName(i) });
			flagged[i] = true;
		}
		source = ibSubquery(ibProject(source, std::move(level)), s);
		below = s;
	}
	const auto turnoversOnly = [&](size_t i) { return ibAcctIsOne(ibCol(below, TurnoversOnlyFlagName(i))); };

	// A row stands on a turnovers-only breakdown the call REPORTS: any such slot as they stand, only an asked kind's.
	const auto reports = [&how](const ibAcctBreakdownColumn& column) {
		return how.m_reported == nullptr || how.m_reported->ResolveColumnByName(column.m_alias) != nullptr;
	};
	ibQueryExprPtr stands;
	for (size_t i = 0; i < stand.size(); ++i) {
		if (!flagged[i] || (how.m_kinds.empty() && !reports(stand[i])))
			continue;
		ibQueryExprPtr reported = turnoversOnly(i);
		if (!how.m_kinds.empty()) {
			ibQueryExprPtr anyAsked;
			for (const ibAcctBreakdownColumn& column : asked)
				if (const ibQueryExprPtr one = reports(column) ? ibRegCompositeIR(kindOf[i], metaData, column.m_requestedKind, ibQueryBinOp::Eq, below) : nullptr)
					anyAsked = anyAsked ? ibBinOp(ibQueryBinOp::Or, anyAsked, one) : one;
			reported = anyAsked ? ibBinOp(ibQueryBinOp::And, reported, anyAsked) : nullptr;
		}
		if (reported)
			stands = stands ? ibBinOp(ibQueryBinOp::Or, stands, reported) : reported;
	}
	if (how.m_onlyTurnoversOnly) {
		if (!stands)
			return nullptr;   // no row can stand on one — the caller has nothing to add
		source = ibFilter(source, stands);
	}

	// --- the keys ---------------------------------------------------------------------------------------------------
	std::vector<ibQueryProjItem> level;
	std::vector<ibString> outKeys;
	for (const ibString& name : keyNames)
		if (!slotFields.contains(name)) {
			level.push_back({ ibCol(below, name), name });
			outKeys.push_back(name);
		}
	const bool fold = how.m_foldTurnoversOnly;
	if (how.m_kinds.empty()) {
		for (size_t i = 0; i < stand.size(); ++i)
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : { kindOf[i], valueOf[i] }) {
				if (column == nullptr)
					continue;
				for (const ibString& field : ColumnFieldNames(*column)) {
					const ibQueryExprPtr value = ibCol(below, field);
					level.push_back({ fold && flagged[i] ? ibCase({ { turnoversOnly(i), ibConst(ibValue()) } }, value) : value, field });
					outKeys.push_back(field);
				}
			}
	}
	else {
		for (const ibAcctBreakdownColumn& column : asked) {
			const std::shared_ptr<const ibBackendQueryColumn> out = how.m_published->ResolveColumnByName(column.m_alias);
			if (out == nullptr)
				continue;
			const std::vector<ibColumnSlot> outSlots = DescribeColumnLayout(*out);
			std::vector<std::vector<std::pair<ibQueryExprPtr, ibQueryExprPtr>>> cases(outSlots.size());
			for (size_t i = 0; i < stand.size(); ++i) {
				if (kindOf[i] == nullptr || valueOf[i] == nullptr)
					continue;
				ibQueryExprPtr when = ibRegCompositeIR(kindOf[i], metaData, column.m_requestedKind, ibQueryBinOp::Eq, below);
				if (!when)
					continue;
				if (fold && flagged[i])
					when = ibBinOp(ibQueryBinOp::And, when, ibBinOp(ibQueryBinOp::Eq, ibCol(below, TurnoversOnlyFlagName(i)),
						ibCast(ibConst(ibValue(0)), ibTypeInteger())));
				// Every slot of a side is declared alike, so its fields stand position for position with the column's.
				const std::vector<ibColumnSlot> slotSlots = DescribeColumnLayout(*valueOf[i]);
				for (size_t f = 0; f < outSlots.size() && f < slotSlots.size(); ++f)
					cases[f].push_back({ when, ibCol(below, slotSlots[f].m_name) });
			}
			for (size_t f = 0; f < outSlots.size(); ++f) {
				if (cases[f].empty())
					continue;
				level.push_back({ ibCase(std::move(cases[f]), nullptr), outSlots[f].m_name });
				outKeys.push_back(outSlots[f].m_name);
			}
		}
	}
	for (const ibAcctTakeFigure& figure : figures) {
		const ibQueryExprPtr value = ibCol(below, figure.m_from);
		switch (figure.m_take) {
		case ibAcctTake::AsRead:
			level.push_back({ value, figure.m_name });
			break;
		case ibAcctTake::Zero:
			level.push_back({ ibRegTypedZero(), figure.m_name });
			break;
		case ibAcctTake::UnlessTurnoversOnly:
			level.push_back({ stands ? ibCase({ { stands, ibRegTypedZero() } }, value) : value, figure.m_name });
			break;
		}
	}

	// --- the sums ---------------------------------------------------------------------------------------------------
	std::vector<ibQueryProjItem> projection;
	std::vector<ibQueryExprPtr> groupKeys;
	for (const ibString& name : outKeys) {
		projection.push_back({ ibCol(g, name), name });
		groupKeys.push_back(ibCol(g, name));
	}
	for (const ibAcctTakeFigure& figure : figures)
		projection.push_back({ ibCast(ibFunc(ibT("SUM"), { ibCol(g, figure.m_name) }), ibTypeNumber(18, 6)), figure.m_name });

	keyNames = outKeys;
	return ibAggregate(ibSubquery(ibProject(source, std::move(level)), g), std::move(projection), std::move(groupKeys));
}

// ⭐ A BALANCE-AND-TURNOVERS READ WITH TURNOVERS-ONLY BREAKDOWNS — two arms, one answer (the RAM road's lending):
//
//   balances   keyed WITHOUT the turnovers-only breakdown: the opening and the closing of every row of that key —
//              the turnovers along the breakdown included, so the balance closes on them — and turnovers of the
//              key's own rows only
//   turnovers  the rows standing ON such a breakdown, keyed by it: their turnovers, and no balance (a marker the
//              projection above reads, so the balances there are empty rather than zero)
//
// `marker` names the 0/1 column that says which arm a row came from.
ibQueryRelPtr BalanceAndTurnoverArms(const ibValueMetaObjectAccountingRegister* reg, const ibQueryRelPtr& read,
	ibAcctRegroup how, const std::vector<ibAcctTakeFigure>& balanceArm, const std::vector<ibAcctTakeFigure>& turnoverArm,
	std::vector<ibString>& keyNames, const ibString& alias)
{
	const ibString& marker = StandsOnTurnoversOnlyName();
	std::vector<ibString> balanceKeys = keyNames, turnoverKeys = keyNames;
	how.m_foldTurnoversOnly = true;
	const ibQueryRelPtr balances = RegroupServerRead(reg, read, how, balanceArm, balanceKeys, alias + ibT("_b"));
	how.m_foldTurnoversOnly = false;
	how.m_onlyTurnoversOnly = true;
	const ibQueryRelPtr turnovers = RegroupServerRead(reg, read, how, turnoverArm, turnoverKeys, alias + ibT("_o"));
	if (balances == nullptr)
		return nullptr;
	keyNames = balanceKeys;

	// Both arms under one column order — the balance arm's — each with its marker.
	const auto arm = [&](const ibQueryRelPtr& rel, const std::vector<ibAcctTakeFigure>& figures, int standsOn, const ibString& a) {
		std::vector<ibQueryProjItem> projection;
		for (const ibString& name : balanceKeys)
			projection.push_back({ ibCol(a, name), name });
		for (const ibAcctTakeFigure& figure : figures)
			projection.push_back({ ibCol(a, figure.m_name), figure.m_name });
		projection.push_back({ ibCast(ibConst(ibValue(standsOn)), ibTypeInteger()), marker });
		return ibProject(ibSubquery(rel, a), std::move(projection));
	};
	const ibQueryRelPtr balanceRows = arm(balances, balanceArm, 0, alias + ibT("_ba"));
	return turnovers != nullptr ? ibUnionAll(balanceRows, arm(turnovers, turnoverArm, 1, alias + ibT("_oa"))) : balanceRows;
}

// ⭐⭐ ROWS ACROSS SEVERAL KEYS, SPLIT BY THE SERVER — ExpandBalanceByKeys as two layers over a read that holds a row a
// key of the balance: each row puts its balance on the side it stands on (ExpandedPairOnServer), and the rows are
// summed by what the query reads of the key, the columns `published` has. One read and a GROUP BY, not a second read
// joined to the first (ibRegRunningGrid says what a join by a key costs).
//
// `figures` — what the read holds and the sum carries; `beside` — what the rows are kept apart by besides the key: the
// period of a grid, the marker of the turnovers-only arm. `keyNames` in: the read's key; out: the query's.
ibQueryRelPtr SplitServerRead(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& published,
	ibAcctShape shape, const ibQueryRelPtr& read, std::vector<ibString> figures, const std::vector<ibString>& beside,
	std::vector<ibString>& keyNames, const ibString& alias)
{
	std::set<ibString> publishedFields;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : published->GetQueryColumns())
		for (const ibString& field : ColumnFieldNames(*column))
			publishedFields.insert(field);
	std::erase_if(keyNames, [&publishedFields](const ibString& name) { return !publishedFields.contains(name); });

	std::vector<ibString> groupNames = keyNames;
	groupNames.insert(groupNames.end(), beside.begin(), beside.end());
	std::vector<ibQueryProjItem> projection;
	for (const std::vector<ibString>* names : { &groupNames, &figures })
		for (const ibString& name : *names)
			projection.push_back({ ibCol(alias, name), name });

	const auto split = [&](const ibValueMetaObjectAttributeBase* resource, const ibString& debit, const ibString& credit,
		const ibString& expandedDebit, const ibString& expandedCredit) {
		const auto pair = ExpandedPairOnServer(ibBinOp(ibQueryBinOp::Sub, ibCol(alias, FigureField(resource, debit)), ibCol(alias, FigureField(resource, credit))));
		projection.push_back({ pair.first,  FigureField(resource, expandedDebit) });
		projection.push_back({ pair.second, FigureField(resource, expandedCredit) });
		figures.push_back(FigureField(resource, expandedDebit));
		figures.push_back(FigureField(resource, expandedCredit));
	};
	for (const auto resource : reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		if (shape == ibAcctShape::Balance) {
			split(resource, ibAcctFigure::BalanceDr, ibAcctFigure::BalanceCr, ibAcctFigure::ExpandedBalanceDr, ibAcctFigure::ExpandedBalanceCr);
			continue;
		}
		split(resource, ibAcctFigure::OpeningBalanceDr, ibAcctFigure::OpeningBalanceCr, ibAcctFigure::OpeningExpandedBalanceDr, ibAcctFigure::OpeningExpandedBalanceCr);
		split(resource, ibAcctFigure::ClosingBalanceDr, ibAcctFigure::ClosingBalanceCr, ibAcctFigure::ClosingExpandedBalanceDr, ibAcctFigure::ClosingExpandedBalanceCr);
	}
	return SumOfSides({ ibProject(ibSubquery(read, alias), std::move(projection)) }, groupNames, figures, alias);
}

// The accounts a server read is narrowed to. The gate has already sent a condition that reports rows
// under another account back to the RAM road, so what arrives here names its accounts outright and the
// scope reads nothing.
// `published` is the reading, which names its own `Account` (ScopeFromAccountCondition).
ibQueryHierarchyScope ServerAccounts(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& published,
                                     ibAcctShape shape, const ibQueryPredicatePtr& condition)
{
	const ibValueMetaObjectAttributeBase* account = reg->GetRegisterAccount();
	return account != nullptr
		? ScopeFromAccountCondition(reg->GetQueryable(), account->GetQueryColumn(), condition,
			published != nullptr ? published->ResolveColumnByName(PublishedAccountName(reg, shape)) : nullptr)
		: ibQueryHierarchyScope();
}

// The gate every stored-surface reading shares on the account arguments. A CORRESPONDING account ("the
// turnovers of 51 against 62") is a question about the OTHER account of a movement, which no stored row
// holds — it is answered by the movements. An account condition that reports rows under another account
// is the RAM road's too (AccountConditionFoldsHierarchy).
bool AccountArgumentsReadOnServer(const ibQueryPredicatePtr& accountDr, const ibQueryPredicatePtr& accountCr)
{
	return accountCr == nullptr && !AccountConditionFoldsHierarchy(accountDr);
}

// ⭐⭐ BALANCE AND TURNOVERS PER PERIOD, ON THE SERVER — every period of the interval for every key.
//
// The owner's rule (Max, 2026-09-16): a period where a balance stands or something moved is a row, a period
// with a balance and no movement reports zero turnovers, a period with neither is no row. What the stored
// surface has is only the periods something moved in, and no window invents the others — so the read is
// assembled around a CALENDAR:
//
//   turnovers   the sides' turnovers per key per period (the ordinary server read, grouped by the period);
//   opening     each key's balance entering the interval (the same read, before its start), NOT pruned —
//               grouped over every row up to the end, it is also the set of every key;
//   grid        the opening read times every period of the calendar;
//   running     the grid joined to the turnovers, and each period's closing the opening plus the turnovers so far —
//               a window along the periods of one key, peers included;
//
// then folded by the account's type exactly as the unperiodised reading folds, and pruned of the rows where
// every figure is zero. One side or two: the turnovers and the opening are already summed across the sides,
// so a correspondence register runs one running sum per side of the KEY, not per surface — which is what
// kept its periodised reading off the server before.
//
// BY KIND and WITH TURNOVERS-ONLY BREAKDOWNS the reads are re-keyed (RegroupServerRead): the opening and the grid by
// the balance key, the running closing on every turnover of that key — the ones along a turnovers-only breakdown
// lent to it — and the rows standing on such a breakdown laid under the grid with their turnovers and no balance.
ibQueryRelPtr PeriodisedOnServer(const ibValueMetaObjectAccountingRegister* reg, const std::shared_ptr<const ibBackendQueryable>& published,
                                 ibAcctShape shape, const ibRegBound& begin, const ibRegBound& end, const ibRegFold& fold,
                                 const ibQueryPredicatePtr& filter, const ibQueryPredicatePtr& accountDr,
                                 const std::vector<ibValue>& kinds, const ibQueryReadColumns& columns, bool turnoversOnly,
                                 const ibString& alias)
{
	const ibValueMetaObjectAttributeBase*   period  = reg->GetRegisterPeriod();
	const ibValueMetaObjectAttributeBase*   account = reg->GetRegisterAccount();
	const ibValueMetaObjectChartOfAccounts* chart   = reg->GetChartOfAccounts();
	if (period == nullptr || account == nullptr || chart == nullptr || chart->GetQueryable() == nullptr)
		return nullptr;
	// ⭐ BY THE RECORDER OR THE LINE there is no calendar: the turnovers are read per movement and the balances run
	// along them (ibRegRunningMovements, #646).
	const bool byMovement = fold.FromMovements();
	const std::vector<ibDateTime> periods = byMovement ? std::vector<ibDateTime>() : ibRegCalendarOf(begin.m_date, end.m_date, fold.m_unit);
	if (periods.empty() && !byMovement)
		return nullptr;

	const ibString periodField = ibRegValueField(period);
	const ibQueryHierarchyScope accounts = ServerAccounts(reg, published, shape, accountDr);

	// --- the turnovers per key per period — or per movement --------------------------------------------
	ibMaterializeReadSpec t;
	t.m_periodColumn = periodField;
	t.m_from         = begin.m_date;
	t.m_to           = end.m_date;
	// …a movement of nothing still stands between two balances, and is pruned below, after the run.
	t.m_dropZeroRows = !byMovement;
	t.m_grain        = byMovement ? ibMaterializeGrain::Movements : ibMaterializeGrain::Calendar;
	t.m_periodUnit   = fold.m_unit;
	t.m_fromGrain    = byMovement ? ibValue() : ibValue(periods.front());
	ibRegFillArmCut(t, reg, end, begin);

	// --- the balance entering the interval, per key ---------------------------------------------------------
	ibMaterializeReadSpec o;
	o.m_periodColumn = periodField;
	o.m_from         = begin.m_date;
	o.m_to           = end.m_date;
	// ⭐ NOT PRUNED: this read is also the KEY SET. Grouped over every row up to the end of the interval, it
	// has a row for each key that holds a balance entering it or moves inside it — a zero opening included —
	// so the grid is this read times the calendar, and the turnovers are joined to it once.
	o.m_dropZeroRows = false;
	ibRegFillArmCut(o, reg, end, begin);

	std::vector<ibAcctServerFigure> turnovers, openings;
	for (const auto resource : reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const ibString fromDr = FigureName(resource, ibAcctFigure::TurnoverDr);
		const ibString fromCr = FigureName(resource, ibAcctFigure::TurnoverCr);
		turnovers.push_back({ FigureField(resource, ibAcctFigure::TurnoverDr), false, ibMaterializeAgg::Value, ibMaterializeWhen::InRange, fromDr });
		turnovers.push_back({ FigureField(resource, ibAcctFigure::TurnoverCr), true,  ibMaterializeAgg::Value, ibMaterializeWhen::InRange, fromCr });
		openings.push_back({ FigureField(resource, ibAcctFigure::OpeningBalanceDr), false, ibMaterializeAgg::Value, ibMaterializeWhen::BeforeFrom, fromDr });
		openings.push_back({ FigureField(resource, ibAcctFigure::OpeningBalanceCr), true,  ibMaterializeAgg::Value, ibMaterializeWhen::BeforeFrom, fromCr });
	}
	if (turnovers.empty())
		return nullptr;

	const bool rekeys = !kinds.empty() || turnoversOnly;
	// Keyed by the whole key where the balance is split below the query's rows — see the balance reading.
	const bool split = ReadsExpandedAcrossKeys(reg, shape, kinds, columns);
	const ibQueryReadColumns keyed = split ? ibQueryReadColumns() : columns;
	const std::shared_ptr<const ibBackendQueryable> keyShape = split ? reg->GetShapeQueryable(shape, kinds, {}, fold, keyed) : published;
	const std::shared_ptr<const ibBackendQueryable> readShape = rekeys
		? reg->GetShapeQueryable(shape, {}, {}, fold, ReadAsSlotsStand(reg, shape, kinds, keyed)) : keyShape;
	if (readShape == nullptr || keyShape == nullptr)
		return nullptr;
	std::vector<ibString> turnKeys, keyNames;
	ibQueryRelPtr turnRead = ServerRead(reg, readShape, shape, t, filter, kinds, accounts, /*byCorrespondent*/ false, turnovers,
		alias + ibT("_ptr"), turnKeys);
	ibQueryRelPtr openRead = ServerRead(reg, readShape, shape, o, filter, kinds, accounts, /*byCorrespondent*/ false, openings,
		alias + ibT("_por"), keyNames);
	if (turnRead == nullptr || openRead == nullptr)
		return nullptr;

	// --- the grid and its running balances, one per side of each resource (registerQueryLowering.h) ----------
	// With turnovers-only breakdowns a balance runs on every turnover of its key and reports its own rows' only: the
	// running sum reads the turnovers `…WithLent`, the period reports the plain ones.
	std::vector<ibString> passThrough;
	std::vector<ibRegRunningFigure> running;
	std::vector<ibAcctTakeFigure> turnTakes, openTakes, standingTakes;
	for (const auto resource : reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		for (const bool credit : { false, true }) {
			const ibString turnName = FigureField(resource, credit ? ibAcctFigure::TurnoverCr : ibAcctFigure::TurnoverDr);
			const ibString openName = FigureField(resource, credit ? ibAcctFigure::OpeningBalanceCr : ibAcctFigure::OpeningBalanceDr);
			const ibString runName  = turnoversOnly ? turnName + ibT("WithLent") : turnName;
			passThrough.push_back(turnName);
			running.push_back({ runName, openName, openName,
				FigureField(resource, credit ? ibAcctFigure::ClosingBalanceCr : ibAcctFigure::ClosingBalanceDr) });
			turnTakes.push_back({ turnName, turnName, turnoversOnly ? ibAcctTake::UnlessTurnoversOnly : ibAcctTake::AsRead });
			if (turnoversOnly)
				turnTakes.push_back({ runName, turnName, ibAcctTake::AsRead });
			openTakes.push_back({ openName, openName, ibAcctTake::AsRead });
			standingTakes.push_back({ turnName, turnName, ibAcctTake::AsRead });
		}
	}

	ibQueryRelPtr standing;
	if (rekeys) {
		ibAcctRegroup how;
		how.m_asStand           = readShape;
		how.m_published         = keyShape;
		how.m_reported          = published;
		how.m_shape             = shape;
		how.m_kinds             = kinds;
		how.m_foldTurnoversOnly = turnoversOnly;
		const ibQueryRelPtr asStand = turnRead;
		std::vector<ibString> standingKeys = turnKeys;
		openRead = RegroupServerRead(reg, openRead, how, openTakes, keyNames, alias + ibT("_pgo"));
		turnRead = RegroupServerRead(reg, turnRead, how, turnTakes, turnKeys, alias + ibT("_pgt"));
		if (turnoversOnly) {
			how.m_foldTurnoversOnly = false;
			how.m_onlyTurnoversOnly = true;
			standing = RegroupServerRead(reg, asStand, how, standingTakes, standingKeys, alias + ibT("_pgs"));
		}
	}

	// The movement's own fields, under the names the read answers them by (ServerSideRead keys them so).
	std::vector<ibColumnSlot> movementFields;
	if (byMovement)
		for (const ibValueMetaObjectAttributePredefined* movement : { reg->GetRegisterRecorder(), reg->GetRegisterLineNumber() })
			if (movement != nullptr)
				if (std::shared_ptr<const ibBackendQueryColumn> answer = readShape->ResolveColumnByName(movement->GetName()))
					for (const ibColumnSlot& slot : DescribeColumnLayout(*answer))
						movementFields.push_back(slot);

	ibQueryRelPtr grid = byMovement
		? ibRegRunningMovements(openRead, turnRead, begin.m_date, periodField, keyNames, movementFields, passThrough, running, alias)
		: ibRegRunningGrid(openRead, turnRead, periods, periodField, keyNames, passThrough, running, alias);
	if (grid == nullptr)
		return nullptr;

	// …and the rows standing on a turnovers-only breakdown under it, in its column order, marked (BalanceAndTurnoverArms).
	const bool marked = standing != nullptr;
	if (marked) {
		const auto arm = [&](const ibQueryRelPtr& rel, bool standsOn, const ibString& a) {
			std::vector<ibQueryProjItem> projection;
			for (const ibString& name : keyNames)
				projection.push_back({ ibCol(a, name), name });
			projection.push_back({ ibCol(a, periodField), periodField });
			for (const ibString& name : passThrough)
				projection.push_back({ ibCol(a, name), name });
			for (const ibRegRunningFigure& figure : running) {
				projection.push_back({ standsOn ? ibRegTypedZero() : ibCol(a, figure.m_openingOut), figure.m_openingOut });
				projection.push_back({ standsOn ? ibRegTypedZero() : ibCol(a, figure.m_closingOut), figure.m_closingOut });
			}
			projection.push_back({ ibCast(ibConst(ibValue(standsOn ? 1 : 0)), ibTypeInteger()), StandsOnTurnoversOnlyName() });
			return ibProject(ibSubquery(rel, a), std::move(projection));
		};
		grid = ibUnionAll(arm(grid, false, alias + ibT("_pga")), arm(standing, true, alias + ibT("_psa")));
	}
	// The grid has a row a key in every period, so the keys standing in one are all there to be split and summed.
	if (split) {
		std::vector<ibString> figures = passThrough, beside = { periodField };
		for (const ibRegRunningFigure& figure : running)
			figures.insert(figures.end(), { figure.m_openingOut, figure.m_closingOut });
		if (marked)
			beside.push_back(StandsOnTurnoversOnlyName());
		grid = SplitServerRead(reg, published, shape, grid, std::move(figures), beside, keyNames, alias + ibT("_px"));
	}
	const ibString aR = alias + ibT("_pr"), aA = alias + ibT("_pa");
	const ibQueryRelPtr rows = ibSubquery(grid, aR);

	// --- folded by the account's type, as the unperiodised reading folds --------------------------------------
	ibQueryRelPtr joined = ibJoin(rows, ibScan(chart->GetQueryable()->GetQueryTableName(), aA),
		ibRegSameValueIR(account->GetQueryColumn(), aR, chart->GetDataReference()->GetQueryColumn(), aA), ibQueryJoinType::Left);
	std::vector<ibString> breakdowns;   // …and the breakdown slots to their kinds rows (JoinBreakdownKinds)
	if (AnyFigureKeptByBreakdown(reg))
		joined = JoinBreakdownKinds(reg, joined, account->GetQueryColumn(), aR,
			SlotKindsOf(reg, published, shape, /*creditSide*/ false, kinds, columns), alias + ibT("_s"), breakdowns);
	const ibQueryExprPtr accountType = ibCol(aA, ibRegValueField(chart->GetAccountType()));
	ibQueryExprPtr apFolds;
	joined = JoinFullAnalytics(reg, joined, kinds, aR, account->GetQueryColumn(), alias + ibT("_fa"), apFolds);
	const ibQueryExprPtr keepsBalance = marked
		? ibBinOp(ibQueryBinOp::Eq, ibCol(aR, StandsOnTurnoversOnlyName()), ibCast(ibConst(ibValue(0)), ibTypeInteger())) : nullptr;

	std::vector<ibQueryProjItem> projection;
	for (const ibString& name : keyNames)
		projection.push_back({ ibCol(aR, name), name });
	projection.push_back({ ibCol(aR, periodField), periodField });
	for (const ibColumnSlot& slot : movementFields)
		projection.push_back({ ibCol(aR, slot.m_name), slot.m_name });
	ibQueryExprPtr anyFigure;
	const auto nonZero = [&anyFigure](const ibQueryExprPtr& figure) { anyFigure = OrNonZero(anyFigure, figure); };
	for (const auto resource : reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const ibQueryExprPtr kept = BothKept(KindKeptOnServer(reg, resource, aA), KeptByBreakdownOnServer(reg, resource, breakdowns));
		const ibQueryExprPtr turnDr = ibCol(aR, FigureField(resource, ibAcctFigure::TurnoverDr));
		const ibQueryExprPtr turnCr = ibCol(aR, FigureField(resource, ibAcctFigure::TurnoverCr));
		projection.push_back({ FigureWhereKept(kept, turnDr), FigureField(resource, ibAcctFigure::TurnoverDr) });
		projection.push_back({ FigureWhereKept(kept, turnCr), FigureField(resource, ibAcctFigure::TurnoverCr) });
		projection.push_back({ FigureWhereKept(kept, ibBinOp(ibQueryBinOp::Sub, turnDr, turnCr)), FigureField(resource, ibRegFigure::Turnover) });
		nonZero(turnDr);
		nonZero(turnCr);
		const ibQueryExprPtr balanceKept = BothKept(kept, keepsBalance);   // …and none on a turnovers-only row
		const auto foldPair = [&](const ibString& debitName, const ibString& creditName,
			const ibString& grossDebitName, const ibString& grossCreditName, const ibString& netName,
			const ibString& expandedDebitName, const ibString& expandedCreditName) {
			const ibQueryExprPtr grossDr = ibCol(aR, debitName);
			const ibQueryExprPtr grossCr = ibCol(aR, creditName);
			const auto folded = FoldedPairOnServer(accountType, grossDr, grossCr, apFolds);
			const ibQueryExprPtr balance = ibBinOp(ibQueryBinOp::Sub, folded.first, folded.second);
			const auto expanded = split ? std::pair(ibCol(aR, expandedDebitName), ibCol(aR, expandedCreditName)) : ExpandedPairOnServer(balance);
			projection.push_back({ FigureWhereKept(balanceKept, grossDr), grossDebitName });
			projection.push_back({ FigureWhereKept(balanceKept, grossCr), grossCreditName });
			projection.push_back({ FigureWhereKept(balanceKept, folded.first),  debitName });
			projection.push_back({ FigureWhereKept(balanceKept, folded.second), creditName });
			projection.push_back({ FigureWhereKept(balanceKept, balance), netName });
			projection.push_back({ FigureWhereKept(balanceKept, expanded.first),  expandedDebitName });
			projection.push_back({ FigureWhereKept(balanceKept, expanded.second), expandedCreditName });
			nonZero(folded.first);
			nonZero(folded.second);
			if (split) {   // keys that net to nothing are still a row where the pair is read
				nonZero(expanded.first);
				nonZero(expanded.second);
			}
		};
		foldPair(FigureField(resource, ibAcctFigure::OpeningBalanceDr), FigureField(resource, ibAcctFigure::OpeningBalanceCr),
			FigureField(resource, ibAcctFigure::OpeningGrossBalanceDr), FigureField(resource, ibAcctFigure::OpeningGrossBalanceCr),
			FigureField(resource, ibRegFigure::OpeningBalance),
			FigureField(resource, ibAcctFigure::OpeningExpandedBalanceDr), FigureField(resource, ibAcctFigure::OpeningExpandedBalanceCr));
		foldPair(FigureField(resource, ibAcctFigure::ClosingBalanceDr), FigureField(resource, ibAcctFigure::ClosingBalanceCr),
			FigureField(resource, ibAcctFigure::ClosingGrossBalanceDr), FigureField(resource, ibAcctFigure::ClosingGrossBalanceCr),
			FigureField(resource, ibRegFigure::ClosingBalance),
			FigureField(resource, ibAcctFigure::ClosingExpandedBalanceDr), FigureField(resource, ibAcctFigure::ClosingExpandedBalanceCr));
	}

	// --- and a period where every figure is zero is no row ---------------------------------------------
	const ibQueryRelPtr folded = anyFigure ? ibFilter(joined, anyFigure) : joined;
	return ibProject(folded, std::move(projection));
}

} // namespace

bool ibAcctTurnoverQueryable::CanReadOnServer() const
{
	if (m_reg == nullptr || !m_reg->HasMaterializedViews())
		return false;   // the driver maintains nothing — live aggregation is the only road

	// ⭐⭐ BOTH MODES. A correspondence register keeps two surfaces, one per side, and was sent back here
	// on the ground that a read spec reads one relation. It still does — each side is read by its own
	// spec and the two are summed around them (SumOfSides), which is the relation tree's work and not
	// the spec's (2026-09-16: the continental ledger had never once stood on its totals).
	//
	// 🛑 AND THE ACCOUNT ARGUMENTS WERE NEVER APPLIED ON THIS ROAD. They are consumed by the reading and
	// do not reach an outer WHERE, and the server read did not look at them: `Account IN HIERARCHY (&63)`
	// over a one-sided register answered with 28 and 31 as well (measured 2026-09-16).
	if (!AccountArgumentsReadOnServer(m_accountDr, m_accountCr))
		return false;

	// ⭐ A ROW CUT BY THE CORRESPONDENT names two accounts, and a stored side keeps one — so it is read from the
	// movements alone, which carry both (ServerCorrespondentKeys; sent back here, it was grouped once per side and the
	// sides stitched in RAM). A row SELECTED by the correspondent still is sent back: the condition asks columns the
	// side's surface publishes under other ids (ConditionOnPass finds none).
	if (ConditionNamesCorrespondent(m_reg, m_shape, m_filter))
		return false;

	// A BREAKDOWN ASKED FOR BY KIND is read as the slots stand and re-keyed over the read (RegroupServerRead). The
	// credit kinds belong to a paired row only, which this reading does not publish.
	if (!m_kindsCr.empty())
		return false;

	// A CONDITION may name an ACCOUNT DIMENSION, and that half is a question about the SLOTS which is
	// built per pass. The dimension half (m_filter) is already a predicate and rides the spec.
	if (!m_condition.IsEmpty())
		return false;

	// A CALENDAR fold coarser than the grain is a projection the view already publishes; `Period`
	// groups the stored column as it stands. FINER THAN THE STORED GRAIN — per recorder, per line — is
	// answered by the movements by construction, and each side's view carries them as its movement arm
	// (ibMaterializeGrain::Movements); it used to be sent back here, and every step of a query above it
	// computed in RAM (#646). All three are the spec's business. Nothing else is.
	//
	// A CALENDAR unit finer than the grain is such an else — an hour; a day of a register kept by the month. No
	// stored row can be cut to it, and the spec reads the movements alone only per movement, so the RAM road
	// answers it from the movements (ComputeTurnover, ibRegFinerThanStored).
	if (ibRegFinerThanStored(m_reg, m_fold))
		return false;
	return true;
}

ibQueryRelPtr ibAcctTurnoverQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;

	const ibValueMetaObjectAttributeBase* period  = m_reg->GetRegisterPeriod();
	const ibValueMetaObjectAttributeBase* account = m_reg->GetRegisterAccount();
	if (period == nullptr || account == nullptr)
		return nullptr;

	ibMaterializeReadSpec r;
	r.m_periodColumn = ibRegValueField(period);
	r.m_from         = m_begin.m_date;
	r.m_to           = m_end.m_date;
	r.m_dropZeroRows = true;   // the RAM oracle says the same: an all-zero row is not a turnover

	// ⭐ PER PERIOD, when periods were asked for — the grain the balance-and-turnovers reading uses, minus
	// its running forms: a turnover of a month is that month's sum and nothing carried. Without it the
	// read folded the interval whole while the shape published a `Period` the answer did not have.
	const bool periodised = m_fold.HasPeriod();
	if (periodised) {
		r.m_grain      = m_fold.IsCalendar() ? ibMaterializeGrain::Calendar : ibMaterializeGrain::StoredPeriod;
		r.m_periodUnit = m_fold.m_unit;
		r.m_fromGrain  = (r.m_from.GetType() == TYPE_DATE && m_fold.IsCalendar())
			? ibValue(r.m_from.GetDate().BeginOfPeriod(m_fold.m_unit))
			: r.m_from;
	}
	// ⭐ BY THE RECORDER OR THE LINE the rows are the movements alone, the period as it stands — and the movement's
	// own fields join each side's key (ServerSideRead).
	if (m_fold.FromMovements())
		r.m_grain = ibMaterializeGrain::Movements;

	// ⭐⭐ THE CUT, AND THE HALF OF A BOUNDARY THAT ONLY IT CAN SAY. Whole grains come from the stored
	// rows and each partial end from the movements — and where an end names a DOCUMENT, the recorder's
	// field tuple is compared as an ORDERING, decomposed by the same codec the rows were written
	// through. Three postings sharing one instant are three different answers, and this is what tells
	// them apart.
	ibRegFillArmCut(r, m_reg, m_end, m_begin);

	const ibMaterializeWhen moved = ibMaterializeWhen::InRange;
	std::vector<ibAcctServerFigure> figures;
	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		figures.push_back({ FigureField(resource, ibAcctFigure::TurnoverDr), false, ibMaterializeAgg::Value, moved,
		                    FigureName(resource, ibAcctFigure::TurnoverDr) });
		figures.push_back({ FigureField(resource, ibAcctFigure::TurnoverCr), true,  ibMaterializeAgg::Value, moved,
		                    FigureName(resource, ibAcctFigure::TurnoverCr) });
		// ⭐ …AND WHAT THE CORRESPONDENT MOVED ON THE SAME POSTINGS, where the two sides do not agree on the figure: the
		// resource's other half, summed on the movements of the side the correspondent stands against — the debit side
		// sums the credit half into `CorrTurnoverCr`, the credit side the debit half into `CorrTurnoverDr` (ComputeTurnover).
		if (m_byCorrespondent)
			for (bool corrCredit : { false, true })
				if (const ibValueMetaObjectAttributeBase* half = m_reg->GetFieldSide(corrCredit, resource))
					figures.push_back({ FigureField(resource, corrCredit ? ibAcctFigure::CorrTurnoverCr : ibAcctFigure::CorrTurnoverDr),
					                    /*summed on*/ !corrCredit, ibMaterializeAgg::Value, moved, half->GetName() });
	}

	const ibString innerAlias = alias + ibT("_t");
	std::vector<ibString> keyNames;
	// By kind: read as the slots stand, and re-keyed by the kinds asked (RegroupServerRead). A turnover keeps its
	// turnovers-only breakdowns — only a balance leaves them out.
	const std::shared_ptr<const ibBackendQueryable> readShape = m_kindsDr.empty() ? shared_from_this()
		: m_reg->GetShapeQueryable(m_shape, {}, {}, Fold(), ReadAsSlotsStand(m_reg, m_shape, m_kindsDr, m_read));
	if (readShape == nullptr)
		return nullptr;
	ibQueryRelPtr read = ServerRead(m_reg, readShape, m_shape, r, m_filter, m_kindsDr,
		ServerAccounts(m_reg, shared_from_this(), m_shape, m_accountDr), m_byCorrespondent, figures, innerAlias, keyNames);
	if (read != nullptr && !m_kindsDr.empty()) {
		ibAcctRegroup how;
		how.m_asStand   = readShape;
		how.m_published = shared_from_this();
		how.m_shape     = m_shape;
		how.m_kinds     = m_kindsDr;
		std::vector<ibAcctTakeFigure> takes;
		for (const ibAcctServerFigure& figure : figures)
			takes.push_back({ figure.m_name, figure.m_name, ibAcctTake::AsRead });
		read = RegroupServerRead(m_reg, read, how, takes, keyNames, innerAlias + ibT("_k"));
	}
	if (read == nullptr)
		return nullptr;

	// …and the turnover with no side, which the shape publishes beside the pair: what moved on balance.
	// Left out, a query naming it failed with an unknown column on this road only.
	// …and EMPTY where the row's account keeps no such accounting — which needs the account's row of the
	// chart, joined exactly as the balance reading joins it, and only when some figure depends on it.
	ibQueryRelPtr source = ibSubquery(read, innerAlias);
	const ibString chartAlias = alias + ibT("_a");
	const ibValueMetaObjectChartOfAccounts* chart = m_reg->GetChartOfAccounts();
	const bool judged = AnyFigureKeptByKind(m_reg) && chart != nullptr && chart->GetDataReference() != nullptr
		&& chart->GetQueryable() != nullptr;
	if (judged)
		source = ibJoin(source, ibScan(chart->GetQueryable()->GetQueryTableName(), chartAlias),
			ibRegSameValueIR(account->GetQueryColumn(), innerAlias, chart->GetDataReference()->GetQueryColumn(), chartAlias),
			ibQueryJoinType::Left);
	// …and the correspondent's row of the chart, which judges what the correspondent moved (ReportFiguresAsKept). The
	// row publishes `CorrAccount` under the credit account's own fields (GetShapeQueryable), whichever side it was read on.
	const ibString corrChartAlias = alias + ibT("_ac");
	const bool corrJudged = judged && m_byCorrespondent;
	if (corrJudged)
		source = ibJoin(source, ibScan(chart->GetQueryable()->GetQueryTableName(), corrChartAlias),
			ibRegSameValueIR(m_reg->GetRegisterAccountCr()->GetQueryColumn(), innerAlias, chart->GetDataReference()->GetQueryColumn(), corrChartAlias),
			ibQueryJoinType::Left);
	// No account on the correspondent's side is no row of the chart joined.
	const ibQueryExprPtr noCorrespondent = corrJudged
		? ibIsNull(ibCol(corrChartAlias, ibRegFieldOfRole(chart->GetDataReference()->GetQueryColumn(), ibColumnRole::ReferenceId)))
		: nullptr;
	// …and the breakdown slots to their kinds rows, for a figure kept by breakdown (JoinBreakdownKinds).
	std::vector<ibString> breakdowns;
	if (AnyFigureKeptByBreakdown(m_reg))
		source = JoinBreakdownKinds(m_reg, source, account->GetQueryColumn(), innerAlias,
			SlotKindsOf(m_reg, shared_from_this(), m_shape, /*creditSide*/ false, m_kindsDr, m_read), alias, breakdowns);

	std::vector<ibQueryProjItem> projection;
	for (const ibString& name : keyNames)
		projection.push_back({ ibCol(innerAlias, name), name });
	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const ibQueryExprPtr kept = BothKept(judged ? KindKeptOnServer(m_reg, resource, chartAlias) : nullptr,
			KeptByBreakdownOnServer(m_reg, resource, breakdowns));
		const ibQueryExprPtr turnDr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::TurnoverDr));
		const ibQueryExprPtr turnCr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::TurnoverCr));
		projection.push_back({ FigureWhereKept(kept, turnDr), FigureField(resource, ibAcctFigure::TurnoverDr) });
		projection.push_back({ FigureWhereKept(kept, turnCr), FigureField(resource, ibAcctFigure::TurnoverCr) });
		projection.push_back({ FigureWhereKept(kept, ibBinOp(ibQueryBinOp::Sub, turnDr, turnCr)), FigureField(resource, ibRegFigure::Turnover) });

		// ⭐ What the correspondent moved, judged by the CORRESPONDENT — kept where its account keeps the figure, and where
		// there is no account on that side at all (no row of the chart): then the figure is every correspondent's.
		// Its own breakdown is not this row's, and is not asked (ReportFiguresAsKept, the same two answers).
		if (m_byCorrespondent && m_reg->GetFieldSide(/*creditSide*/ true, resource) != nullptr) {
			ibQueryExprPtr corrKept = corrJudged ? KindKeptOnServer(m_reg, resource, corrChartAlias) : nullptr;
			if (corrKept)
				corrKept = ibBinOp(ibQueryBinOp::Or, corrKept, noCorrespondent);
			const ibQueryExprPtr corrDr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::CorrTurnoverDr));
			const ibQueryExprPtr corrCr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::CorrTurnoverCr));
			projection.push_back({ FigureWhereKept(corrKept, corrDr), FigureField(resource, ibAcctFigure::CorrTurnoverDr) });
			projection.push_back({ FigureWhereKept(corrKept, corrCr), FigureField(resource, ibAcctFigure::CorrTurnoverCr) });
			projection.push_back({ FigureWhereKept(corrKept, ibBinOp(ibQueryBinOp::Sub, corrDr, corrCr)), FigureField(resource, ibRegFigure::CorrTurnover) });
		}
	}
	return ibSubquery(ibProject(source, std::move(projection)), alias);
}

// ============================================================================
//  THE BALANCE, ON THE SERVER — the turnovers folded UP TO a moment, then folded by the ACCOUNT
// ============================================================================
//
// ⭐⭐ THREE FORMS STAND OVER ONE STORED SURFACE, and this is the second of them. What is materialised
// is the TURNOVERS; a balance is that surface summed with one more condition (`UpToTo`), exactly as
// the neighbour reads "what was carried in" with `BeforeFrom` — no join to a second surface, no
// window, one pass.
//
// What is NOT the surface's business is how the two sides fold: active collapses into debit, passive
// into credit, active-passive does not fold at all, and which of the three applies is a declaration
// on the ACCOUNT. On the server that is a JOIN to the chart of accounts and a CASE over its type
// column — built AROUND the materialised read, because `RenderMaterializedRead` hands back a
// RELATION and says so: the caller drops it into a FROM and everything around it (join, outer where,
// paging, RLS) is ordinary SQL. The read spec stays what it is — ONE surface, its two arms, its
// floor and its boundary tuples — and does not grow a second subject.
namespace {

// ⭐ A QUESTION TO THE DATA, NOT TO THE SCHEMA. `FoldOutSummaryOnly` drops a turnovers-only breakdown
// from the balance key and merges the rows that then coincide; on the server that is the read re-keyed
// with a test per slot against the kinds table (RegroupServerRead).
//
// But the flag is DATA: if no kind anywhere is marked turnovers-only, that fold is a no-op and the
// read stays as it is — no re-keying, no test per row. Asking costs one row of one small table, and the
// alternative — re-keying wherever a register declares analytics at all — would pay for it on nearly
// every accounting register over a flag almost nobody sets.
bool AnyTurnoverOnlyKind(const ibValueMetaObjectChartOfAccounts* chart)
{
	if (chart == nullptr)
		return false;
	const ibValueMetaObjectAccountDimensionKindsTable* kinds = chart->GetAccountDimensionKindsTable();
	if (kinds == nullptr)
		return false;
	const ibValueMetaObjectAttributeBase* flag = kinds->GetSummaryOnly();
	const std::shared_ptr<const ibBackendQueryable> rows = kinds->GetQueryable();
	if (flag == nullptr || rows == nullptr)
		return false;

	// ⚠⚠ THIS QUESTION MUST NOT BE ABLE TO BREAK A CALLER, and that is not caution — it is what the
	// question IS. It decides an OPTIMISATION: whether the read may skip the per-row test of the flags,
	// which answers the same numbers when no flag is set. So every failure means "test them", never "the
	// reading failed".
	//
	// The failure that matters is a lock. A relation is built whenever a query is, including while a
	// application is being APPLIED, with a DDL transaction open on another channel. A read issued into
	// that answers with a deadlock, and unguarded it would abort the apply: an optimisation hint killing a
	// restructuring is the wrong thing failing.
	try {
		ibDataQueryBuilder b;
		b.From(rows);
		b.Where(flag->GetQueryColumn(), ibValue(true));
		ibReadPageRequest page;
		page.m_count = 1;   // the existence of ONE such row is the whole answer
		ibDataQueryResult sel = b.Execute(page);
		return sel.Next();
	}
	catch (const ibCoreException&) {
		return true;   // unknown reads as "there is one" — the half that tests every row and loses nothing
	}
}

} // namespace

// ⚠ NOTHING DATA-DEPENDENT IS REMEMBERED HERE. A reading lives as long as whoever holds it — a list, a report —
// and when readings were kept by their arguments, a road remembered on one outlived the flags it was read from: a
// tick cleared on an account and the same report run again stood where it stood before (2026-09-17). The flags are asked of
// the kinds table by the relation itself, per row. Every early return below leaves the RAM road, which answers
// the same numbers.
bool ibAcctBalanceQueryable::CanReadOnServer() const
{

	if (m_reg == nullptr || !m_reg->HasMaterializedViews())
		return false;   // the driver maintains nothing — live aggregation is the only road

	// Both modes — a correspondence register's two surfaces are summed around their reads (SumOfSides).
	// What still belongs to the RAM road on the account arguments is the turnover reading's gate.
	if (!AccountArgumentsReadOnServer(m_accountDr, m_accountCr))
		return false;

	// A BREAKDOWN ASKED FOR BY KIND, and a TURNOVERS-ONLY breakdown leaving the key, are the read re-keyed
	// (RegroupServerRead). The credit kinds belong to a paired row only, which this reading does not publish.
	if (!m_kindsCr.empty())
		return false;

	// A CONDITION may name an ACCOUNT DIMENSION, and that half is a question about the SLOTS, built
	// per pass. The dimension half (m_filter) is already a predicate and rides the spec.
	if (!m_condition.IsEmpty())
		return false;

	// The fold by account type is a join to the chart, so the chart has to be there and readable.
	const ibValueMetaObjectChartOfAccounts* chart = m_reg->GetChartOfAccounts();
	if (chart == nullptr || chart->GetAccountType() == nullptr || chart->GetDataReference() == nullptr
	    || chart->GetQueryable() == nullptr)
		return false;
	return true;
}

ibQueryRelPtr ibAcctBalanceQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;

	const ibValueMetaObjectAttributeBase*   period  = m_reg->GetRegisterPeriod();
	const ibValueMetaObjectAttributeBase*   account = m_reg->GetRegisterAccount();
	const ibValueMetaObjectChartOfAccounts* chart   = m_reg->GetChartOfAccounts();
	if (period == nullptr || account == nullptr || chart == nullptr)
		return nullptr;

	const std::shared_ptr<const ibBackendQueryable> chartRows = chart->GetQueryable();
	if (chartRows == nullptr)
		return nullptr;

	ibMaterializeReadSpec r;
	r.m_periodColumn = ibRegValueField(period);
	r.m_to           = m_bound.m_date;   // a balance is open-ended below: everything up to the moment
	r.m_dropZeroRows = true;

	// THE CUT. Whole grains come from the stored rows and the partial end from the movements — and
	// where the moment names a DOCUMENT, the recorder's field tuple is compared as an ORDERING. A
	// balance is open-ended below, so there is no lower boundary to pass.
	ibRegFillArmCut(r, m_reg, m_bound, ibRegBound());

	// ⭐ SUMMED `UpToTo` — the one difference from the turnover reading, and the whole of what makes
	// this a balance. EVERY figure has a balance, and a split one keeps it per side — the stored surface
	// already holds the two sides apart (`…TurnoverDr` / `…TurnoverCr` are what the trigger accumulated).
	//
	// The key is the breakdown grain's (ServerKeys), which is also what makes the fold below per SET OF
	// ANALYTICS, as its note says and as the RAM road folds.
	std::vector<ibAcctServerFigure> figures;
	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		figures.push_back({ FigureField(resource, ibAcctFigure::BalanceDr), false, ibMaterializeAgg::Value,
		                    ibMaterializeWhen::UpToTo, FigureName(resource, ibAcctFigure::TurnoverDr) });
		figures.push_back({ FigureField(resource, ibAcctFigure::BalanceCr), true,  ibMaterializeAgg::Value,
		                    ibMaterializeWhen::UpToTo, FigureName(resource, ibAcctFigure::TurnoverCr) });
	}
	if (figures.empty())
		return nullptr;   // nothing to report on this road; the RAM reading says the same, in rows

	const ibString innerAlias = alias + ibT("_t");
	const ibString chartAlias = alias + ibT("_a");

	std::vector<ibString> keyNames;
	// By kind, or with a turnovers-only breakdown leaving the balance key: read as the slots stand and re-keyed
	// (RegroupServerRead).
	const bool turnoversOnly = AnyTurnoverOnlyKind(chart);
	const bool rekeys = !m_kindsDr.empty() || turnoversOnly;
	// ⭐ AN EXPANDED PAIR OVER ROWS ACROSS SEVERAL KEYS is split below them: the read is keyed by the whole key of the
	// balance, whatever of it the query reads, and summed to the query's rows once split (SplitServerRead).
	const bool split = ReadsExpandedAcrossKeys(m_reg, m_shape, m_kindsDr, m_read);
	const ibQueryReadColumns keyed = split ? ibQueryReadColumns() : m_read;
	const std::shared_ptr<const ibBackendQueryable> keyShape = split
		? m_reg->GetShapeQueryable(m_shape, m_kindsDr, {}, Fold(), keyed) : shared_from_this();
	const std::shared_ptr<const ibBackendQueryable> readShape = rekeys
		? m_reg->GetShapeQueryable(m_shape, {}, {}, Fold(), ReadAsSlotsStand(m_reg, m_shape, m_kindsDr, keyed)) : keyShape;
	if (readShape == nullptr || keyShape == nullptr)
		return nullptr;
	ibQueryRelPtr read = ServerRead(m_reg, readShape, m_shape, r, m_filter, m_kindsDr,
		ServerAccounts(m_reg, shared_from_this(), m_shape, m_accountDr), /*byCorrespondent*/ false, figures, innerAlias, keyNames);
	if (read != nullptr && rekeys) {
		ibAcctRegroup how;
		how.m_asStand           = readShape;
		how.m_published         = keyShape;
		how.m_shape             = m_shape;
		how.m_kinds             = m_kindsDr;
		how.m_foldTurnoversOnly = turnoversOnly;
		std::vector<ibAcctTakeFigure> takes;
		for (const ibAcctServerFigure& figure : figures)
			takes.push_back({ figure.m_name, figure.m_name, ibAcctTake::AsRead });
		read = RegroupServerRead(m_reg, read, how, takes, keyNames, innerAlias + ibT("_k"));
	}
	if (read == nullptr)
		return nullptr;
	if (split) {
		std::vector<ibString> figureNames;
		for (const ibAcctServerFigure& figure : figures)
			figureNames.push_back(figure.m_name);
		read = SplitServerRead(m_reg, shared_from_this(), m_shape, read, std::move(figureNames), {}, keyNames, innerAlias + ibT("_x"));
	}

	// ⭐⭐ THE JOIN'S `ON` IS NOT SPELLED, IT IS ASKED FOR — both sides through the SAME function, so
	// the equality holds by construction rather than because two suffixes happened to match. Writing
	// `_RRRef` here by hand would be a comparison that compiles, joins nothing, and reports an empty
	// balance that looks exactly like "no movements".
	//
	// LEFT, not inner: an account row that is missing (a chart edited under a posted register) must
	// not make its figures disappear. The CASE below then falls through to "do not fold", which is the
	// answer that loses nothing.
	//
	// 🛑 THE WHOLE REFERENCE, NOT ITS FIRST VALUE FIELD. `ibRegValueField` of a reference is `_RTRef` —
	// the TABLE code, the same on every account of the chart — so `_RTRef = _RTRef` joined each row to
	// every account there is: the one-sided trial balance came back multiplied by the size of the chart
	// (13 accounts, 45 500 read as 591 500), and the fold picked a type per copy (2026-09-16).
	ibQueryExprPtr on = ibRegSameValueIR(account->GetQueryColumn(), innerAlias,
		chart->GetDataReference()->GetQueryColumn(), chartAlias);

	ibQueryRelPtr joined = ibJoin(ibSubquery(read, innerAlias),
		ibScan(chartRows->GetQueryTableName(), chartAlias), on, ibQueryJoinType::Left);

	// …and each breakdown slot to its account's kinds row, for a figure kept by breakdown (JoinBreakdownKinds).
	std::vector<ibString> breakdowns;
	if (AnyFigureKeptByBreakdown(m_reg))
		joined = JoinBreakdownKinds(m_reg, joined, account->GetQueryColumn(), innerAlias,
			SlotKindsOf(m_reg, shared_from_this(), m_shape, /*creditSide*/ false, m_kindsDr, m_read), alias, breakdowns);

	// ⭐⭐ THE FOLD, AS A CASE OVER WHAT THE ACCOUNT DECLARES — the same rule the RAM reading applies
	// row by row (FoldSideByAccountType), said once to the server (FoldedPairOnServer):
	//
	//   active         a credit entry REDUCED the debit balance   ->  Dr - Cr , 0
	//   passive        the mirror                                 ->  0 , Cr - Dr
	//   active-passive onto the side its net stands on where the row stands on one set of the account's
	//                  analytics (the slots as they stand, or kinds asked covering every kind it keeps a
	//                  balance along — JoinFullAnalytics), so one counterparty that was shipped 100 and
	//                  paid 60 owes 40; a receivable and a payable of two DIFFERENT counterparties are two
	//                  rows and are never netted
	std::vector<ibQueryProjItem> projection;
	for (const ibString& name : keyNames)
		projection.push_back({ ibCol(innerAlias, name), name });

	const ibQueryExprPtr accountType = ibCol(chartAlias, ibRegValueField(chart->GetAccountType()));
	ibQueryExprPtr apFolds;
	joined = JoinFullAnalytics(m_reg, joined, m_kindsDr, innerAlias, account->GetQueryColumn(), alias + ibT("_fa"), apFolds);

	// ⭐ A ZERO BALANCE IS NO ROW, judged on the FOLDED pair, as the balance and turnovers judge theirs. The read above
	// drops a key whose sides both sum to zero, but a key debited and credited alike keeps two sides that fold to
	// nothing, and it came back as a row of zeros (#711).
	ibQueryExprPtr anyFigure;
	const auto nonZero = [&anyFigure](const ibQueryExprPtr& figure) { anyFigure = OrNonZero(anyFigure, figure); };

	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const ibQueryExprPtr grossDr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::BalanceDr));
		const ibQueryExprPtr grossCr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::BalanceCr));
		// …and each of them EMPTY where the account keeps no such accounting, or not by a breakdown of the row
		// (ReportFiguresAsKept).
		const ibQueryExprPtr kept = BothKept(KindKeptOnServer(m_reg, resource, chartAlias),
			KeptByBreakdownOnServer(m_reg, resource, breakdowns));

		// ⭐ THE GROSS PAIR IS WHAT THE INNER READ ALREADY HOLDS — the sums of each side, before this
		// projection folds them. Published beside the folded pair, so a reader can check a balance
		// against what the two sides actually carry without asking the movements again.
		projection.push_back({ FigureWhereKept(kept, grossDr), FigureField(resource, ibAcctFigure::GrossBalanceDr) });
		projection.push_back({ FigureWhereKept(kept, grossCr), FigureField(resource, ibAcctFigure::GrossBalanceCr) });

		const auto folded = FoldedPairOnServer(accountType, grossDr, grossCr, apFolds);
		projection.push_back({ FigureWhereKept(kept, folded.first),  FigureField(resource, ibAcctFigure::BalanceDr) });
		projection.push_back({ FigureWhereKept(kept, folded.second), FigureField(resource, ibAcctFigure::BalanceCr) });

		// …and the sideless net, from the folded pair: one number, signed, on whichever side it stands.
		const ibQueryExprPtr balance = ibBinOp(ibQueryBinOp::Sub, folded.first, folded.second);
		projection.push_back({ FigureWhereKept(kept, balance), FigureField(resource, ibRegFigure::Balance) });

		// …and the expanded pair: the split of that number where the row is one key, the sum of its keys' where it is not.
		const ibString expandedDr = FigureField(resource, ibAcctFigure::ExpandedBalanceDr), expandedCr = FigureField(resource, ibAcctFigure::ExpandedBalanceCr);
		const auto expanded = split ? std::pair(ibCol(innerAlias, expandedDr), ibCol(innerAlias, expandedCr)) : ExpandedPairOnServer(balance);
		projection.push_back({ FigureWhereKept(kept, expanded.first),  expandedDr });
		projection.push_back({ FigureWhereKept(kept, expanded.second), expandedCr });
		nonZero(folded.first);
		nonZero(folded.second);
		if (split) {   // keys that net to nothing are still a row where the pair is read
			nonZero(expanded.first);
			nonZero(expanded.second);
		}
	}

	const ibQueryRelPtr folded = anyFigure ? ibFilter(joined, anyFigure) : joined;
	return ibSubquery(ibProject(folded, std::move(projection)), alias);
}

// ⭐ THE GATE IS SHORT HERE, AND THAT IS THE POINT. This reading never stood on the stored surface, so
// none of the questions the other gates ask — is the driver materialising, is the grain fine enough,
// was a breakdown asked for by kind — applies to it. It groups the movements, which are always there
// and always carry every column it names. What CAN say no is the door itself: a source that cannot be
// composed with (a policy on the query, a provider with no relation to give) answers null, and the
// RAM ending takes over with the same numbers.
bool ibAcctDrCrTurnoverQueryable::CanReadOnServer() const
{
	return m_reg != nullptr && m_reg->IsCorrespondence();
}

ibQueryRelPtr ibAcctDrCrTurnoverQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;
	// Wrapped under the alias here, as every other reading wraps itself — see ibAcctRecordsQueryable.
	const ibQueryRelPtr rel = m_reg->BuildDrCrTurnoverRelation(m_begin, m_end, m_accountDr, m_accountCr,
		m_kindsDr, m_kindsCr, m_filter, m_fold, m_condition, m_read);
	return rel != nullptr ? ibSubquery(rel, alias) : nullptr;
}

ibQueryRamTable ibAcctDrCrTurnoverQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	ibQueryRamTable table = m_reg->ComputeDrCrTurnover(m_begin, m_end, m_accountDr, m_accountCr, m_kindsDr, m_kindsCr, m_filter, m_fold,
		m_condition, m_read);
	m_reg->ReportFiguresAsKept(table, m_shape, m_kindsDr, m_kindsCr);
	return table;
}

// ============================================================================
//  BALANCE AND TURNOVERS, ON THE SERVER — one surface, read three ways at once
// ============================================================================
//
// ⭐⭐ THE SYMBIOSIS IN ONE PASS: what was carried IN (`BeforeFrom`), what MOVED (`InRange`), what
// REMAINS (`UpToTo`). Three different conditions over the same scan, which is why this needs no join
// between them and no window — and why a key carried in with a balance but untouched inside the
// interval still reports. The neighbour does exactly this
// (`ibBalanceAndTurnoverQueryable::GetSourceRelation`); what this adds is the accounting fold.
//
// ⚠ AND THE FOLD APPLIES TO THE BALANCES ONLY. Opening and closing are folded by the account's
// declared type; the TURNOVERS are not, and must not be — a debit turnover and a credit turnover are
// two things that happened, and netting them would report neither. The RAM reading folds exactly
// these two pairs (`foldPair(Opening…)`, `foldPair(Closing…)`) and leaves the movement figures alone.
bool ibAcctBalanceAndTurnoverQueryable::CanReadOnServer() const
{
	// Asked afresh every time — see the balance reading's gate.

	if (m_reg == nullptr || !m_reg->HasMaterializedViews())
		return false;
	if (!AccountArgumentsReadOnServer(m_accountDr, m_accountCr))
		return false;               // see the turnover reading's gate
	if (!m_kindsCr.empty())
		return false;               // the credit kinds belong to a paired row, which this reading does not publish
	if (!m_condition.IsEmpty())
		return false;               // its slot half is built per side

	// RECORDER / LINE: no fold discards them now — each movement opens where the one before it closed, a window along
	// the movements (ibRegRunningMovements, read by PeriodisedOnServer as a calendar is, #646).
	if (m_fold.FromMovements()) {
		// The boundary rows of the interval are the live path's to make (ComputeBalanceAndTurnover).
		if (m_fill == eTurnoverMovementsAndBoundaries)
			return false;
		// …and so is a split across several keys: a key has no row at a document that did not move it, and stands
		// there all the same (ExpandBalanceByKeys).
		if (ReadsExpandedAcrossKeys(m_reg, m_shape, m_kindsDr, m_read))
			return false;
		// The rows standing on a turnovers-only breakdown are laid under the run with the period and no recorder, so
		// such a chart keeps the live path here.
		if (AnyTurnoverOnlyKind(m_reg->GetChartOfAccounts()))
			return false;
		if (!ibCanPushWindow(db_query))
			return false;   // no windows on this driver — the RAM road answers exactly as before
	}

	// ⚠⚠ A PERIODICITY USED TO CLOSE THIS ROAD, and the reason was arithmetic rather than effort. The
	// spec kept the period OUT of the key — one row per key for the whole interval — which is what
	// makes `BeforeFrom` and `UpToTo` mean "before the interval" and "through its end". Ask for rows
	// PER MONTH and each row's opening balance has to be measured against ITS OWN month: a running sum
	// over the periods, not a conditional one over the interval. Answered by the same spec it would
	// have repeated the interval's opening balance on every row — plausible, and wrong on every row
	// but the first.
	//
	// Since 2026-08-20 the spec HAS that arithmetic (ibMaterializeGrain + the running forms), so the
	// road is open wherever the engine can rank. Two conditions still close it:
	if (m_fold.HasPeriod()) {
		// ⭐ AN EMPTY PERIOD IS STILL A PERIOD, and no window invents a row that the surface does not
		// have: a month with a balance and no movement is a row with zero turnovers (Max, 2026-09-16).
		// The server read therefore stands on a CALENDAR of the interval's periods, joined to every key
		// (PeriodisedOnServer) — which needs calendar periods, an interval with both ends, a driver that
		// can rank, and a calendar short enough to be spelled into a statement. Anything else is the live
		// path's, which builds the periods itself.
		if (!m_fold.IsCalendar() || m_begin.m_date.GetType() != TYPE_DATE || m_end.m_date.GetType() != TYPE_DATE)
			return false;
		// …and a calendar unit no finer than the grain: a finer one is no projection of the surface (see the
		// turnover reading's gate), and the RAM road reads its turnovers off the movements and its opening as the
		// balance reading cuts it (ComputeBalanceAndTurnover).
		if (ibRegFinerThanStored(m_reg, m_fold))
			return false;
		if (ibRegCalendarOf(m_begin.m_date, m_end.m_date, m_fold.m_unit).empty())
			return false;
		if (!ibCanPushWindow(db_query))
			return false;   // no windows on this driver — the RAM road answers exactly as before
	}

	const ibValueMetaObjectChartOfAccounts* chart = m_reg->GetChartOfAccounts();
	if (chart == nullptr || chart->GetAccountType() == nullptr || chart->GetDataReference() == nullptr
	    || chart->GetQueryable() == nullptr)
		return false;
	return true;
}

ibQueryRelPtr ibAcctBalanceAndTurnoverQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;

	// Per period: every period of the interval for every key — a calendar, see PeriodisedOnServer; per movement, the
	// same reads run along the movements.
	if (m_fold.HasPeriod() || m_fold.FromMovements()) {
		const ibQueryRelPtr periodised = PeriodisedOnServer(m_reg, shared_from_this(), m_shape, m_begin, m_end, m_fold,
			m_filter, m_accountDr, m_kindsDr, m_read, AnyTurnoverOnlyKind(m_reg->GetChartOfAccounts()), alias + ibT("_t"));
		return periodised != nullptr ? ibSubquery(periodised, alias) : nullptr;
	}

	const ibValueMetaObjectAttributeBase*   period  = m_reg->GetRegisterPeriod();
	const ibValueMetaObjectAttributeBase*   account = m_reg->GetRegisterAccount();
	const ibValueMetaObjectChartOfAccounts* chart   = m_reg->GetChartOfAccounts();
	if (period == nullptr || account == nullptr || chart == nullptr)
		return nullptr;

	const std::shared_ptr<const ibBackendQueryable> chartRows = chart->GetQueryable();
	if (chartRows == nullptr)
		return nullptr;

	ibMaterializeReadSpec r;
	r.m_periodColumn = ibRegValueField(period);
	r.m_from         = m_begin.m_date;
	r.m_to           = m_end.m_date;
	r.m_dropZeroRows = true;   // and here the balances count as figures too, so a key carried in reports

	// PER PERIOD — the same shape the accumulation register's reading takes, because it is the same
	// question asked of the same kind of surface. The period joins the key, and the balances become
	// running forms over the period sums; the gate above has already established that this engine
	// can rank and that no empty periods were asked for.
	const bool periodised = m_fold.HasPeriod();
	if (periodised) {
		r.m_grain      = m_fold.IsCalendar() ? ibMaterializeGrain::Calendar : ibMaterializeGrain::StoredPeriod;
		r.m_periodUnit = m_fold.m_unit;
		r.m_fromGrain  = (r.m_from.GetType() == TYPE_DATE && m_fold.IsCalendar())
			? ibValue(r.m_from.GetDate().BeginOfPeriod(m_fold.m_unit))
			: r.m_from;
	}

	// EITHER END MAY REACH BELOW THE GRAIN — "between this document and that one" is the question, and
	// both ends of it name a moment. Whole days come from the stored rows, each partial end from the
	// movements.
	ibRegFillArmCut(r, m_reg, m_end, m_begin);

	std::vector<ibAcctServerFigure> figures;
	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		const ibString fromDr = FigureName(resource, ibAcctFigure::TurnoverDr);
		const ibString fromCr = FigureName(resource, ibAcctFigure::TurnoverCr);

		// The turnover half is reported for EVERY resource — what moved in the interval, periodised or
		// not. Grouped by the period it looks redundant, and it is not: the read carries the history the
		// balances are made of, and a period's turnover summed over all of it would count the part of
		// its first period that lies before the interval (see RenderMaterializedRead, `readsHistory`).
		const ibMaterializeWhen movedWhen = ibMaterializeWhen::InRange;
		figures.push_back({ FigureField(resource, ibAcctFigure::TurnoverDr), false, ibMaterializeAgg::Value, movedWhen, fromDr });
		figures.push_back({ FigureField(resource, ibAcctFigure::TurnoverCr), true,  ibMaterializeAgg::Value, movedWhen, fromCr });

		// …and the balance halves for every figure: a split one keeps its balance per side, which is
		// what these two columns are.
		// ⭐ THE TWO SIDES ACCUMULATE INDEPENDENTLY, and each is a running form of its own — a debit
		// balance is the debit turnovers carried forward, a credit balance the credit ones. The fold
		// by account type happens ABOVE this read (the CASE over the chart's AccountType), so what is
		// asked for here is the pair, not the difference.
		const ibMaterializeAgg opening = periodised ? ibMaterializeAgg::RunningSumExcludingCurrent : ibMaterializeAgg::Value;
		const ibMaterializeAgg closing = periodised ? ibMaterializeAgg::RunningSum                 : ibMaterializeAgg::Value;
		const ibMaterializeWhen openWhen  = periodised ? ibMaterializeWhen::Always : ibMaterializeWhen::BeforeFrom;
		const ibMaterializeWhen closeWhen = periodised ? ibMaterializeWhen::Always : ibMaterializeWhen::UpToTo;

		figures.push_back({ FigureField(resource, ibAcctFigure::OpeningBalanceDr), false, opening, openWhen,  fromDr });
		figures.push_back({ FigureField(resource, ibAcctFigure::OpeningBalanceCr), true,  opening, openWhen,  fromCr });
		figures.push_back({ FigureField(resource, ibAcctFigure::ClosingBalanceDr), false, closing, closeWhen, fromDr });
		figures.push_back({ FigureField(resource, ibAcctFigure::ClosingBalanceCr), true,  closing, closeWhen, fromCr });
	}
	if (figures.empty())
		return nullptr;

	const ibString innerAlias = alias + ibT("_t");
	const ibString chartAlias = alias + ibT("_a");

	// Both sides of a correspondence register, summed by the key — see the balance reading. The period
	// is among the key's names when the read is cut into periods (the read groups by it, and the answer
	// has to say WHICH period).
	std::vector<ibString> keyNames;
	// By kind, or with turnovers-only breakdowns, read as the slots stand and re-keyed (RegroupServerRead) — the
	// latter as two arms, the balances by their key and the turnovers along such a breakdown by it
	// (BalanceAndTurnoverArms).
	const bool turnoversOnly = AnyTurnoverOnlyKind(chart);
	const bool rekeys = !m_kindsDr.empty() || turnoversOnly;
	// Keyed by the whole key where the balance is split below the query's rows — see the balance reading.
	const bool split = ReadsExpandedAcrossKeys(m_reg, m_shape, m_kindsDr, m_read);
	const ibQueryReadColumns keyed = split ? ibQueryReadColumns() : m_read;
	const std::shared_ptr<const ibBackendQueryable> keyShape = split
		? m_reg->GetShapeQueryable(m_shape, m_kindsDr, {}, Fold(), keyed) : shared_from_this();
	const std::shared_ptr<const ibBackendQueryable> readShape = rekeys
		? m_reg->GetShapeQueryable(m_shape, {}, {}, Fold(), ReadAsSlotsStand(m_reg, m_shape, m_kindsDr, keyed)) : keyShape;
	if (readShape == nullptr || keyShape == nullptr)
		return nullptr;
	ibQueryRelPtr read = ServerRead(m_reg, readShape, m_shape, r, m_filter, m_kindsDr,
		ServerAccounts(m_reg, shared_from_this(), m_shape, m_accountDr), /*byCorrespondent*/ false, figures, innerAlias, keyNames);
	if (read != nullptr && rekeys) {
		ibAcctRegroup how;
		how.m_asStand   = readShape;
		how.m_published = keyShape;
		how.m_reported  = shared_from_this();
		how.m_shape     = m_shape;
		how.m_kinds     = m_kindsDr;
		std::vector<ibAcctTakeFigure> balanceArm, turnoverArm;
		for (const ibAcctServerFigure& figure : figures) {
			const bool moved = figure.m_when == ibMaterializeWhen::InRange;
			balanceArm.push_back({ figure.m_name, figure.m_name,
				moved && turnoversOnly ? ibAcctTake::UnlessTurnoversOnly : ibAcctTake::AsRead });
			turnoverArm.push_back({ figure.m_name, figure.m_name, moved ? ibAcctTake::AsRead : ibAcctTake::Zero });
		}
		read = turnoversOnly
			? BalanceAndTurnoverArms(m_reg, read, how, balanceArm, turnoverArm, keyNames, innerAlias + ibT("_k"))
			: RegroupServerRead(m_reg, read, how, balanceArm, keyNames, innerAlias + ibT("_k"));
	}
	if (read == nullptr)
		return nullptr;
	if (split) {
		std::vector<ibString> figureNames, beside;
		for (const ibAcctServerFigure& figure : figures)
			figureNames.push_back(figure.m_name);
		if (turnoversOnly)
			beside.push_back(StandsOnTurnoversOnlyName());
		read = SplitServerRead(m_reg, shared_from_this(), m_shape, read, std::move(figureNames), beside, keyNames, innerAlias + ibT("_x"));
	}
	const ibQueryExprPtr keepsBalance = turnoversOnly
		? ibBinOp(ibQueryBinOp::Eq, ibCol(innerAlias, StandsOnTurnoversOnlyName()), ibCast(ibConst(ibValue(0)), ibTypeInteger())) : nullptr;

	// The join, and the reason it is LEFT and compares the WHOLE reference, are the balance reading's.
	ibQueryExprPtr on = ibRegSameValueIR(account->GetQueryColumn(), innerAlias,
		chart->GetDataReference()->GetQueryColumn(), chartAlias);

	ibQueryRelPtr joined = ibJoin(ibSubquery(read, innerAlias),
		ibScan(chartRows->GetQueryTableName(), chartAlias), on, ibQueryJoinType::Left);
	std::vector<ibString> breakdowns;   // …and the breakdown slots to their kinds rows — the balance reading's
	if (AnyFigureKeptByBreakdown(m_reg))
		joined = JoinBreakdownKinds(m_reg, joined, account->GetQueryColumn(), innerAlias,
			SlotKindsOf(m_reg, shared_from_this(), m_shape, /*creditSide*/ false, m_kindsDr, m_read), alias, breakdowns);

	std::vector<ibQueryProjItem> projection;
	for (const ibString& name : keyNames)
		projection.push_back({ ibCol(innerAlias, name), name });

	// ⭐ A KEY WITH NO BALANCE AT EITHER EDGE AND NO TURNOVER BETWEEN is no row, judged on the folded pairs as by a period
	// (PeriodisedOnServer) and as in memory. The read above drops a key whose sides all sum to zero; one settled before
	// the interval keeps two sides that fold to nothing, and a trial balance by analytics carried a line of zeros for
	// each (167 of them on the demo ledger, 2026-12-26).
	ibQueryExprPtr anyFigure;
	const auto nonZero = [&anyFigure](const ibQueryExprPtr& figure) { anyFigure = OrNonZero(anyFigure, figure); };

	// The turnovers pass through UNFOLDED — see the note above the gate — and carry their sideless
	// reading with them: what moved on balance.
	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		// …each of them EMPTY where the account keeps no such accounting, or not by a breakdown of the row.
		const ibQueryExprPtr kept = BothKept(KindKeptOnServer(m_reg, resource, chartAlias),
			KeptByBreakdownOnServer(m_reg, resource, breakdowns));
		const ibQueryExprPtr turnDr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::TurnoverDr));
		const ibQueryExprPtr turnCr = ibCol(innerAlias, FigureField(resource, ibAcctFigure::TurnoverCr));
		projection.push_back({ FigureWhereKept(kept, turnDr), FigureField(resource, ibAcctFigure::TurnoverDr) });
		projection.push_back({ FigureWhereKept(kept, turnCr), FigureField(resource, ibAcctFigure::TurnoverCr) });
		projection.push_back({ FigureWhereKept(kept, ibBinOp(ibQueryBinOp::Sub, turnDr, turnCr)), FigureField(resource, ibRegFigure::Turnover) });
		nonZero(turnDr);
		nonZero(turnCr);
	}

	const ibQueryExprPtr accountType = ibCol(chartAlias, ibRegValueField(chart->GetAccountType()));
	ibQueryExprPtr apFolds;
	joined = JoinFullAnalytics(m_reg, joined, m_kindsDr, innerAlias, account->GetQueryColumn(), alias + ibT("_fa"), apFolds);
	// ⭐ THREE READINGS OF ONE MOMENT, projected together: the GROSS pair as the inner read holds it,
	// the folded pair, and the sideless net taken from the folded one — the same three the RAM road
	// fills, so a reading answers the same whichever road it took.
	// …and the expanded pair: the split of the net where the row is one key, the sum of its keys' where it is not.
	const auto foldPair = [&](const ibQueryExprPtr& kept, const ibString& debitName, const ibString& creditName,
		const ibString& grossDebitName, const ibString& grossCreditName, const ibString& netName,
		const ibString& expandedDebitName, const ibString& expandedCreditName) {
		const ibQueryExprPtr grossDr = ibCol(innerAlias, debitName);
		const ibQueryExprPtr grossCr = ibCol(innerAlias, creditName);
		projection.push_back({ FigureWhereKept(kept, grossDr), grossDebitName });
		projection.push_back({ FigureWhereKept(kept, grossCr), grossCreditName });
		const auto folded = FoldedPairOnServer(accountType, grossDr, grossCr, apFolds);
		const ibQueryExprPtr balance = ibBinOp(ibQueryBinOp::Sub, folded.first, folded.second);
		const auto expanded = split ? std::pair(ibCol(innerAlias, expandedDebitName), ibCol(innerAlias, expandedCreditName)) : ExpandedPairOnServer(balance);
		projection.push_back({ FigureWhereKept(kept, folded.first),  debitName });
		projection.push_back({ FigureWhereKept(kept, folded.second), creditName });
		projection.push_back({ FigureWhereKept(kept, balance), netName });
		projection.push_back({ FigureWhereKept(kept, expanded.first),  expandedDebitName });
		projection.push_back({ FigureWhereKept(kept, expanded.second), expandedCreditName });
		nonZero(folded.first);
		nonZero(folded.second);
		if (split) {   // keys that net to nothing are still a row where the pair is read
			nonZero(expanded.first);
			nonZero(expanded.second);
		}
	};

	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		// …and none on a row standing on a turnovers-only breakdown: empty, not zero.
		const ibQueryExprPtr kept = BothKept(BothKept(KindKeptOnServer(m_reg, resource, chartAlias),
			KeptByBreakdownOnServer(m_reg, resource, breakdowns)), keepsBalance);
		foldPair(kept, FigureField(resource, ibAcctFigure::OpeningBalanceDr), FigureField(resource, ibAcctFigure::OpeningBalanceCr),
			FigureField(resource, ibAcctFigure::OpeningGrossBalanceDr), FigureField(resource, ibAcctFigure::OpeningGrossBalanceCr),
			FigureField(resource, ibRegFigure::OpeningBalance),
			FigureField(resource, ibAcctFigure::OpeningExpandedBalanceDr), FigureField(resource, ibAcctFigure::OpeningExpandedBalanceCr));
		foldPair(kept, FigureField(resource, ibAcctFigure::ClosingBalanceDr), FigureField(resource, ibAcctFigure::ClosingBalanceCr),
			FigureField(resource, ibAcctFigure::ClosingGrossBalanceDr), FigureField(resource, ibAcctFigure::ClosingGrossBalanceCr),
			FigureField(resource, ibRegFigure::ClosingBalance),
			FigureField(resource, ibAcctFigure::ClosingExpandedBalanceDr), FigureField(resource, ibAcctFigure::ClosingExpandedBalanceCr));
	}

	return ibSubquery(ibProject(anyFigure ? ibFilter(joined, anyFigure) : joined, std::move(projection)), alias);
}

ibQueryRamTable ibAcctBalanceAndTurnoverQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	ibQueryRamTable table = m_reg->ComputeBalanceAndTurnover(m_begin, m_end, m_accountDr, m_accountCr,
	                                                         m_kindsDr, m_kindsCr, m_filter, m_fold, m_fill, m_condition, m_read);
	m_reg->ReportFiguresAsKept(table, m_shape, m_kindsDr, m_kindsCr);
	return table;
}

ibQueryRelPtr ibAcctRecordsQueryable::GetSourceRelation(const ibString& alias) const
{
	if (!CanReadOnServer())
		return nullptr;
	// ⚠ WRAPPED UNDER THE ALIAS HERE, as every other reading wraps itself. The comment that stood here said
	// the provider does it; the road a dot-walk takes does not — it joins the target tables onto what comes
	// back and qualifies by the alias, so `R.Account.Code` rendered `FROM AccountingRegister1408 LEFT JOIN …
	// ON (AccountingRegister1408_T_4.fld1414_RRRef = …)` and Firebird refused the alias (-206, 2026-09-16).
	const ibQueryRelPtr rel = m_reg->BuildRecordsRelation(m_begin, m_end, m_kindsDr, m_kindsCr, m_filter, m_condition);
	return rel != nullptr ? ibSubquery(rel, alias) : nullptr;
}

ibQueryRamTable ibAcctRecordsQueryable::ComputeRows(const std::vector<ibQueryCondition>& /*extra*/) const
{
	return m_reg->ComputeRecords(m_begin, m_end, m_kindsDr, m_kindsCr, m_filter, m_condition);
}

// ============================================================================
// The descriptor — one class, five tables
// ============================================================================

// ⭐⭐ THE CONDITIONS OF A CALL ARE WRITTEN IN THE NAMES THE TABLE IS SELECTED BY (Max, 2026-09-16:
// "the conditions must be written in the names the table is selected by"). A balance is selected as `Account`,
// `AccountDimension1`, `Currency`; the matrix as `AccountDr`, `AccountCr`, `CurrencyDr`, `CurrencyCr` — and
// its conditions say the same. They were resolved against the MOVEMENTS, so a balance took `AccountDr` in
// its account condition while publishing `Account`: one account, two names in one call.
//
// The scope is the table's own SHAPE and nothing else: a column the table is not selected by is not
// invented for its conditions (Max: "you can't make up a debit column out of thin air when your selection
// is by account"). The readings compare an account condition by the account's id (ScopeFromAccountCondition), so
// the shape's `Account` and the movements' own column are the same account to them — and a turnover's
// `CorrAccount`, published under the credit account's id, is the credit account to them.
class ibAcctConditionScope : public ibBackendQueryable
{
public:
	ibAcctConditionScope(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape)
		: m_reg(reg), m_shape(shape) {}

	std::shared_ptr<const ibBackendQueryable> Shape() const {
		ibRegFold fold;
		if (m_shape == ibAcctShape::Records)
			fold.m_kind = ibRegGranularity::Record;
		return m_reg->GetShapeQueryable(m_shape, {}, {}, fold);
	}

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override {
		const std::shared_ptr<const ibBackendQueryable> shape = Shape();
		return shape != nullptr ? shape->GetQueryColumns() : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();
	}
	bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const override {
		return col != nullptr && ResolveColumnByName(col->GetName()) == col;
	}
	ibBackendQueryProvider& GetProvider() const override {
		const std::shared_ptr<const ibBackendQueryable> shape = Shape();
		return shape != nullptr ? shape->GetProvider() : ibBackendQueryable::GetProvider();
	}
	ibString GetQueryTableName() const override {
		const std::shared_ptr<const ibBackendQueryable> shape = Shape();
		return shape != nullptr ? shape->GetQueryTableName() : ibString();
	}
	const ibMetaData* GetMetaData() const override { return m_reg->GetMetaData(); }

private:
	const ibValueMetaObjectAccountingRegister* m_reg;
	ibAcctShape                                m_shape;
};

ibAcctSourceDescriptor::ibAcctSourceDescriptor(ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape)
	: m_reg(reg), m_shape(shape),
	  m_conditionScope(reg != nullptr ? std::make_shared<ibAcctConditionScope>(reg, shape) : nullptr)
{
}

ibAcctSourceDescriptor::~ibAcctSourceDescriptor() = default;

ibString ibAcctSourceDescriptor::GetNamespace() const
{
	return ibValue::GetNameObjectFromId(m_reg->GetClassType());
}

namespace {

// The word a reading is addressed by. `RecordsWithAccountDimensions` is long on purpose: it is the
// movements table WITH the slots widened, and a shorter name would collide with the register itself,
// which is already addressable and means something different.
ibString ShapeWord(ibAcctShape shape)
{
	switch (shape) {
	case ibAcctShape::Balance:             return ibT("Balance");
	case ibAcctShape::Turnovers:           return ibT("Turnovers");
	case ibAcctShape::DrCrTurnovers:       return ibT("DrCrTurnovers");
	case ibAcctShape::BalanceAndTurnovers: return ibT("BalanceAndTurnovers");
	case ibAcctShape::Records:             return ibT("RecordsWithAccountDimensions");
	}
	return ibEmptyString;
}

// A shape's column, shown in the catalogue as the ATTRIBUTE where there is one. A column that IS the
// register's own attribute (an account, a dimension, the period) must be handed over as that
// attribute: as a synthetic triple it loses its picture and the fact that it holds a reference, so the
// same field unfolds one node up and refuses to unfold here.
//
// ⚠ SIX HAND-WRITTEN ACCESSORS AND TWO LOOPS USED TO STAND HERE, and the list was already one short:
// nothing named the ANALYTICS SLOTS, which a `Records` reading publishes under their own metaIds. The
// register knows its own attributes — every predefined one, the slots included — and it knows them
// through the find it already answers a query's column names with, so nothing is listed and nothing is
// allocated to ask. The neighbour had the same list with the same class of hole.
// (Its one caller is gone: a surface's column now carries its own caption and picture, so nothing has
//  to look the attribute up to borrow them — see ShapeColumns just below.)

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ShapeColumns(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                                                      const std::vector<ibValue>& kindsDr, const std::vector<ibValue>& kindsCr,
                                                      const ibRegFold& fold)
{
	const std::shared_ptr<const ibBackendQueryable> built = reg != nullptr ? reg->GetShapeQueryable(shape, kindsDr, kindsCr, fold) : nullptr;
	if (built == nullptr)
		return {};

	// ⭐⭐ WHAT THE SURFACE PUBLISHES IS WHAT IS SHOWN. This used to swap in the ATTRIBUTE whose id the
	// column carries — a way of borrowing its caption and its picture back when a surface column had
	// neither. It has both now (ibRegAttributeColumn hands them over at publication), and the swap had
	// become a lie: a surface column is not always an attribute of the movements under the same name,
	// and the swap published `Currency` where the surface has `CurrencyDr`, and drew the pair with two
	// different pictures (Max saw it in the query constructor, 2026-09-16).
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : built->GetQueryColumns())
		if (col != nullptr)
			out.push_back(col);
	return out;
}

// (The two ArgAt overloads that stood here were ibRegArg under another name — reading slot N of an
// argument list is the same question for every register, and it now lives once, in
// registerQueryLowering.h with the rest of the CALL helpers.)

} // namespace

ibString ibAcctSourceDescriptor::GetName() const
{
	return m_reg->GetName() + ibT(".") + ShapeWord(m_shape);
}

std::shared_ptr<const ibBackendQueryable> ibAcctSourceDescriptor::GetOwnerQueryable() const
{
	return m_reg->GetQueryable();
}

ibAcctCallArgs ibAcctParseCall(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape,
                               ibValue** paParams, long lSizeArray)
{
	ibAcctCallArgs call;
	if (reg == nullptr)
		return call;

	const ibAcctArgs layout = ibAcctArgs::For(shape, reg->IsCorrespondence());

	call.m_begin     = ibReadRegisterBound(ibRegArg(paParams, lSizeArray, layout.m_begin));
	call.m_end       = shape == ibAcctShape::Balance ? ibReadBalanceBound(ibRegArg(paParams, lSizeArray, layout.m_end))
		: ibReadRegisterBound(ibRegArg(paParams, lSizeArray, layout.m_end));
	// ⭐⭐ THE ACCOUNT SLOT TAKES EITHER SHAPE, AND BOTH ARRIVE AS ONE.
	//
	// A QUERY writes a condition there — `Account IN HIERARCHY (&Accounts)` — and it comes through the
	// other entrance, already lowered and still carrying its word. A SCRIPT hands over a value: one
	// account or a list of them, which is what this argument has always been and must go on meaning.
	//
	// So a value is turned into the condition it means, right here, and everything downstream sees one
	// form. The word it means is `Hierarchy`: a bare list of accounts has ALWAYS brought the subtree
	// and reported it under the account named (§ 5e), and reading the same call as `Elements` now would
	// quietly narrow every existing script.
	const auto conditionFromValue = [](const ibValue& given,
	                                   const ibValueMetaObjectAttributeBase* accountAttr) -> ibQueryPredicatePtr {
		if (accountAttr == nullptr)
			return nullptr;
		const std::vector<ibValue> named = ibQueryHierarchyNamedValues(given);
		if (named.empty())
			return nullptr;   // nothing named is not a filter — it means every account
		ibQueryCondition leaf;
		leaf.m_col    = accountAttr->GetQueryColumn();
		leaf.m_op     = ibQueryFilterOp::In;
		leaf.m_values = named;
		leaf.m_unfold = ibQueryDimUnfold::Hierarchy;
		return ibQueryPredicate::Leaf(leaf);
	};
	call.m_accountDr = conditionFromValue(ibRegArg(paParams, lSizeArray, layout.m_accountDr), reg->GetRegisterAccount());
	call.m_accountCr = conditionFromValue(ibRegArg(paParams, lSizeArray, layout.m_accountCr), reg->GetRegisterAccountCr());
	call.m_kindsDr   = ibAcctReadKinds(ibRegArg(paParams, lSizeArray, layout.m_kindsDr));
	call.m_kindsCr   = ibAcctReadKinds(ibRegArg(paParams, lSizeArray, layout.m_kindsCr));

	// ⭐ A KIND PAST THE LAST SLOT ASKS FOR A FIELD THAT IS NOT THERE. The register keeps as many breakdown
	// values per line as it has slots; a fourth kind of a three-slot register would be read from a fourth
	// field nobody declared. Said the way any query hears about a field that does not exist — naming the
	// field and the table — rather than answered with a column fewer (BreakdownWidth).
	const unsigned int slots = reg->GetAccountDimensionCount();
	const auto refuseBeyondSlots = [&](const std::vector<ibValue>& kinds, bool creditSide) {
		if (kinds.size() <= slots)
			return;
		const ibString field = creditSide && !PairedRow(reg, shape)
			? ibValueMetaObjectAccountingRegister::CorrAccountDimensionColumnName(slots + 1)
			: ibValueMetaObjectAccountingRegister::AccountDimensionColumnName(SidePrefix(reg, shape, creditSide), slots + 1);
		ibBackendQueryNameException::Error(_("unknown attribute '%s' on source '%s'"),
			field, reg->GetName() + ibT(".") + ShapeWord(shape));
	};
	refuseBeyondSlots(call.m_kindsDr, /*creditSide*/ false);
	refuseBeyondSlots(call.m_kindsCr, /*creditSide*/ true);
	// The Structure a script passes becomes the condition right here, at the door — everything below
	// sees a predicate, and the same converter serves the query road.
	const ibValue condition = ibRegArg(paParams, lSizeArray, layout.m_condition);
	call.m_filter    = ibRegFilterPredicate(reg, condition);
	// …and the same condition kept RAW where it has the other half — the entries keyed by a KIND: a
	// question about the slots, and which slots depends on the side the reading is passing over. Whether
	// it has one is asked of the converter the passes build it with (the debit slots are every register's,
	// and either side would say the same). A condition of dimensions alone is whole in m_filter — kept raw
	// as well, it sent every reading down the RAM road: the gates take a raw condition for the slots asked.
	if (AccountDimensionCondition(reg, reg->GetQueryable(), /*creditSide*/ false, condition) != nullptr)
		call.m_condition = condition;
	call.m_fold      = ibReadRegisterFold(ibRegArg(paParams, lSizeArray, layout.m_periodicity));

	// ⭐⭐ EVERY SLOT THE LAYOUT DECLARES IS READ HERE. The FILL METHOD of balance-and-turnovers: by a calendar
	// period the owner's rule made its two words one answer (2026-09-16) — every period of the interval where a
	// balance stands or something moved is a row, whichever is named. Read by document they are two (#985):
	// `MovementsAndBoundaries` adds each key's row at the beginning of the interval and at its end
	// (ComputeBalanceAndTurnover). Left out, it is `Movements`, as the parameter says.
	if (layout.m_fillMethod >= 0) {
		const ibValue fill = ibTurnoverWord(ibRegArg(paParams, lSizeArray, layout.m_fillMethod));
		if (fill.GetType() == TYPE_STRING && stringUtils::IsSameAs(fill.GetString(), ibT("MovementsAndBoundaries")))
			call.m_fill = eTurnoverMovementsAndBoundaries;
	}
	return call;
}

std::shared_ptr<const ibBackendQueryable> ibAcctSourceDescriptor::GetConditionScope() const
{
	// The table's SHAPE (see ibAcctConditionScope) — metadata only, so it exists before the call's
	// companion does, and it is what the companion itself publishes.
	return m_conditionScope;
}

namespace {

// ⭐ DOES THE QUERY READ THE CORRESPONDENT OF A TURNOVER — any of the columns the shape publishes for it
// (GetShapeQueryable): the account, its breakdown, the other half of a field kept per side, the figures
// it moved. Named through the same spellings the shape is built with. One of them read, and the rows are
// cut by the correspondent; none, and a turnover of 62 stays one row.
bool ReadsCorrespondent(const ibValueMetaObjectAccountingRegister* reg, const std::vector<ibValue>& kindsCr,
                        const ibQueryReadColumns& read)
{
	using Reg = ibValueMetaObjectAccountingRegister;
	if (read.m_all)
		return true;
	if (read.Reads(Reg::CorrAccountColumnName()))
		return true;
	for (unsigned int no = 1; no <= BreakdownWidth(reg, kindsCr); no++)
		if (read.Reads(Reg::CorrAccountDimensionColumnName(no)) || read.Reads(Reg::CorrAccountDimensionColumnName(no) + ibT("Kind")))
			return true;
	for (const auto dimension : reg->GetDimensionArrayObject())
		if (dimension != nullptr && read.Reads(Reg::CorrFieldColumnName(dimension->GetName())))
			return true;
	for (const auto resource : reg->GetResourceArrayObject())
		if (resource != nullptr)
			for (const ibString& suffix : { ibString(ibRegFigure::CorrTurnover), ibAcctFigure::CorrTurnoverDr, ibAcctFigure::CorrTurnoverCr })
				if (read.Reads(FigureName(resource, suffix)))
					return true;
	return false;
}

} // namespace

namespace {

// ⭐⭐ A READING WHOSE QUERY DOES NOT NAME THE ACCOUNT HAS NO ROW AN ACCOUNT — it is folded at what the query reads, as it is
// where an analytics or a dimension is left out (#848). `Balance(, Account IN (&Settlements))` read by the employee gave him
// a row for each account, −100 and 100, where he owes nothing (#991).
//
// It stands ON the reading by account: the account decides which figures its rows keep and which of its analytics hold a
// balance. Its rows are added up, and a folded pair is made of their net, on the side the net stands on — no one account
// says the side here. An expanded pair is the sum of what its keys were split into, as at any level.
//
// ⭐ …BUT ACCOUNTS THAT ALL SAY ONE SIDE SAY IT TOGETHER: a balance over passive accounts alone is a credit, below zero
// where more was paid than was owed, as each of them says it (FoldSideByAccountType) — and over active ones a debit. Put on
// the side of its net it left the credit the query read: an employee overpaid was no longer among the wages owed.
class ibAcctFoldedQueryable : public ibAcctTotalsQueryable
{
public:
	ibAcctFoldedQueryable(const ibValueMetaObjectAccountingRegister* reg, ibAcctShape shape, const std::vector<ibValue>& kindsDr,
	                      const std::vector<ibValue>& kindsCr, const ibQueryReadColumns& read,
	                      const std::shared_ptr<const ibAcctTotalsQueryable>& byAccount, bool withBoundaries)
		: ibAcctTotalsQueryable(reg, shape, kindsDr, kindsCr, ibValue(), read), m_byAccount(byAccount), m_withBoundaries(withBoundaries) {}

	ibRegFold Fold() const override { return m_byAccount->Fold(); }
	// By document an account has a row only where the document moved it, and stands at the others all the same: the rows
	// are walked in the order of their moments, in memory.
	bool CanReadOnServer() const override
	{
		return !(m_shape == ibAcctShape::BalanceAndTurnovers && Fold().FromMovements()) && m_byAccount->CanReadOnServer();
	}
	ibQueryRelPtr GetSourceRelation(const ibString& alias) const override;
	ibQueryRamTable ComputeRows(const std::vector<ibQueryCondition>& extra) const override;

private:
	// A row's columns by what the accounts' rows give them: the key, the moment (the senior first), and the figures.
	struct ibEdge { ibString m_net, m_debit, m_credit; std::vector<ibString> m_beside; };   // a balance: its net, the pair of it, the pairs added up
	struct ibLayout {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_keys, m_moments;
		std::vector<ibString>                                    m_turnovers;
		std::vector<ibEdge>                                      m_opening, m_closing;   // of one resource at one place
	};
	ibLayout Layout() const;

	std::shared_ptr<const ibAcctTotalsQueryable> m_byAccount;
	bool                                         m_withBoundaries;   // the beginning and the end of the interval are rows
};

ibAcctFoldedQueryable::ibLayout ibAcctFoldedQueryable::Layout() const
{
	ibLayout layout;
	std::set<ibString> figures;
	const auto edge = [&figures](const ibAcctExpandedEdge& of, const ibString& debit, const ibString& credit) {
		figures.insert({ of.m_balance, debit, credit, of.m_grossDr, of.m_grossCr, of.m_debit, of.m_credit });
		return ibEdge{ of.m_balance, debit, credit, { of.m_grossDr, of.m_grossCr, of.m_debit, of.m_credit } };
	};
	// The corresponding account and what it moved stand in the shape always, and in the rows where they are cut by it:
	// "Column unknown" for turnovers asked with neither account (2026-12-30).
	const bool byCorrespondent = m_shape != ibAcctShape::Turnovers || ReadsCorrespondent(m_reg, m_kindsCr, m_read);
	const std::vector<ibAcctExpandedFigure> balances = ExpandedFiguresOf(m_reg, m_shape);
	size_t at = 0;
	for (const auto resource : m_reg->GetResourceArrayObject()) {
		if (resource == nullptr)
			continue;
		if (at < balances.size()) {
			const ibAcctExpandedFigure& balance = balances[at++];
			if (balance.m_opens)
				layout.m_opening.push_back(edge(balance.m_opening, FigureName(resource, ibAcctFigure::OpeningBalanceDr), FigureName(resource, ibAcctFigure::OpeningBalanceCr)));
			layout.m_closing.push_back(balance.m_opens
				? edge(balance.m_closing, FigureName(resource, ibAcctFigure::ClosingBalanceDr), FigureName(resource, ibAcctFigure::ClosingBalanceCr))
				: edge(balance.m_closing, FigureName(resource, ibAcctFigure::BalanceDr), FigureName(resource, ibAcctFigure::BalanceCr)));
		}
		for (const auto& [suffix, stands] : { std::pair(ibString(ibAcctFigure::TurnoverDr), true), std::pair(ibString(ibAcctFigure::TurnoverCr), true),
				std::pair(ibString(ibRegFigure::Turnover), true), std::pair(ibString(ibAcctFigure::CorrTurnoverDr), byCorrespondent),
				std::pair(ibString(ibAcctFigure::CorrTurnoverCr), byCorrespondent), std::pair(ibString(ibRegFigure::CorrTurnover), byCorrespondent) })
			if (const ibString name = FigureName(resource, suffix); NavigationSource()->ResolveColumnByName(name) != nullptr) {
				figures.insert(name);   // a figure either way, and no key
				if (stands)
					layout.m_turnovers.push_back(name);
			}
	}
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : NavigationSource()->GetQueryColumns())
		if (column != nullptr && !column->IsSyntheticColumn() && !figures.contains(column->GetName())
			&& (byCorrespondent || column->GetName() != ibValueMetaObjectAccountingRegister::CorrAccountColumnName()))
			(column->GetBalanceRole() == ibBalanceRole::Moment ? layout.m_moments : layout.m_keys).push_back(column);
	std::stable_sort(layout.m_moments.begin(), layout.m_moments.end(),
		[](const auto& a, const auto& b) { return a->GetPeriodRank() < b->GetPeriodRank(); });
	return layout;
}

ibQueryRelPtr ibAcctFoldedQueryable::GetSourceRelation(const ibString& alias) const
{
	const ibString of = alias + ibT("_t"), sums = alias + ibT("_s");
	ibQueryRelPtr read = CanReadOnServer() ? m_byAccount->GetSourceRelation(of) : nullptr;
	if (read == nullptr)
		return nullptr;

	const ibLayout layout = Layout();
	const std::shared_ptr<const ibBackendQueryable> shape = NavigationSource();
	const auto fieldOf = [&shape](const ibString& name) { return ColumnFieldNames(*shape->ResolveColumnByName(name)).front(); };
	std::vector<ibString> keys, added;
	for (const auto* columns : { &layout.m_keys, &layout.m_moments })
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : *columns)
			for (const ibString& field : ColumnFieldNames(*column))
				keys.push_back(field);
	for (const ibString& name : layout.m_turnovers)
		added.push_back(fieldOf(name));
	for (const std::vector<ibEdge>* edges : { &layout.m_opening, &layout.m_closing })
		for (const ibEdge& edge : *edges) {
			added.push_back(fieldOf(edge.m_net));
			for (const ibString& name : edge.m_beside)
				added.push_back(fieldOf(name));
		}

	std::vector<ibQueryProjItem> taken, projection;
	for (const std::vector<ibString>* names : { &keys, &added })
		for (const ibString& name : *names) {
			taken.push_back({ ibCol(of, name), name });
			projection.push_back({ ibCol(sums, name), name });
		}

	// The side a key's accounts say together: how many of its rows say another one.
	const ibString otherThanDebit = alias + ibT("_nd"), otherThanCredit = alias + ibT("_nc"), chartAlias = alias + ibT("_tc");
	const ibValueMetaObjectChartOfAccounts* chart = m_reg->GetChartOfAccounts();
	const std::shared_ptr<const ibBackendQueryColumn> account = m_byAccount->NavigationSource()->ResolveColumnByName(PublishedAccountName(m_reg, m_shape));
	const bool sided = (!layout.m_opening.empty() || !layout.m_closing.empty())
		&& chart != nullptr && chart->GetAccountType() != nullptr && account != nullptr;
	if (sided) {
		read = ibJoin(read, ibScan(chart->GetQueryable()->GetQueryTableName(), chartAlias),
			ibRegSameValueIR(account, of, chart->GetDataReference()->GetQueryColumn(), chartAlias), ibQueryJoinType::Left);
		const ibQueryExprPtr accountType = ibCol(chartAlias, ibRegValueField(chart->GetAccountType()));
		for (const auto& [name, type] : { std::pair(otherThanDebit, ibAccountType::eActive), std::pair(otherThanCredit, ibAccountType::ePassive) }) {
			taken.push_back({ ibCase({ { ibBinOp(ibQueryBinOp::Eq, accountType, ibConst(ibValue(static_cast<int>(type)))), ibRegTypedZero() } },
				ibCast(ibConst(ibValue(1)), ibTypeNumber(18, 6))), name });
			added.push_back(name);
		}
	}
	const auto pairOf = [&](const ibQueryExprPtr& net) {
		auto pair = ExpandedPairOnServer(net);
		if (!sided)
			return pair;
		const ibQueryExprPtr zero = ibRegTypedZero();
		const ibQueryExprPtr debit  = ibBinOp(ibQueryBinOp::Eq, ibCol(sums, otherThanDebit), zero);
		const ibQueryExprPtr credit = ibBinOp(ibQueryBinOp::Eq, ibCol(sums, otherThanCredit), zero);
		return std::pair(ibCase({ { debit, net }, { credit, zero } }, pair.first),
		                 ibCase({ { credit, ibBinOp(ibQueryBinOp::Sub, zero, net) }, { debit, zero } }, pair.second));
	};
	// A row with nothing to report is no row, as in the reading by account.
	ibQueryExprPtr anyFigure;
	for (const ibString& name : layout.m_turnovers)
		anyFigure = OrNonZero(anyFigure, ibCol(sums, fieldOf(name)));
	for (const std::vector<ibEdge>* edges : { &layout.m_opening, &layout.m_closing })
		for (const ibEdge& edge : *edges) {
			const ibQueryExprPtr net = ibCol(sums, fieldOf(edge.m_net));
			const auto pair = pairOf(net);
			projection.push_back({ FigureWhereKept(ibIsNull(net, true), pair.first),  fieldOf(edge.m_debit) });
			projection.push_back({ FigureWhereKept(ibIsNull(net, true), pair.second), fieldOf(edge.m_credit) });
			anyFigure = OrNonZero(anyFigure, net);
			if (ReadsExpandedBalance(m_reg, m_shape, m_read))
				for (const ibString& name : edge.m_beside)
					anyFigure = OrNonZero(anyFigure, ibCol(sums, fieldOf(name)));
		}
	const ibQueryRelPtr rows = ibSubquery(SumOfSides({ ibProject(read, std::move(taken)) }, keys, added, alias + ibT("_a")), sums);
	return ibSubquery(ibProject(anyFigure ? ibFilter(rows, anyFigure) : rows, std::move(projection)), alias);
}

ibQueryRamTable ibAcctFoldedQueryable::ComputeRows(const std::vector<ibQueryCondition>& extra) const
{
	const ibQueryRamTable read = m_byAccount->ComputeRows(extra);
	const ibLayout layout = Layout();
	ibQueryRamTable table;
	SeedFromShape(table, NavigationSource());

	const auto idsOf = [&read](const auto& columns) {
		std::vector<ibQueryId> ids;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : columns)
			ids.push_back(read.ColumnIdByName(column->GetName()));
		return ids;
	};
	const auto valuesOf = [&read](long row, const std::vector<ibQueryId>& ids) {
		ibAcctKey values;
		for (const ibQueryId id : ids)
			values.push_back(read.GetCell(row, id));
		return values;
	};
	const std::vector<ibQueryId> keyIds = idsOf(layout.m_keys), momentIds = idsOf(layout.m_moments);
	const ibQueryId accountId = read.ColumnIdByName(PublishedAccountName(m_reg, m_shape));

	// The rows of one key in the order of their moments; by document one with none stands at a boundary of the interval,
	// the account's first at the beginning, a later one at the end.
	struct ibAtMoment { long m_row; ibAcctKey m_moment; int m_boundary; };
	std::vector<std::pair<ibAcctKey, std::vector<ibAtMoment>>> groups;   // in the order met
	std::unordered_map<ibAcctKey, size_t, ibValueSeqHash, ibValueSeqEqual> groupNo;
	std::unordered_set<ibAcctKey, ibValueSeqHash, ibValueSeqEqual> met;
	for (long row = 0; row < read.RowCount(); ++row) {
		ibAcctKey key = valuesOf(row, keyIds), moment = valuesOf(row, momentIds);
		ibAcctKey byAccount = key;
		byAccount.push_back(read.GetCell(row, accountId));
		const bool first = met.insert(byAccount).second;
		const auto [found, inserted] = groupNo.try_emplace(key, groups.size());
		if (inserted)
			groups.push_back({ std::move(key), {} });
		const int boundary = moment.size() > 1 && moment[1].IsEmpty() ? (first ? -1 : 1) : 0;
		groups[found->second].second.push_back({ row, std::move(moment), boundary });
	}

	// A figure added up: empty where no row of the key keeps it, and a zero where they come to nothing.
	struct ibSum {
		ibNumber m_value;
		bool     m_kept = false;
		void Add(const ibValue& cell, bool in = true)
		{
			if (cell.GetType() != TYPE_NUMBER)
				return;
			m_kept = true;
			m_value = in ? m_value + cell.GetNumber() : m_value - cell.GetNumber();
		}
	};
	std::vector<ibQueryId> turnoverIds;
	for (const ibString& name : layout.m_turnovers)
		turnoverIds.push_back(read.ColumnIdByName(name));
	// What stands at an edge, one place for the net and for each figure beside it, a resource after another.
	const auto standing = [&read](const std::vector<ibEdge>& edges) {
		std::vector<ibQueryId> ids;
		for (const ibEdge& edge : edges) {
			ids.push_back(read.ColumnIdByName(edge.m_net));
			for (const ibString& name : edge.m_beside)
				ids.push_back(read.ColumnIdByName(name));
		}
		return ids;
	};
	const std::vector<ibQueryId> openingIds = standing(layout.m_opening), closingIds = standing(layout.m_closing);

	std::vector<ibQueryId> ids;
	std::vector<ibValue> cells;
	bool nonZero = false;
	const auto put = [&](const ibString& name, const ibValue& value) {
		if (const ibQueryId id = table.ColumnIdByName(name)) {
			ids.push_back(id);
			cells.push_back(value);
		}
	};
	const auto putSum = [&](const ibString& name, const ibSum& sum, bool counts) {
		put(name, sum.m_kept ? ibValue(sum.m_value) : ibValue(ibValueTypes::TYPE_NULL));
		nonZero = nonZero || (counts && sum.m_value != ibNumber());
	};
	const bool expanded = ReadsExpandedBalance(m_reg, m_shape, m_read);
	const auto putEdges = [&](const std::vector<ibEdge>& edges, const std::vector<ibSum>& sums, int side) {   // the type its accounts share
		size_t at = 0;
		for (const ibEdge& edge : edges) {
			const ibSum& net = sums[at++];
			ibSum debit = net, credit = net;
			const bool onDebit = side == ibAccountType::eActive || (side != ibAccountType::ePassive && net.m_value > ibNumber());
			debit.m_value  = onDebit ? net.m_value : ibNumber();
			credit.m_value = onDebit ? ibNumber() : -net.m_value;
			putSum(edge.m_net, net, true);
			putSum(edge.m_debit, debit, false);
			putSum(edge.m_credit, credit, false);
			for (const ibString& name : edge.m_beside)
				putSum(name, sums[at++], expanded);
		}
	};

	ibAcctTypeCache accountTypes;
	for (auto& [key, rows] : groups) {
		const auto before = [](const ibAtMoment& a, const ibAtMoment& b) { return MomentBefore(a.m_moment, a.m_boundary, b.m_moment, b.m_boundary); };
		std::stable_sort(rows.begin(), rows.end(), before);

		int side = AccountTypeOf(read.GetCell(rows.front().m_row, accountId), accountTypes);
		for (const ibAtMoment& at : rows)
			if (AccountTypeOf(read.GetCell(at.m_row, accountId), accountTypes) != side)
				side = ibAccountType::eActivePassive;   // no one side: the net's own

		// Every account enters with what its first row opens with, and holds from there what its last row closed with.
		std::vector<ibSum> held(closingIds.size());
		std::unordered_set<ibValue, ibValueHash, ibValueEqual> opened;
		if (!openingIds.empty())
			for (const ibAtMoment& at : rows)
				if (opened.insert(read.GetCell(at.m_row, accountId)).second)
					for (size_t f = 0; f < openingIds.size(); ++f)
						held[f].Add(read.GetCell(at.m_row, openingIds[f]));
		std::unordered_map<ibValue, long, ibValueHash, ibValueEqual> entered;
		// A key no document moved is a row all the same, what it stood at from the beginning, as by its account.
		const bool moved = std::any_of(rows.begin(), rows.end(), [](const ibAtMoment& at) { return at.m_boundary == 0; });
		for (size_t from = 0; from < rows.size(); ) {
			size_t to = from + 1;
			while (to < rows.size() && !before(rows[from], rows[to]))
				++to;
			const std::vector<ibSum> opening = held;
			std::vector<ibSum> turnovers(turnoverIds.size());
			for (size_t i = from; i < to; ++i) {
				const long row = rows[i].m_row;
				const auto [stood, first] = entered.try_emplace(read.GetCell(row, accountId), row);
				for (size_t f = 0; f < closingIds.size(); ++f) {
					if (!openingIds.empty())
						held[f].Add(first ? read.GetCell(row, openingIds[f]) : read.GetCell(stood->second, closingIds[f]), false);
					held[f].Add(read.GetCell(row, closingIds[f]));
				}
				stood->second = row;
				for (size_t f = 0; f < turnoverIds.size(); ++f)
					turnovers[f].Add(read.GetCell(row, turnoverIds[f]));
			}
			ids.clear();
			cells.clear();
			nonZero = false;
			for (size_t i = 0; i < layout.m_keys.size(); ++i)
				put(layout.m_keys[i]->GetName(), key[i]);
			for (size_t i = 0; i < layout.m_moments.size(); ++i)
				put(layout.m_moments[i]->GetName(), rows[from].m_moment[i]);
			for (size_t f = 0; f < turnovers.size(); ++f)
				putSum(layout.m_turnovers[f], turnovers[f], true);
			putEdges(layout.m_opening, opening, side);
			putEdges(layout.m_closing, held, side);
			if (nonZero && (rows[from].m_boundary == 0 || m_withBoundaries || (!moved && from == 0)))
				table.AppendRow(ids, cells);
			if (openingIds.empty())
				held.assign(closingIds.size(), ibSum());   // no balance is carried: each moment is its own
			from = to;
		}
	}
	return table;
}

} // namespace

// ⚠ THE CONSUMED CONDITIONS ARE THIS CALL'S, SO THEY ARE ITS ARGUMENTS. They were handed across in members of
// the descriptor — set, the plain entrance called, cleared — and a descriptor is asked by every session of the
// base at once: two accountants' balances, of two organisations, could each be read with the other's condition.
// (A script call has none to hand over: its conditions are values in paParams.)
std::shared_ptr<const ibBackendQueryable> ibAcctSourceDescriptor::CreateQueryable(ibValue** paParams, long lSizeArray,
                                                                                  const std::vector<ibQueryPredicatePtr>& conditions,
                                                                                  const ibQueryReadColumns& read)
{
	// The layout says which slot each condition came from — the same layout the call is read by, so
	// the two cannot drift.
	const ibAcctArgs layout = ibAcctArgs::For(m_shape, m_reg != nullptr && m_reg->IsCorrespondence());
	const auto at = [&conditions](int slot) -> ibQueryPredicatePtr {
		return slot >= 0 && static_cast<size_t>(slot) < conditions.size() ? conditions[slot] : nullptr;
	};
	const ibQueryPredicatePtr accountDr = at(layout.m_accountDr);
	const ibQueryPredicatePtr accountCr = at(layout.m_accountCr);
	const ibQueryPredicatePtr condition = at(layout.m_condition);

	ibAcctCallArgs call = ibAcctParseCall(m_reg, m_shape, paParams, lSizeArray);

	// ⚠ A CONDITION THAT CAME THROUGH THE OTHER ENTRANCE WINS, and only if there is one. Its slot in
	// paParams carries an empty value (the lowering put one there so the positions still line up), so
	// the parse above found nothing to build from — but a SCRIPT call has no second entrance at all,
	// and its value-built condition must survive. Overwriting unconditionally would erase it.
	// ⭐⭐ AN ACCOUNT ARGUMENT IS TWO THINGS, and only one of them is a fold. The plain naming of the account —
	// `Account IN HIERARCHY (&A)`, `Account = &B` — says which accounts the rows are about and which one each is
	// reported under; the rest of what was written there (`NOT Account.OffBalance`, an OR, a walk into the
	// chart) SELECTS among them, and joins the condition, which every pass applies before it folds.
	const std::shared_ptr<const ibBackendQueryable> scope = GetConditionScope();
	const auto takeAccounts = [&](const ibQueryPredicatePtr& written, const ibValueMetaObjectAttributeBase* account,
	                              const ibString& publishedName, ibQueryPredicatePtr& into) {
		if (!written || account == nullptr)
			return;
		const std::shared_ptr<const ibBackendQueryColumn> published = scope != nullptr ? scope->ResolveColumnByName(publishedName) : nullptr;
		const auto namesAccount = [&](const ibQueryCondition& leaf) {
			if (leaf.m_col == nullptr || !leaf.m_path.empty() || leaf.m_expr || leaf.m_semiJoin)
				return false;
			if (leaf.m_op != ibQueryFilterOp::Equal && leaf.m_op != ibQueryFilterOp::In)
				return false;
			const ibQueryId id = leaf.m_col->GetColumnId();
			return id == account->GetColumnId() || (published != nullptr && id == published->GetColumnId());
		};
		ibQueryPredicatePtr accounts, selection;
		SplitAccountCondition(written, namesAccount, accounts, selection);
		into          = accounts;
		call.m_filter = AndWith(call.m_filter, selection);
	};
	const bool symmetricSides = m_shape == ibAcctShape::DrCrTurnovers;
	if (accountDr)
		takeAccounts(accountDr, m_reg->GetRegisterAccount(),
			PublishedAccountName(m_reg, m_shape), call.m_accountDr);
	if (accountCr && m_reg->GetRegisterAccountCr() != nullptr)
		takeAccounts(accountCr, m_reg->GetRegisterAccountCr(),
			symmetricSides ? m_reg->GetRegisterAccountCr()->GetName() : ibValueMetaObjectAccountingRegister::CorrAccountColumnName(),
			call.m_accountCr);

	// …and the CONDITION itself, written against the reading's columns, applied inside it.
	call.m_filter = AndWith(call.m_filter, condition);

	// What of it the reading can stand on. Its reader's restriction goes inside the fold, where the balance is made of the
	// allowed rows, when the rows can be selected by all it names; one naming a figure or a period is laid over the finished
	// rows — and they keep every column for it.
	const ibQueryReadColumns readHere = ibRegConditionOnlyNames(read.m_restriction,
		[&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
			return column != nullptr && ConditionColumnOn(m_reg, m_reg->GetQueryable(), m_shape, /*creditSide*/ false,
				call.m_kindsDr, call.m_kindsCr, column).IsFound();
		}) ? read : ibQueryReadColumns();

	// …and a reading that does not name the account is folded over the one that does (ibAcctFoldedQueryable).
	const bool foldsAccounts = (m_shape == ibAcctShape::Balance || m_shape == ibAcctShape::Turnovers || m_shape == ibAcctShape::BalanceAndTurnovers)
		&& m_reg->GetRegisterAccount() != nullptr && !readHere.Reads(PublishedAccountName(m_reg, m_shape));
	ibQueryReadColumns readByAccount = readHere;
	if (foldsAccounts)
		readByAccount.m_names.push_back(PublishedAccountName(m_reg, m_shape));
	const auto folded = [&](const std::shared_ptr<const ibAcctTotalsQueryable>& byAccount) -> std::shared_ptr<const ibBackendQueryable> {
		if (!foldsAccounts)
			return byAccount;
		return std::make_shared<ibAcctFoldedQueryable>(m_reg, m_shape, call.m_kindsDr, call.m_kindsCr, readHere, byAccount,
			call.m_fill == eTurnoverMovementsAndBoundaries);
	};

	// This call's own reading — its arguments, its conditions and what it reads are what it is;
	// the asker holds it (queryableFactory.h).
	switch (m_shape) {
	case ibAcctShape::Balance:
		return folded(std::make_shared<ibAcctBalanceQueryable>(m_reg,
			call.m_begin, call.m_accountDr, call.m_accountCr, call.m_kindsDr, call.m_kindsCr, call.m_filter, call.m_condition, readByAccount));
	case ibAcctShape::Turnovers: {
		// ⚠ WHETHER THE ROWS ARE CUT BY THE CORRESPONDENT IS PART OF THE READING — one reading CorrAccount and
		// one not are two different readings, over the same arguments.
		const bool byCorrespondent = m_reg->IsCorrespondence() && ReadsCorrespondent(m_reg, call.m_kindsCr, readHere);
		return folded(std::make_shared<ibAcctTurnoverQueryable>(m_reg,
			call.m_begin, call.m_end, call.m_accountDr, call.m_accountCr,
			call.m_kindsDr, call.m_kindsCr, call.m_filter, call.m_fold, call.m_condition, byCorrespondent, readByAccount));
	}
	case ibAcctShape::DrCrTurnovers:
		return std::make_shared<ibAcctDrCrTurnoverQueryable>(m_reg,
			call.m_begin, call.m_end, call.m_accountDr, call.m_accountCr,
			call.m_kindsDr, call.m_kindsCr, call.m_filter, call.m_fold, call.m_condition, readHere);
	case ibAcctShape::BalanceAndTurnovers:
		// By document every account's balance is walked, one the documents left alone as well: its boundaries say it.
		return folded(std::make_shared<ibAcctBalanceAndTurnoverQueryable>(m_reg,
			call.m_begin, call.m_end, call.m_accountDr, call.m_accountCr,
			call.m_kindsDr, call.m_kindsCr, call.m_filter, call.m_fold,
			foldsAccounts && call.m_fold.FromMovements() ? eTurnoverMovementsAndBoundaries : call.m_fill, call.m_condition, readByAccount));
	case ibAcctShape::Records:
		return std::make_shared<ibAcctRecordsQueryable>(m_reg,
			call.m_begin, call.m_end, call.m_kindsDr, call.m_kindsCr, call.m_filter, call.m_condition);
	}
	return nullptr;
}

// No arguments: the catalogue shows the breakdown AS THE REGISTER HAS IT (the slots as they stand),
// which is also what a call with no kinds returns. What the window offers and what the read gives
// back are the same answer, asked of the same function.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibAcctSourceDescriptor::GetQueryColumns(const std::vector<ibValue>& args) const
{
	const ibAcctArgs layout = ibAcctArgs::For(m_shape, m_reg->IsCorrespondence());

	ibRegFold fold = ibReadRegisterFold(ibRegArg(args, layout.m_periodicity));
	if (m_shape == ibAcctShape::Records)
		fold.m_kind = ibRegGranularity::Record;

	return ShapeColumns(m_reg, m_shape,
		ibAcctReadKinds(ibRegArg(args, layout.m_kindsDr)),
		ibAcctReadKinds(ibRegArg(args, layout.m_kindsCr)), fold);
}

void ibAcctSourceDescriptor::DescribeParameters(std::vector<ibQuerySourceParameter>& out) const
{
	const ibAcctArgs layout = ibAcctArgs::For(m_shape, m_reg->IsCorrespondence());
	const ibTypeDescription periodType = m_reg->GetRegisterPeriod() != nullptr
		? m_reg->GetRegisterPeriod()->GetTypeDesc() : ibTypeDescription();
	const ibTypeDescription accountType = m_reg->GetRegisterAccount() != nullptr
		? m_reg->GetRegisterAccount()->GetTypeDesc() : ibTypeDescription();

	// ⚠ DECLARED FROM THE SAME LAYOUT THE CALL IS READ BY. Two lists that must agree, derived from one
	// — which is the only arrangement in which they cannot drift apart.
	const auto push = [&out](const ibString& name, const ibTypeDescription& type,
		const ibString& description = ibEmptyString) {
		ibQuerySourceParameter parameter;
		parameter.m_name        = name;
		parameter.m_type        = type;
		parameter.m_description = description;
		out.push_back(parameter);
	};

	// A PREDICATE slot — the author writes a condition here, not a value. `consumed` marks the ones
	// this SOURCE takes for itself instead of letting them be ANDed into the query around it: the
	// account conditions, because a reading folds by them and a filter around it could only select.
	const auto pushCondition = [&out](const ibString& name, bool consumed = false) {
		ibQuerySourceParameter parameter;
		parameter.m_name             = name;
		parameter.m_condition        = true;

		// ⭐ WHICH CONDITION THIS IS, since there are up to four of them and their names differ by
		// one word. An ACCOUNT condition decides which account a row is about — and, when it is
		// written with IN HIERARCHY, which account the rows are reported UNDER, which is a fold and
		// not a filter. The general one narrows the rows the reading produces. A caller that puts
		// one where the other belongs gets a correct query answering a different question.
		parameter.m_description = consumed
			? _("A condition on the ACCOUNT, consumed by the reading itself: `IN HIERARCHY` reports "
			    "the subordinate accounts folded under the one named, which a filter applied around "
			    "the reading could never do. Any condition on the account is taken - NOT, OR, "
			    "`NOT Account.OffBalance`, `Account.Code LIKE \"6%\"` - and selects the rows before "
			    "they are folded.")
			: _("A condition on the reading's own columns, applied inside it so it narrows what is "
			    "folded rather than dropping finished rows.");

		parameter.m_consumedBySource = consumed;
		out.push_back(parameter);
	};

	// ⚠ DECLARED IN THE LAYOUT'S OWN ORDER, and the order is the layout's business — a positional call
	// is read by position, so a list that agrees on NAMES and differs on ORDER is a call whose
	// condition arrives where the breakdown was expected. (The neighbouring register shipped exactly
	// that once.) Every branch below therefore mirrors ibAcctArgs::For, in sequence.

	// The interval — or a single MOMENT, which is what a balance stands at. The shared pair is called
	// rather than re-spelled: two spellings of "BeginOfPeriod" is how one becomes "PeriodBegin".
	if (layout.m_end >= 0)
		ibFillRegisterIntervalParameters(periodType, out);
	else
		push(ibT("Period"), periodType,
			_("AS OF WHEN the balance stands - one moment, not an interval. It may name a DOCUMENT "
			  "rather than a date, which is how \"the balance as of this entry\" is asked."));

	// How the interval is CUT — right after the interval, because that is what it is about.
	if (layout.m_periodicity >= 0)
		ibAppendRegisterPeriodicityParameter(out);

	// …and whether the interval's own two boundaries are rows.
	if (layout.m_fillMethod >= 0) {
		ibQuerySourceParameter fill;
		fill.m_name    = ibT("FillMethod");
		fill.m_type    = ibTypeDescription(g_enumTurnoverFillMethodCLSID);
		fill.m_description = _("Read by document (Recorder, Record): the movements alone, or with a row "
		                       "of every key at the beginning of the interval and at its end, holding "
		                       "the balance it enters and leaves with. By a calendar period every "
		                       "period where a balance stands is a row, whichever is named.");
		fill.m_choices = { ibT("Movements"), ibT("MovementsAndBoundaries") };
		fill.m_default = ibT("Movements");
		out.push_back(fill);
	}

	// ⭐⭐ THE ACCOUNT IS A CONDITION, NOT A VALUE — and that is the correction this layout carries.
	//
	// A list of accounts can only ever say "these"; a condition says what the author means: `Account IN
	// HIERARCHY (&Accounts)` (the summary account and everything under it, reported under the one
	// named), `Account IN (&Exactly)`, a comparison against an account's own attribute. The three
	// unfold words already exist in the language, and this is the slot where they are written.
	//
	// ⚠ ONLY ACCOUNTS BELONG IN IT. It is not a second general condition: what it constrains is which
	// ACCOUNT a row is about, and the reading uses it to decide the rows AND — where the word says so —
	// which account they are reported under. A condition over anything else has the general `Condition`
	// slot, which is a different question and is asked separately.
	//
	// The naming follows the question rather than the storage: a TURNOVER filtered by the other side
	// asks about the CORRESPONDING account (one figure, one side, filtered by its counterpart), while
	// the matrix names two symmetric sides and calls them Dr and Cr.
	const bool symmetricSides = (m_shape == ibAcctShape::DrCrTurnovers);
	if (layout.m_accountDr >= 0)
		pushCondition(layout.m_accountCr >= 0 && symmetricSides ? ibT("AccountConditionDr") : ibT("AccountCondition"), /*consumed*/ true);

	// The breakdown. Typed by the KIND — an element of the chart of characteristic types — because
	// that is what is passed: one kind, or an array of them in the order the columns should come out.
	const ibValueMetaObjectAttributeBase* kindSlot = m_reg->GetRegisterAccountDimensionKind(0);
	const ibTypeDescription kindType = kindSlot != nullptr ? kindSlot->GetTypeDesc() : ibTypeDescription();
	if (layout.m_kindsDr >= 0)
		push(layout.m_kindsCr >= 0 && symmetricSides ? ibT("AccountDimensionsDr") : ibT("AccountDimensions"), kindType,
			_("WHICH BREAKDOWN to report, as a KIND from the chart of characteristic types - or an "
			  "array of kinds, in the order the columns should come out. Not a filter: it says what "
			  "the figures are split BY. Left out, the reading reports the account's own totals with "
			  "no breakdown at all."));

	// The general condition sits where the layout puts it — between the two sides for a turnover,
	// after both for the matrix. See ibAcctArgs::For for why that is not arbitrary.
	if (layout.m_condition >= 0 && !symmetricSides)
		ibAppendRegisterConditionParameter(out);

	if (layout.m_accountCr >= 0)
		pushCondition(symmetricSides ? ibT("AccountConditionCr") : ibT("CorrAccountCondition"), /*consumed*/ true);
	if (layout.m_kindsCr >= 0)
		push(ibT("AccountDimensionsCr"), kindType,
			_("The same, for the credit side of the matrix."));

	if (layout.m_condition >= 0 && symmetricSides)
		ibAppendRegisterConditionParameter(out);
}

// A READING IS FILTERED BY ITS DIMENSIONS AND ITS BREAKDOWN, never by a resource. A resource is what
// the table folded, and a condition over a fold belongs to the RESULT rather than to an argument of
// the source.
//
// ⭐⭐ EVERY SLOT ASKS ITS OWN QUESTION, so every slot gets its own list — the account slots theirs (the
// first branch below). The general `Condition` is answered with the analytics VALUES and the dimensions.
//
// Both halves of that were once wrong in opposite directions. The dimensions were the only thing
// offered, so the general slot was empty of the analytics a filter is normally written with; then the
// account was added here as well, and it does not belong — an account has parameters of its own
// (`AccountCondition`, `…Dr` / `…Cr`, `CorrAccountCondition`), and what is written THERE is not a
// predicate but the hierarchy SCOPE: it decides which accounts are admitted and which one each row
// is reported under. A field that is a scope in one slot and a filter in another is one question
// with two answers, honoured by two different mechanisms.
//
// ⭐⭐ THE ACCOUNT SLOTS ARE ABOUT THE ACCOUNT — so the account is all they are offered.
//
// `AccountCondition` / `…Dr` / `…Cr` / `CorrAccountCondition` are CONSUMED by this source: the plain
// naming of the account written there becomes the hierarchy scope that decides which one each row is
// reported under (ScopeFromAccountCondition), and whatever else is said about the account — through it
// (`Account.OffBalance`), under NOT, in an OR — selects the rows before the fold (SplitAccountCondition).
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibAcctSourceDescriptor::GetConditionColumns(const ibString& slot) const
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> out;
	if (m_reg == nullptr)
		return out;
	const std::shared_ptr<const ibBackendQueryable> scope = GetConditionScope();
	if (scope == nullptr)
		return out;

	if (slot.Contains(ibT("AccountCondition")) || slot.Contains(ibT("CorrAccountCondition"))) {
		// Which side this slot is about is written in its own name: the matrix names Dr and Cr, a
		// one-figure turnover filtered by its counterpart says Corr, and a one-sided register says
		// neither. Reading the name is not a lettering trick — these are the slot names this same
		// descriptor publishes in DescribeParameters, a few lines up.
		//
		// ⭐ AND THE ACCOUNT IS OFFERED BY THE NAME THE TABLE IS SELECTED BY: `Account` in a balance or a
		// turnover, `AccountDr` / `AccountCr` in the matrix. A table that is not selected by a credit account
		// is not offered one; the corresponding-account slot of a turnover offers `CorrAccount`.
		const bool corrSlot   = slot.Contains(ibT("CorrAccountCondition"));
		const bool creditSide = !corrSlot && slot.Contains(ibT("Cr"));
		const ibValueMetaObjectAttributeBase* const accountCr = m_reg->GetRegisterAccountCr();
		const ibString name = corrSlot ? (m_shape == ibAcctShape::Turnovers ? ibValueMetaObjectAccountingRegister::CorrAccountColumnName() : ibString())
			: !creditSide ? PublishedAccountName(m_reg, m_shape)
			: (PairedRow(m_reg, m_shape) && accountCr != nullptr ? accountCr->GetName() : ibString());
		if (std::shared_ptr<const ibBackendQueryColumn> column = name.IsEmpty() ? nullptr : scope->ResolveColumnByName(name))
			out.push_back(column);
		return out;
	}

	// ⭐⭐ WHAT THE TOTALS TABLE ACTUALLY HOLDS — the accounts, their analytics and the dimensions, and
	// nothing else. That is not a policy about what is useful to filter by; it is the shape of the
	// relation. A totals row is one row per (period, account, its analytical breakdown, dimensions)
	// with the figures summed into it — the recorder, the line number, the active flag and the record
	// type belong to the MOVEMENT and were folded away when the row was made. Offering them here
	// would offer a filter over columns the reading has not got.
	//
	// ⚠ AND THE ACCOUNT IS NOT AMONG THEM. It has slots of its OWN — `AccountCondition` / `…Dr` /
	// `…Cr` / `CorrAccountCondition`, the overload below — and those are not a filter but the
	// hierarchy SCOPE: what is written there decides which accounts are admitted and which one each
	// row is reported under. The same account named twice, once as scope and once as an ordinary
	// predicate, is two answers to one question, and the second one is honoured by a different
	// mechanism than the author is looking at. One place to say it, and it is the account's own slot.
	//
	// THE ANALYTICS VALUES — the breakdown itself, per position and per side.
	//
	// ⚠ THE KINDS ARE NOT OFFERED HERE. A kind says what a slot is FILED UNDER, and choosing rows by
	// it is a question of one particular reading, not of an ordinary condition — it has its own place
	// and its own arguments. Offering it beside the values invites a filter that reads as "rows whose
	// third slot happens to hold a Contract", which is a different question from "rows about THIS
	// contract" and is almost never the one being asked.
	//
	// ⭐ IN THE NAMES THE TABLE IS SELECTED BY — its own columns, asked of its shape by the names the shape
	// gives them: `AccountDimension1` and `Currency` in a balance, `AccountDimensionDr1` / `…Cr1` and
	// `CurrencyDr` / `CurrencyCr` in the matrix. The movements' spelling was offered here, and a balance
	// offered a filter over `AccountDimensionDr1` its rows do not have.
	const bool paired = PairedRow(m_reg, m_shape);
	const auto offer = [&out, scope](const ibString& name) {
		if (std::shared_ptr<const ibBackendQueryColumn> column = scope->ResolveColumnByName(name))
			out.push_back(column);
	};
	for (const bool creditSide : { false, true }) {
		if (creditSide && !paired)
			break;
		for (unsigned int idx = 0; idx < m_reg->GetAccountDimensionCount(); idx++)
			offer(ibValueMetaObjectAccountingRegister::AccountDimensionColumnName(SidePrefix(m_reg, m_shape, creditSide), idx + 1));
	}

	// ⚠ AND THE DIMENSIONS, which are NOT in the attribute list: a dimension is its own metaclass
	// (g_metaDimensionCLSID), so a walk over attributes misses them. Leaving them out is what emptied
	// the ordinary `Condition` slot of everything a filter is normally written with. A row about both
	// sides is selected by both sides of a dimension kept per side, a row about one account by the field.
	for (const ibValueMetaObjectAttributeBase* dimension : m_reg->GetDimensionArrayObject()) {
		if (dimension == nullptr)
			continue;
		const ibValueMetaObjectAttributeBase* debit  = paired ? m_reg->GetFieldSide(/*creditSide*/ false, dimension) : nullptr;
		const ibValueMetaObjectAttributeBase* credit = paired ? m_reg->GetFieldSide(/*creditSide*/ true, dimension) : nullptr;
		if (debit != nullptr && credit != nullptr) {
			offer(debit->GetName());
			offer(credit->GetName());
		}
		else
			offer(dimension->GetName());
	}

	// ⭐ …AND THE CORRESPONDENT'S HALF of a turnover row: its analytics and its side of a dimension kept per
	// side (`CorrAccountDimension1`, `CurrencyCorr`) — columns of the table like any other, so a condition may
	// name them; one that does reads the correspondent, and the rows are cut by it (ibQueryReadColumns). Its
	// ACCOUNT stays in its own slot (`CorrAccountCondition`), for the reason the account does above.
	if (m_shape == ibAcctShape::Turnovers && m_reg->IsCorrespondence()) {
		for (unsigned int idx = 0; idx < m_reg->GetAccountDimensionCount(); idx++)
			offer(ibValueMetaObjectAccountingRegister::CorrAccountDimensionColumnName(idx + 1));
		for (const ibValueMetaObjectAttributeBase* dimension : m_reg->GetDimensionArrayObject())
			if (dimension != nullptr && m_reg->GetFieldSide(/*creditSide*/ true, dimension) != nullptr)
				offer(ibValueMetaObjectAccountingRegister::CorrFieldColumnName(dimension->GetName()));
	}
	return out;
}

