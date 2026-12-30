////////////////////////////////////////////////////////////////////////////
//	L4-1 — runtime script value objects "Query" / "QueryResult" / "QuerySelect"
////////////////////////////////////////////////////////////////////////////

#include "valueQuery.h"
#include "backend/query/queryException.h"   // ibBackendQuerySyntaxException::Raise — the engine's door for the core parser

#include "core/query/queryParser.h"
#include "core/diagnostics/crashGuard.h"  // ibJournal — the technology journal
#include "valueArray.h"                  // ibValueArray — a package answers with results BY POSITION
#include "valueTree.h"                   // ibValueModelTree — what a grouped Unload() fills
#include "valueType.h"                   // ibValueTypeDescription::AdjustValue — a tree's cell, to its column's type
#include "backend/compiler/typeCtor.h"   // VALUE_TYPE_REGISTER / SYSTEM_TYPE_REGISTER / ENUM_TYPE_REGISTER
#include "backend/backend_exception.h"   // ibBackendRuntimeException — a wrong TempDataManager is told, not ignored
#include "backend/session/session.h"     // ibSession::Current — the session knows WHICH application it was opened for
#include "backend/moduleManager/moduleManager.h"  // GetMetaManager()->GetMetaData() — that application, held

//////////////////////////////////////////////////////////////////////
// ibValueQueryExec — script "Query"
//////////////////////////////////////////////////////////////////////

// WHOSE sources a hand-written query sees.
//
// Metaobject sources register into the factory of the application they belong to (ibMetaData::RegisterSource
// — "into THIS application's OWN factory"), and the resolver finds them through whatever application is in scope.
// Three callers set that scope from an application they already hold: the composer, the dynamic list, the
// constructor. A query written by hand in a module — New Query("… FROM Catalog.Catalog1") — was the
// fourth, and had nobody: it fell through to the global base factory, where no catalog has ever
// registered, and came back "unknown metaobject kind 'Catalog'" for a name the constructor reads
// without a murmur.
//
// It does not need a new field, and it must not consult anything process-wide. The SESSION was opened
// FOR an application and holds it fixed — the same metadata the "Metadata" and "Data" globals are
// built from. Two sessions on two applications each answer with their own; a background job answers
// with the one it runs under.
static const ibMetaData* ibQuerySessionApplication()
{
	const ibSession* session = ibSession::Current();
	if (session == nullptr)
		return nullptr;   // studio eval / no session — the caller degrades, it does not guess

	const ibValueModuleManagerRuntimeApplication* mm = session->GetManagerModule();
	if (mm == nullptr)
		return nullptr;

	const ibValueModuleManager::ibValueMetadataUnit* unit = mm->GetMetaManager();
	return unit != nullptr ? unit->GetMetaData() : nullptr;
}

void ibValueQueryExec_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(1, ibT("Query(text : string)"));
	helper.AppendProc(ibT("SetParameter"), 2, ibT("SetParameter(name : string, value)"));
	// TWO VERBS OVER ONE MECHANISM. Every query runs as a package — an ordinary query is a package
	// of one — so Execute() is simply "the last result", and ExecuteBatch() hands back the whole
	// array to be indexed. No branch about which kind of text this is, and no verb that sometimes
	// returns a table and sometimes a number.
	// Execute() takes an OPTIONAL NAME — the one a statement gave its result with ONTO. Asking by
	// name is the point of that word: a position changes the moment somebody inserts a statement
	// above it, a name does not. Same verb, because it is the same act.
	// ⭐ EXECUTE TAKES NOTHING. "Just run it" is the whole of this verb; anything that needs to reach
	// a PARTICULAR result of several is asking about a PACKAGE, and a package answers with the array
	// — `ExecuteBatch()`. Two ways to say the same thing is how the pair drifts (Max, 2026-09-04:
	// *"execute — no name needed there, just execute and that is all, drive the rest into the batch"*).
	// ONTO still names a selection; what reads that name is LINK, inside the package text.
	helper.AppendFunc(ibT("Execute"), ibT("Execute()"));
	helper.AppendFunc(ibT("ExecuteBatch"), ibT("ExecuteBatch()"));
	// WHERE this query's temp tables live. Left unset they die with the execution; set to a TempDataManager they
	// outlive it, held by the manager, and other queries attached to the same manager read them. A lock is never the
	// manager's: it is held while its query runs, and by the open transaction to its end (Max, 2026-12-17).
	helper.AppendProp(ibT("TempDataManager"), true, true, ibValueQueryExec::enPropTempDataManager);
	// The text the query was made with (`New Query(text)`), to read back: a script edits it and makes a new query
	// (`New Query(StrReplace(Q.Text, ...))`). Read-only - the text is parsed once, in the constructor.
	helper.AppendProp(ibT("Text"), true, false, ibValueQueryExec::enPropText);
}

//////////////////////////////////////////////////////////////////////
// ibValueTempDataManager — script "TempDataManager"
//////////////////////////////////////////////////////////////////////

void ibValueTempDataManager_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(0, ibT("TempDataManager()"));
	// ONE VERB, because there is one decision to make about a set of temp tables: keep them, or let them go. Everything else about them is said in the query text.
	helper.AppendProc(ibT("Close"), ibT("Close()"));
}

bool ibValueTempDataManager::CallAsProc(const long lMethodNum, ibValue** /*paParams*/, const long /*lSizeArray*/)
{
	if (lMethodNum != enClose)
		return false;
	m_store->Close();
	return true;
}

bool ibValueQueryExec::Init(ibValue** paParams, const long lSizeArray)
{
	m_text = (lSizeArray >= 1) ? paParams[0]->GetString() : ibString();
	m_package = ibQueryPackage();

	// An empty query is a valid, statement-less object: its method surface (SetParameter / Execute /
	// ExecuteBatch) comes from the static bind, NOT from the AST — so `New Query()` still completes
	// and introspects. Execute() on a statement-less Query yields an empty QueryResult.
	if (m_text.IsEmpty())
		return true;

	// The caret's walk for completion (eval_complete): tolerate a malformed / half-typed query so the value
	// (and its method chain) stays reachable — in whichever editor is completing, the client's included.
	// Anything else: a syntax error throws ibBackendException (line:pos) as before.
	if (ibBackendException::IsEvalComplete()) {
		try { m_package = ibQueryParser().ParsePackage(m_text); }
		catch (const ibCoreException&) { m_package = ibQueryPackage(); }
		return true;
	}

	// The engine's door: the core parser's refusal is raised as the engine's (ibBackendQuerySyntaxException).
	try { m_package = ibQueryParser().ParsePackage(m_text); }
	catch (const ibQueryRefusal& refusal) { ibBackendQuerySyntaxException::Raise(refusal); }
	return !m_package.m_statements.empty();
}

bool ibValueQueryExec::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	if (lMethodNum == enSetParameter) {
		if (lSizeArray < 2)
			return false;
		m_params[paParams[0]->GetString()] = *paParams[1];
		return true;
	}
	return false;
}

// EVERY query runs as a package. An ordinary one-statement query is a package of one, so there is a
// single execution path here and no branch about which kind of text was handed in.
//
// The array is addressed BY POSITION, in the order the statements were written, and each position
// answers with what its statement produced: a plain select its QueryResult; a select INTO a temp
// table a result of ONE column and ONE row holding the number of records placed there; a drop the
// UNDEFINED value, because a drop produces no result. The statements see each other's temp tables;
// that is what makes a package worth writing rather than merely tidy.
bool ibValueQueryExec::RunPackage(std::vector<ibValue>& out, std::vector<ibString>* names)
{
	if (m_package.m_statements.empty())
		return false;

	// The manager, when one was given. Without it the store below is the package's own and the
	// tables die with this call — which is the right default: a temp table nobody is keeping is a
	// temp table nobody can accidentally read later. (Its locks are held while it runs either way.)
	ibValueTempDataManager* manager = nullptr;
	ibQueryTempDataStore* store = nullptr;
	if (!m_tempData.IsEmpty() && m_tempData.ConvertToValue(manager) && manager != nullptr)
		store = manager->GetStore();

	// The application this query's by-name sources resolve against. An outer scope wins — a query run from
	// inside something that already said which application it means (a composer) belongs to THAT one, not to
	// whatever session happens to be current.
	const ibMetaData* application = ibSourceMetaDataScope::Get();
	if (application == nullptr)
		application = ibQuerySessionApplication();
	const ibSourceMetaDataScope resolveAgainst(application);

	// ⭐ ONE STATE FOR THE WHOLE PACKAGE, AND FOR THE ROWS DRAWN OUT OF IT AFTERWARDS. A package is
	// several statements by construction, and each result it hands back is a LIVE cursor the script
	// reads whenever it likes — so the state has to be fixed before the first statement runs and held
	// until the last reader lets go. Every result below takes a share of it; when they are all gone,
	// so is it. Null when a transaction is already open, and then this adds nothing.
	const std::shared_ptr<ibQueryReadState> readsOneState;   // ⛔ NOT OPENED — see queryReadState.h

	try {
		for (ibQueryLowering::ibQueryPackageResult& r : ibQueryLowering::ExecutePackage(m_package, m_params, store)) {
			// ONE KIND PER POSITION, and only two of them. A statement that produced a table hands
			// back a RESULT — including a create-temp statement, whose result is one column and one
			// row holding the record count. A DROP has no result at all and hands back the UNDEFINED
			// value. Nothing in the array is a bare number, so walking it needs no branch.
			if (r.m_result != nullptr)
				// …and the temp-table share travels WITH the rows it belongs to: the package's own
				// store outlives this call only because every result it produced holds a piece of it.
				out.push_back(new ibValueQueryResult(std::move(*r.m_result), std::move(r.m_schema), r.m_hasTotals,
				                                     readsOneState, r.m_temps));
			else
				out.push_back(ibValue());   // a drop: a position with no result

			// The name travels ALONGSIDE, in step with the results — an unnamed statement keeps its
			// place with an empty one, so a position and a name never disagree about which is which.
			if (names != nullptr)
				names->push_back(r.m_name);
		}
		return true;
	}
	catch (...) {
		if (!ibBackendException::IsEvalComplete())
			throw;   // runtime: the package fails at the statement that failed, with THAT statement's message
		// completion: the caret's walk may have no live session to read from (the studio's has no runtime),
		// and a session-less read can throw beyond ibBackendException — degrade instead of failing, so the
		// .Execute().Select()… chain stays introspectable. (The walk would otherwise swallow the throw and
		// leave the chain object undefined → no Select in the dropdown.)
		out.clear();
		return false;
	}
}

bool ibValueQueryExec::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue,
                                  ibValue** paParams, const long lSizeArray)
{
	if (lMethodNum != enExecute && lMethodNum != enExecuteBatch)
		return false;

	// ⛔ NO "BY NAME" HERE. Reaching a particular result of several is a question about a PACKAGE, and
	// the package answers with its array — ExecuteBatch(). Execute() is "just run it" and nothing
	// else (Max, 2026-09-04). ONTO keeps naming a selection: LINK reads that name, in the query text.
	std::vector<ibValue> results;
	RunPackage(results);

	// ExecuteBatch() — the whole array, indexed by the position each statement was written at.
	if (lMethodNum == enExecuteBatch) {
		pvarRetValue = new ibValueArray(results);
		return true;
	}

	// Execute() — THE LAST RESULT, which for an ordinary query is the only one. Not a special
	// path: the same package ran, this verb just names the position instead of handing back an
	// array the caller would index every time. The last, because a package is written TOWARDS it:
	// `SELECT … INTO Temp; SELECT … FROM Temp` prepares and then answers, and the first position was
	// the count INTO put away (#694). A DROP has no result — its position holds the undefined value —
	// so a package that ends by dropping its temp tables answers with the last statement that has one.
	for (auto it = results.rbegin(); it != results.rend(); ++it) {
		ibValueQueryResult* last = nullptr;
		if (it->ConvertToValue(last) && last != nullptr) {
			pvarRetValue = *it;
			return true;
		}
	}

	// Statement-less (empty query), studio-degraded, or a package of DROPs alone — an empty
	// QueryResult keeps the method chain alive.
	pvarRetValue = new ibValueQueryResult();
	return true;
}

// A STATIC member table indexes properties by POSITION — there is no per-instance table to carry
// a data tag, so the index IS the identity (the ibValuePoint / ibValueColour convention).
bool ibValueQueryExec::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (lPropNum == enPropText) {
		pvarPropVal = m_text;
		return true;
	}
	if (lPropNum != enPropTempDataManager)
		return false;
	pvarPropVal = m_tempData;
	return true;
}

bool ibValueQueryExec::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (lPropNum != enPropTempDataManager)
		return false;

	// Clearing it is meaningful and therefore allowed: the query goes back to owning its own
	// temp tables for the length of one run.
	if (varPropVal.IsEmpty()) {
		m_tempData = ibValue();
		return true;
	}

	// Anything else must BE a manager. A query told to put its tables somewhere that cannot hold
	// them would otherwise fail much later, at a statement that reads a name nothing filled.
	ibValueTempDataManager* manager = nullptr;
	if (!varPropVal.ConvertToValue(manager) || manager == nullptr)
		ibBackendRuntimeException::Error(_("TempDataManager expects a TempDataManager value"));

	m_tempData = varPropVal;
	return true;
}

//////////////////////////////////////////////////////////////////////
// ibValueQueryResult — script "QueryResult" (res.Select() -> a selection)
//////////////////////////////////////////////////////////////////////

ibValueQueryResult::ibValueQueryResult()
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
{
	m_members.Bind(this, &ibValueQueryResult::FillMembers);
}

ibValueQueryResult::ibValueQueryResult(ibDataQueryResult&& result,
                                       std::vector<ibQueryLowering::ibQueryOutputColumn> schema, bool hasTotals,
                                       std::shared_ptr<ibQueryReadState> snapshot,
                                       std::shared_ptr<ibQueryTempDataStore> temps)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
	, m_result(std::make_unique<ibDataQueryResult>(std::move(result)))
	, m_schema(std::move(schema))
	, m_hasTotals(hasTotals)
	, m_snapshot(std::move(snapshot))
	, m_temps(std::move(temps))
{
	m_members.Bind(this, &ibValueQueryResult::FillMembers);
}

ibValueQueryResult::~ibValueQueryResult() = default;

void ibValueQueryResult::FillMembers(ibMemberTable& helper) const
{
	// …AND THE BRANCH, on this level too. A SPLIT report is entered at the TOP — that is where a
	// reader starts — so "walk only this branch" has to be sayable here and not merely one level in.
	// The door has taken it all along (ibDataQueryResult::Select(kind, branch)); the verb declared one
	// argument, so a second was swallowed in silence and the walk quietly returned every branch
	// (measured 2026-09-04: a branch name nobody answers to still walked all of them).
	helper.AppendFunc(ibT("Select"), 2, ibT("Select(method?, branch?)"));   // -> a QuerySelect (consumes the result)
	// ⭐ …OR THE ROWS THEMSELVES, as a value table: `Table = Query.Execute().Unload()`. Same reading as Select()
	// (it consumes the result), for the script that wants to count, index, sort or pass the rows on rather
	// than walk them once — and, walked by groups, as a value tree: `Tree = …Unload(QueryResultIteration.ByGroups)`.
	// The order of the two lines is the order of the enum above.
	helper.AppendFunc(ibT("Unload"), 1, ibT("Unload(method?)"));            // -> a value table / tree (consumes the result)
	helper.AppendFunc(ibT("IsEmpty"), ibT("IsEmpty()"));                    // whether the query found nothing; reads nothing of it
}

std::unique_ptr<ibValueQuerySelect> ibValueQueryResult::MakeSelection(ibSelectKind kind, const ibString& branch)
{
	// ⭐ A RESULT WITH NO TOTALS HAS NOTHING TO GROUP BY: walked by groups or by the hierarchy, it is its records, and
	// they are read as the direct walk reads them — one reader. The selector read them a second way, and a grouped Unload
	// gave a row per record with every field empty (#842).
	if (!m_hasTotals)
		return std::make_unique<ibValueQuerySelect>(std::move(m_result), m_schema, m_snapshot, m_temps);

	// ⭐ A RESULT WITH TOTALS IS READ AS OFTEN AS IT IS ASKED, as its tree and as its records. The rows come off a cursor
	// once, and a second reading of it was refused by Firebird ("request synchronization error"), so they are kept.
	m_result->KeepRows();

	// Select(method, branch) — walk ONE branch of a SPLIT from the top. A name nobody answers to
	// yields an empty walk rather than falling back to all of them: asking for a branch that is
	// not there is a mistake worth seeing (ibSelector::CollectVisits says the same).
	ibSelector top = branch.IsEmpty() ? m_result->Select(kind) : m_result->Select(kind, branch);
	ibJournalInfo(ibT("query.walk"), ibT("select(%d)%s: %ld node(s) at the first level"),
		static_cast<int>(kind),
		branch.IsEmpty() ? ibString() : (ibT(" branch '") + branch + ibT("'")), top.NodeCount());
	return std::make_unique<ibValueQuerySelect>(std::move(top), m_schema, m_snapshot, m_temps);
}

bool ibValueQueryResult::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue,
                                    ibValue** paParams, const long lSizeArray)
{
	if (lMethodNum != enSelect && lMethodNum != enUnload && lMethodNum != enIsEmpty)
		return false;

	// Asked of the rows once: they are read once, and it is said the same after that.
	if (lMethodNum == enIsEmpty && !m_empty.has_value() && m_result != nullptr)
		m_empty = m_result->IsEmpty();
	if (lMethodNum == enIsEmpty && m_empty.has_value()) {
		pvarRetValue = *m_empty;
		return true;
	}

	if (m_result == nullptr) {        // already read (the cursor was consumed)
		if (lMethodNum != enSelect) {
			// ⚠ NOT AN EMPTY TABLE. A cursor is read once; a result asked for its rows a second time has none
			// to give, and handing back an empty table would look exactly like "the query found nothing" - the
			// two are told apart only by saying so. (Select() has always answered an empty selection here; a
			// walk that ends at once is at least a walk.)
			ibBackendRuntimeException::Error(lMethodNum == enUnload
				? _("The query result has already been read: run the query again to unload it")
				: _("The query result has already been read: ask whether it is empty before reading it"));
		}
		pvarRetValue = new ibValueQuerySelect();
		return true;
	}

	// Select(method) / Unload(method) — an explicit ibSelectKind (a QueryResultIteration variant) folds the result
	// that way. DEFAULT is a DIRECT (flat) walk: a plain query streams the forward cursor; any fold (or a totals
	// result) goes through the selector. ConvertToEnumValue yields the first value (Direct) for no/non-enum arg.
	const ibSelectKind kind = (lSizeArray >= 1 && paParams[0] != nullptr)
		? paParams[0]->ConvertToEnumValue<ibSelectKind>()
		: ibSelectKind::ibSelectKind_Direct;

	if (lMethodNum == enUnload) {
		// A table is a flat list of records. A grouped walk is a tree - its rows are nodes of different depths with
		// different meaning - and pressing that into a flat table would invent a layout nobody asked for: it is
		// unloaded as the tree it is, each group with what stands under it.
		const std::unique_ptr<ibValueQuerySelect> selection = MakeSelection(kind, ibString());
		pvarRetValue = kind == ibSelectKind::ibSelectKind_Direct ? selection->ToTable() : selection->ToTree();
		return true;
	}

	const ibString branch = (lSizeArray >= 2 && paParams[1] != nullptr && !paParams[1]->IsEmpty())
		? paParams[1]->GetString() : ibString();
	pvarRetValue = MakeSelection(kind, branch).release();
	return true;
}

//////////////////////////////////////////////////////////////////////
// ibValueQuerySelect — script "QuerySelect" (flat list OR TOTALS tree)
//////////////////////////////////////////////////////////////////////

ibValueQuerySelect::ibValueQuerySelect()
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
{
	m_members.Bind(this, &ibValueQuerySelect::FillMembers);
}

ibValueQuerySelect::ibValueQuerySelect(std::unique_ptr<ibDataQueryResult> flat,
                                       std::vector<ibQueryLowering::ibQueryOutputColumn> schema,
                                       std::shared_ptr<ibQueryReadState> snapshot,
                                       std::shared_ptr<ibQueryTempDataStore> temps)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
	, m_flat(std::move(flat))
	, m_schema(std::move(schema))
	, m_snapshot(std::move(snapshot))
	, m_temps(std::move(temps))
{
	m_members.Bind(this, &ibValueQuerySelect::FillMembers);
}

ibValueQuerySelect::ibValueQuerySelect(ibSelector&& tree,
                                       std::vector<ibQueryLowering::ibQueryOutputColumn> schema,
                                       std::shared_ptr<ibQueryReadState> snapshot,
                                       std::shared_ptr<ibQueryTempDataStore> temps)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
	, m_tree(std::make_unique<ibSelector>(std::move(tree)))
	, m_schema(std::move(schema))
	, m_snapshot(std::move(snapshot))
	, m_temps(std::move(temps))
{
	m_members.Bind(this, &ibValueQuerySelect::FillMembers);
}

ibValueQuerySelect::~ibValueQuerySelect() = default;

ibValue ibValueQuerySelect::ReadColumn(const ibQueryLowering::ibQueryOutputColumn& oc) const
{
	// A reference / enum / composite dot-walk leaf reassembles from its prefixed field spread.
	if (m_flat != nullptr) {
		if (!oc.m_objectPrefix.empty() && oc.m_col != nullptr)
			return m_flat->GetColumn(oc.m_objectPrefix, oc.m_col);
		return oc.m_byAlias ? m_flat->GetColumn(oc.m_alias) : m_flat->GetValue(oc.m_col);
	}
	if (m_tree != nullptr)
		return ReadColumn(*m_tree, oc);
	return ibValue();
}

ibValue ibValueQuerySelect::ReadColumn(const ibSelector& node, const ibQueryLowering::ibQueryOutputColumn& oc)
{
	return oc.m_byAlias ? node.GetColumn(oc.m_alias) : node.GetValue(oc.m_col);
}

bool ibValueQuerySelect::Next()
{
	const bool stepped = m_flat != nullptr ? m_flat->Next() : (m_tree != nullptr && m_tree->Next());
	if (stepped)
		++m_row;
	else {
		if (m_count < 0)
			m_count = m_row + 1;
		m_row = m_count;   // past the last row
	}
	return stepped;
}

// ⭐ AN UNLOADED COLUMN HOLDS WHAT THE WALK READS: a composite of the query's type and NULL. A record outer-joined to
// nothing reads NULL on the side it missed, and a group row NULL outside its keys and totals (ibSelector::GetValue); a
// script tells "none" from an empty reference by it. A table and a tree retype a cell to its column's type on every
// read, so a type without NULL made it the type's empty value — the two were one (#830). A column of no type stays as
// it is — it holds anything already.
static ibTypeDescription UnloadedTypeOf(const ibQueryLowering::ibQueryOutputColumn& oc)
{
	ibTypeDescription type = oc.GetTypeDesc();
	if (type.IsOk())
		type.AppendMetaType(g_valueNullCLSID);
	return type;
}

ibQueryRamTable ibValueQuerySelect::ReadVisibleRows()
{
	// Column i is the output column i, keyed by its ordinal from 1 (DrainIntoSnapshot, queryPackage.cpp).
	ibQueryRamTable rows;
	for (size_t i = 0; i < m_schema.size(); ++i)
		rows.AddColumn(static_cast<ibQueryId>(i + 1), m_schema[i].m_name, UnloadedTypeOf(m_schema[i]));

	// The same two reads a script does with `Next()` and `s.Column` - so the table holds exactly what a walk would show:
	// the row the walk stands on, when it stands on one, and every row after it.
	for (bool standing = m_row >= 0 && (m_count < 0 || m_row < m_count); standing || Next(); standing = false) {
		const long at = rows.AppendRow();
		for (size_t i = 0; i < m_schema.size(); ++i)
			rows.SetCell(at, static_cast<ibQueryId>(i + 1), ReadColumn(m_schema[i]));
	}
	return rows;
}

ibValue ibValueQuerySelect::ToTable()
{
	// …handed over, not copied: the table dies here, and read as an lvalue it copied every cell into the value table
	// (the && overload moves them).
	return ReadVisibleRows().ToValueTable();
}

ibValue ibValueQuerySelect::ToTree()
{
	ibValueModelTree* const tree = new ibValueModelTree();
	// 🛑 Held while its rows are made, as a table is (LoadValueTable, queryRamTable.cpp).
	const ibValue keep(tree);

	// The columns ToTable gives: one per output column, by its name, its type and NULL (UnloadedTypeOf) — a group row
	// holds a value only in its own grouping, the groupings above it and the totals.
	std::vector<ibModelId> ids;
	std::vector<ibTypeDescription> types;
	ids.reserve(m_schema.size());
	types.reserve(m_schema.size());
	for (const ibQueryLowering::ibQueryOutputColumn& oc : m_schema) {
		const ibTypeDescription type = UnloadedTypeOf(oc);
		const auto* const added = tree->GetColumnCollection()->AddColumn(oc.m_name, type, oc.m_name);
		ids.push_back(added != nullptr ? added->GetColumnId() : ibModelId());
		types.push_back(type);
	}

	// A row for the node `node` stands on (null — the one this selection stands on), under `parent` (null — the top). Made
	// whole and put in WITHOUT A NOTIFY, as a table's rows are (LoadValueTable): a tree being built has nobody watching it,
	// and a notify per row is a pass over every row per row. The parent's key is the tree's to mint (InheritRow).
	const auto append = [&](const ibSelector* node, ibComposerNode* parent) {
		ibComposerNode* const row = tree->NewRow();
		for (size_t i = 0; i < m_schema.size(); ++i)
			row->AppendTableValue(ids[i], ibValueTypeDescription::AdjustValue(types[i],
				node != nullptr ? ReadColumn(*node, m_schema[i]) : ReadColumn(m_schema[i])));
		if (parent != nullptr)
			tree->InheritRow(*row, *parent);
		tree->Append(row, /*notify*/ false);
		return row;
	};
	// …and under it, what a descent into that node finds — by the same iteration, as deep as it goes.
	const auto descend = [&](const auto& self, const ibSelector& node, ibComposerNode* row) -> void {
		if (!node.HasChildren())
			return;
		ibSelector level = node.Select(node.GetKind());
		while (level.Next())
			self(self, level, append(&level, row));
	};

	// The top is what ToTable reads (ReadVisibleRows): the row the walk stands on, when it stands on one, and every row
	// after it — a flat selection's rows, a grouped one's first level.
	for (bool standing = m_row >= 0 && (m_count < 0 || m_row < m_count); standing || Next(); standing = false) {
		ibComposerNode* const row = append(nullptr, nullptr);
		if (m_tree != nullptr)
			descend(descend, *m_tree, row);
	}
	return keep;
}

void ibValueQuerySelect::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Next"),        ibT("Next()"));                    // advance the cursor
	helper.AppendFunc(ibT("Reset"),       ibT("Reset()"));                   // rewind (grouped selection)
	helper.AppendFunc(ibT("HasChildren"), ibT("HasChildren()"));             // current node is an expandable folder
	// …and WHICH BRANCH, where the totals forked (SPLIT). Both optional: no method is a flat walk, no
	// branch is every branch in order.
	helper.AppendFunc(ibT("Select"),   2, ibT("Select(method?, branch?)")); // descend into the node's child sub-selection
	helper.AppendFunc(ibT("Total"),    1, ibT("Total(name : string)"));      // grand total over the whole result
	helper.AppendFunc(ibT("Level"),       ibT("Level()"));                   // node depth (0 = grand total / flat row)
	helper.AppendFunc(ibT("Count"),       ibT("Count()"));                   // the rows / nodes, the walk staying where it is

	// Output columns are read DIRECTLY as attributes (s.ColumnName) — no Field() accessor.
	for (size_t i = 0; i < m_schema.size(); ++i)
		helper.AppendProp(m_schema[i].m_name, true, false, static_cast<std::int64_t>(i));
}

bool ibValueQuerySelect::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue,
                                    ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum) {
	case enNext:
		pvarRetValue = Next();
		return true;

	case enReset:
		if (m_tree != nullptr) {
			m_tree->Reset();
			m_row = -1;
		}
		return true;   // a forward cursor cannot rewind — re-Execute the Query to re-read

	case enCount:
		// How many rows the selection has, the walk staying where it is (#690: it was no method of its own, and LINQ's
		// Count found nothing to iterate). A tree knows its nodes already. A forward cursor does not: the first Count()
		// reads the rest into memory, the row the walk stands on included, and the walk goes on over that.
		if (m_tree != nullptr) {
			pvarRetValue = ibValue(static_cast<double>(m_tree->NodeCount()));
			return true;
		}
		if (m_flat != nullptr && m_count < 0) {
			const long row = m_row;
			ibQueryRamTable rows = ReadVisibleRows();   // counts to the end (Next)
			for (ibQueryLowering::ibQueryOutputColumn& oc : m_schema) {
				oc.m_byAlias = true;   // …now a cell of the table, by the name it is shown under
				oc.m_alias   = oc.m_name;
				oc.m_objectPrefix.Clear();
			}
			m_flat = std::make_unique<ibDataQueryResult>(std::move(rows), nullptr);
			m_row  = row;
			if (m_row >= 0)
				m_flat->Next();   // back onto the row the walk stood on - the table's first
		}
		pvarRetValue = ibValue(static_cast<double>(m_count > 0 ? m_count : 0));
		return true;

	case enLevel:   // node depth: 0 for a flat row / grand total, deeper for nested TOTALS nodes
		pvarRetValue = ibValue(static_cast<double>(m_tree != nullptr ? m_tree->Level() : 0));
		return true;

	case enHasChildren:
		pvarRetValue = (m_tree != nullptr) && m_tree->HasChildren();
		return true;

	case enSelect: {   // descend into the current node's child sub-selection (grouped); empty for a flat list
		if (m_tree == nullptr) { pvarRetValue = new ibValueQuerySelect(); return true; }
		const ibSelectKind kind = (lSizeArray >= 1 && paParams[0] != nullptr)
			? paParams[0]->ConvertToEnumValue<ibSelectKind>()
			: ibSelectKind::ibSelectKind_Direct;   // default — a direct (flat) walk of the node's children
		// ⭐⭐ …AND WHICH BRANCH OF IT — `Select(ByGroups, "ByCharacteristic")`, where the totals
		// forked (`SPLIT`). Named nothing, the walk goes THROUGH the forks in order and hands back
		// every group there is, which is what every script written before branches asks for and gets.
		const ibString branch = (lSizeArray >= 2 && paParams[1] != nullptr)
			? paParams[1]->GetString() : ibString();
		// ⭐ THE SHAPE OF THE WALK, in the journal: which level was descended from and how many rows
		// came back. "It shows one value" and "it shows the last of sixty-three" look identical in a
		// watch window, and this is the line that tells them apart without anyone guessing.
		ibSelector sub = branch.IsEmpty() ? m_tree->Select(kind) : m_tree->Select(kind, branch);
		const ibString into = branch.IsEmpty() ? ibString() : ibT(" into branch '") + branch + ibT("'");
		ibJournalInfo(ibT("query.walk"), ibT("descend from level %d%s: %ld node(s)"),
			m_tree->Level(), into, sub.NodeCount());
		pvarRetValue = new ibValueQuerySelect(std::move(sub), m_schema, m_snapshot, m_temps);
		return true;
	}

	case enTotal: {
		if (lSizeArray < 1 || m_tree == nullptr) { pvarRetValue = ibValue(); return true; }
		const ibString name = paParams[0]->GetString();
		for (const ibQueryLowering::ibQueryOutputColumn& oc : m_schema)
			if (oc.m_name.CmpNoCase(name) == 0) {
				pvarRetValue = oc.m_byAlias ? m_tree->GetTotalColumn(oc.m_alias) : m_tree->GetTotal(oc.m_col);
				return true;
			}
		return false;
	}

	default:
		return false;
	}
}

bool ibValueQuerySelect::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const std::int64_t data = m_members.GetPropData(lPropNum);   // output column index — read the cell directly
	if (data < 0 || static_cast<size_t>(data) >= m_schema.size())
		return false;
	pvarPropVal = ReadColumn(m_schema[static_cast<size_t>(data)]);
	return true;
}

bool ibValueQuerySelect::SetPropVal(const long /*lPropNum*/, const ibValue& /*varPropVal*/)
{
	return false;   // a selection is read-only
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueQueryExec, "Query", value_to_clsid("VL_QURY"));
// CREATABLE (`New TempDataManager()`) — it is a thing an author makes and holds, not something
// the platform hands back, so it registers as a value type like Query does. (The key VL_TTMG is an
// opaque body key, kept from the name it had.)
VALUE_TYPE_REGISTER(ibValueTempDataManager, "TempDataManager", value_to_clsid("VL_TTMG"));
SYSTEM_TYPE_REGISTER(ibValueQueryResult, "QueryResult", system_to_clsid("VL_QRES"));
SYSTEM_TYPE_REGISTER(ibValueQuerySelect, "QuerySelect", system_to_clsid("VL_QSEL"));
ENUM_TYPE_REGISTER(ibValueEnumQuerySelectKind, "QueryResultIteration", enum_to_clsid("EN_QSEL"));
