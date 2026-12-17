////////////////////////////////////////////////////////////////////////////
//	L4-2 — ibValueQueryable (script "Queryable"): the LINQ pushdown fold.
//	Translatable ops fold into the L3 door builder (lazy); terminals execute;
//	anything else materialises to an Array of references and re-dispatches
//	there (the RAM floor — always correct). (valueQueryable.h)
////////////////////////////////////////////////////////////////////////////

#include "valueQueryable.h"
#include "valueArray.h"                          // ibValueArray — the RAM floor container
#include "valueMap.h"                            // ibValueStructure — structure-shaped rows (no single row ref)
#include "valueTable.h"                          // ibValueModelTable — the ToValueTable materialised result

#include "backend/query/queryable.h"                              // ibBackendQueryable / ibBackendQueryColumn
#include "backend/query/queryProvider.h"                          // ibBackendQueryProvider::CanJoinOn — may the Join's inner take a temp beside it
#include "backend/query/querySelector.h"                          // ibSelector::Snapshot — ToValueTable's rows as the fast table
#include "backend/system/value/valueType.h"                       // ibValueTypeDescription::AdjustValue — an empty value of a declared type
#include "backend/query/queryReadState.h"                         // ibQueryReadState — one state for a whole pipeline
#include "backend/query/queryableFactory.h"                       // ibQueryableFactory — every source, and whose owner each is
#include "backend/metaData.h"                                     // ibMetaData::GetSourceFactory
#include "core/query/queryAST.h"              // ibQueryAstExpr — the tree a predicate lowers from
#include "backend/compiler/lambdaQueryAST.h"    // it is READ off the instructions, never stored
#include "backend/query/queryLowering.h"                          // LowerLambdaPredicate / LowerLambdaColumnPath
#include "backend/query/tempTableQueryable.h"                     // ibTempTableQueryable — wrap a RAM value-table Join argument
#include "backend/compiler/procUnitLambda.h"                      // ibValueFunction (the lambda value)
#include "backend/compiler/procUnit.h"                            // InvokeLambdaWith2Args — run the Join result-selector in RAM
#include "backend/compiler/procContext.h"                         // ibRunContext — captured-frame name lookup
#include "backend/compiler/typeCtor.h"                            // SYSTEM_TYPE_REGISTER
#include "backend/objCtor.h"                                      // ibCtorMetaValueType — the type a source's row is (Source.Type)
#include "backend/metaCollection/genericData.h"                   // the source's metaobject, asked for that type
#include "backend/backend_exception.h"
#include "core/stringTokenizer.h"                                 // ibStringTokenize — a source's name, a segment at a time

#include <optional>

namespace {

// ⭐⭐ AT THE ADDRESS THE COMPILER WORKED OUT — no search at all.
//
// The lambda body's own instruction says `frame, cell`, and that is verbatim how the INVOKED lambda
// addresses the same value: `FrameAt(k)` IS depth k+1 for the call duration — the frames it took, then
// its module's (procUnitLambda.h, Execute). So the fold reads what the interpreter would read, by the
// same coordinates, with nothing to look up. It read the taken frames alone, and a value further out —
// the module's, the global context's `SessionParameters` — was not found (2026-12-17).
//
// What this replaces ran on every fold: for each captured frame, for each local of its function, a
// case-insensitive compare of the name. Two nested loops and a string compare to re-derive a number
// that had been computed at compile time and thrown away.
bool ResolveCapturedAt(const ibValueFunction* fn, long frame, long slot, ibValue& out)
{
	const long k = frame - 1;   // frame 1 = the context the lambda was written in
	if (k < 0)
		return false;
	const ibRunContext* const ctx = fn->FrameAt((size_t)k);
	if (ctx == nullptr || ctx->m_pRefLocVars == nullptr)
		return false;
	if (slot < 0 || slot >= ctx->GetLocalCount() || ctx->m_pRefLocVars[slot] == nullptr)
		return false;
	out = *ctx->m_pRefLocVars[slot];
	return true;
}

// Resolve a captured outer local BY NAME from what the lambda took from its
// outer frames — each knows its function (m_currentFunction) whose m_listLocals
// carries name -> slot, and a slot it did not take still points at its own empty
// storage. Module-body frames (null function) are skipped; an unresolved name
// makes the whole fold bail to RAM.
//
// ⚠ STILL HERE FOR THE TREE THAT HAS NO COORDINATES: an AST that came back from an older AOT blob,
// or one the text query language built, carries a name and nothing else. A lambda compiled by this
// engine takes the road above.
bool ResolveCapturedByName(const ibValueFunction* fn, const ibString& name, ibValue& out)
{
	for (size_t k = 0; k < fn->CapturedDepth(); ++k) {
		const ibRunContext* frame = fn->CapturedAt(k);
		if (frame == nullptr || frame->m_currentFunction == nullptr)
			continue;
		for (const ibByteCode::ibByteCodeVarInfo& local : frame->m_currentFunction->m_listLocals) {
			if (local.m_strRealName.CmpNoCase(name) != 0)
				continue;
			if (local.m_slotIndex < 0 || local.m_slotIndex >= frame->GetLocalCount()
				|| frame->m_pRefLocVars[local.m_slotIndex] == &frame->m_pLocVars[local.m_slotIndex])
				return false;
			out = *frame->m_pRefLocVars[local.m_slotIndex];
			return true;
		}
	}
	return false;
}

// The members a Param reads off the value at its address (its m_path — lambdaQueryAST.cpp, OPER_GET_A), in order —
// through the interpreter's own read of `a.b` (GetPropValue): a member that is not there, or not readable, is the run's
// refusal in the run's words, not a reason to read the table into memory and let the rows find it.
void ResolveMembers(ibValue& value, const std::vector<ibString>& path)
{
	for (const ibString& member : path) {
		ibValue next;
		GetPropValue(next, value, member);
		value = next;
	}
}

// Collect every Param node of the recorded AST into the captured-value map
// (resolved AT FOLD TIME — the chain is built and consumed in one expression,
// so the values cannot drift). False = some capture did not resolve -> RAM; a member
// of one that did resolve, and is not there, is the run's refusal (ResolveMembers).
bool CollectCaptured(const ibQueryAstExpr& e, const ibValueFunction* fn,
                     std::map<ibString, ibValue>& out)
{
	if (e.m_kind == ibQueryAstExprKind::Param) {
		if (out.contains(e.m_paramName))
			return true;
		ibValue v;
		// The coordinate first — a capture is always at least one frame out, so a zero frame means
		// this node never had one (see queryAST.h) and the name is all there is. A name is one local:
		// a chain of members comes with its coordinates or not at all.
		const bool found = (e.m_capturedFrame > 0 && ResolveCapturedAt(fn, e.m_capturedFrame, e.m_capturedSlot, v))
			|| (e.m_path.empty() && ResolveCapturedByName(fn, e.m_paramName, v));
		if (!found)
			return false;
		ResolveMembers(v, e.m_path);
		out.emplace(e.m_paramName, v);
		return true;
	}
	const ibQueryAstExprPtr* children[] = { &e.m_arg, &e.m_lhs, &e.m_rhs, &e.m_low, &e.m_high, &e.m_else };
	for (const ibQueryAstExprPtr* c : children)
		if (*c && !CollectCaptured(**c, fn, out)) return false;
	for (const ibQueryAstExprPtr& i : e.m_list)
		if (i && !CollectCaptured(*i, fn, out)) return false;
	for (const auto& wt : e.m_cases) {
		if (wt.first  && !CollectCaptured(*wt.first,  fn, out)) return false;
		if (wt.second && !CollectCaptured(*wt.second, fn, out)) return false;
	}
	return true;
}

// The lambda value of a pipeline op's first argument; null when absent / not a function.
ibValueFunction* LambdaOf(ibValue** args, long n)
{
	if (n < 1 || args == nullptr || args[0] == nullptr)
		return nullptr;
	return dynamic_cast<ibValueFunction*>(args[0]->GetRef());
}

// ⭐⭐ THE QUERY TREE OF A LAMBDA, DERIVED — not stored, not serialised, not versioned.
//
// It used to be a field on the function record, written at compile time and carried through the AOT
// cache (format v14). That is a SECOND representation of a body the bytecode already holds in full,
// and it cost what a second representation always costs: a whitelist deciding what could travel,
// which silently dropped what it did not know, and a format version that had to move whenever the
// tree changed shape.
//
// It is read off the instructions instead, here, once per fold — a fold happens once per chain, not
// once per row — which is what lets the runtime's bytecode be the SLICED form: instructions and
// nothing else.
//
// Null = the body is outside the translatable subset (or has more than two parameters), and the
// step takes the RAM floor, which is always correct.
std::shared_ptr<ibQueryAstExpr> AstOf(const ibValueFunction* fn)
{
	if (fn == nullptr || fn->GetParentBc() == nullptr)
		return nullptr;
	return ibBuildLambdaQueryAstFromCode(*fn->GetParentBc(), fn->GetFuncIndex());
}

// One result row as a script value: a REFERENCE object when the source has a
// single-reference key (catalogs / documents / charts / enums), otherwise a
// STRUCTURE of every column (registers / Data.From collections) — same chain,
// different row shape.
ibValue RowValue(ibDataQueryResult& sel, const std::shared_ptr<const ibBackendQueryColumn>& refCol,
                 const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols,
                 const std::shared_ptr<const ibBackendQueryColumn>& projectCol = nullptr,
                 const ibString& projectAlias = ibEmptyString)
{
	if (!projectAlias.IsEmpty())
		return sel.GetColumn(projectAlias);   // Select(x => x.Ref.Field) — the dot-walk leaf projected AS this alias
	if (projectCol != nullptr)
		return sel.GetValue(projectCol);   // Select(x => x.Field) — the projected scalar, not the whole row
	if (refCol != nullptr)
		return sel.GetValue(refCol);
	ibValueStructure* row = new ibValueStructure();
	for (const std::shared_ptr<const ibBackendQueryColumn>& c : cols)
		if (c != nullptr) row->Insert(c->GetName(), sel.GetValue(c));
	return ibValue(row);
}

// Streaming iterator — Foreach over a Queryable reads the selection row by
// row (references or structures); Reset re-executes (the builder is by value).
class ibQueryableIteratorState : public ibValueIteratorState
{
public:
	// The builder holds its sources — a Data.From wrapper too — so its copy here keeps them for the loop.
	ibQueryableIteratorState(const ibDataQueryBuilder& builder, long take,
	                         const std::shared_ptr<const ibBackendQueryColumn>& refCol,
	                         std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols,
	                         const std::shared_ptr<const ibBackendQueryColumn>& projectCol = nullptr,
	                         const ibString& projectAlias = ibEmptyString)
		: m_builder(builder), m_take(take), m_refCol(refCol), m_cols(std::move(cols)),
		  m_projectCol(projectCol), m_projectAlias(projectAlias)
		  {}   // m_readState stays null — see queryReadState.h

	bool MoveNext(ibValue& current) override {
		if (!m_sel)
			m_sel.emplace(Run(m_builder, m_take));
		if (!m_sel->Next()) return false;
		current = RowValue(*m_sel, m_refCol, m_cols, m_projectCol, m_projectAlias);
		return true;
	}
	// Drop the cursor rather than re-open it: the next MoveNext runs the query, and a Reset that is
	// never followed by a read (the compile-time walk does exactly that) costs nothing.
	void Reset() override { m_sel.reset(); }

	// ⭐⭐ WHAT A ROW OF THIS PIPELINE LOOKS LIKE, WITHOUT READING ONE. The editor and the completion
	// walk ask a source what its element IS — that is how `foreach (row in …) { row.` and a lambda's
	// row parameter get their members — and a Queryable could not answer, so the most common shape
	// LINQ is written in got no help at all.
	//
	// It costs no query: the SHAPE is already in hand. A single-key source yields a reference (an
	// empty one of the right type says exactly as much about its members as a filled one), and every
	// other source yields a structure of the SAME columns MoveNext would fill. A projection yields
	// nothing, because a projected scalar's members depend on the value and there is none yet.
	bool PeekSample(ibValue& current) const override {
		if (!m_projectAlias.IsEmpty() || m_projectCol != nullptr)
			return false;

		if (m_refCol != nullptr) {
			const ibTypeDescription& declared = m_refCol->GetTypeValueDesc();
			if (declared.GetClsidCount() != 1)
				return false;   // composite: several shapes, and picking one would be picking for the reader

			// 🛑 THE VALUE IS MADE FROM ITS TYPE DESCRIPTION, not from the platform's ctor registry:
			// `ibValue::GetAvailableCtor` does not know application types at all, so a reference
			// column would have produced nothing — silently. AdjustValue is the door the value table
			// already uses to make an empty cell of a declared type.
			ibValue made = ibValueTypeDescription::AdjustValue(declared);
			if (made.GetType() == ibValueTypes::TYPE_EMPTY)
				return false;
			current = std::move(made);
			return true;
		}

		ibValueStructure* const row = new ibValueStructure();
		current = ibValue(row);
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : m_cols)
			if (c != nullptr)
				row->Insert(c->GetName(), ibValue());
		return true;
	}

private:
	static ibDataQueryResult Run(const ibDataQueryBuilder& builder, long take) {
		ibReadPageRequest page;
		page.m_count = take;
		return builder.Execute(page);
	}
	ibDataQueryBuilder                                       m_builder;
	long                                                     m_take;
	std::shared_ptr<const ibBackendQueryColumn>              m_refCol;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_cols;          // structure-row column set
	std::shared_ptr<const ibBackendQueryColumn>              m_projectCol;    // single-column scalar projection (null = full row)
	ibString                                                 m_projectAlias;  // dot-walk scalar projection, read by alias

	// ⭐ THE STATE THE ROWS ARE READ IN, held because THIS outlives the call that made it — a Foreach
	// draws rows long after the pipeline returned, out of a live cursor. DECLARED BEFORE m_sel on
	// purpose: members are built in declaration order, so the state is open before the cursor that
	// depends on it and closed after that cursor is gone. Null when a transaction is already open.
	//
	// Reset() re-executes and therefore reads whatever is current then — deliberately: re-running a
	// loop is a new question, not a continuation of the old one.
	std::shared_ptr<ibQueryReadState> m_readState;

	// 🛑 THE CURSOR OPENS WHEN A ROW IS ASKED FOR, NOT WHEN THE ITERATOR IS MADE. It used to run in
	// the member init list, which made `CreateIterator()` a SELECT — and the completion walk asks a
	// source for its element shape through exactly that door, so every caret press inside
	// `foreach (row in Catalogs.Goods) { row.` issued a query against the live base to learn a TYPE
	// it could read off the columns. A sample is a type, not a row (scriptComplete.cpp says so in
	// its own comment); now that is true.
	std::optional<ibDataQueryResult> m_sel;
};

} // namespace

//////////////////////////////////////////////////////////////////////
// ibValueQueryable
//////////////////////////////////////////////////////////////////////

// ⭐ WHAT TABLES LIVE IN THIS ONE IS SETTLED HERE, ONCE: of every source the application's factory holds, those whose
// owner is this table (GetOwnerQueryable) — a register's virtual tables, a document's tabular sections.
ibValueQueryable::ibValueQueryable(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& sourceName)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_queryable(queryable), m_sourceName(sourceName)
{
	m_members.Bind(this, &ibValueQueryable::FillMembers);
	m_builder.From(queryable);

	const ibMetaData* const metaData = queryable != nullptr ? queryable->GetMetaData() : nullptr;
	const ibQueryableFactory* const factory = metaData != nullptr ? metaData->GetSourceFactory() : nullptr;
	if (factory == nullptr)
		return;
	for (ibQueryableSourceDescriptor* const source : factory->GetDescriptors(ibQueryableSourceKind::Any))
		if (source->GetOwnerQueryable() == queryable)
			m_children.push_back(source);
}

// A table that takes arguments is a property AND a method of the same name: read whole, `Data.AccumulationRegisters.
// Sales.Balance`; with arguments, `.Balance(&At)` — the ones the query gives it, in its order (DescribeParameters).
void ibValueQueryable::FillMembers(ibMemberTable& helper) const
{
	ibBindLinqMethods(helper, this);
	for (size_t at = 0; at < m_children.size(); ++at) {
		const ibString table = m_children[at]->GetName().AfterLast(ibT('.'));
		helper.AppendProp(table, true, false, (long)at, eTable);
		std::vector<ibQuerySourceParameter> parameters;
		m_children[at]->DescribeParameters(parameters);
		if (parameters.empty())
			continue;
		ibString signature = table + ibT("(");
		for (size_t i = 0; i < parameters.size(); ++i)
			signature += (i == 0 ? ibString() : ibString(ibT(", "))) + parameters[i].m_name;
		helper.AppendFunc(table, (long)parameters.size(), signature + ibT(")"), (long)at, eTable);
	}
}

bool ibValueQueryable::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const long at = m_members.GetPropData(lPropNum);
	if (m_members.GetPropAlias(lPropNum) != eTable || at < 0 || at >= (long)m_children.size())
		return false;
	pvarPropVal = new ibValueQueryable(m_children[at]->CreateQueryable(nullptr, 0), m_sourceName + ibT(".") + GetPropName(lPropNum));
	return true;
}

bool ibValueQueryable::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	const long at = m_members.GetMethodData(lMethodNum);
	if (m_members.GetMethodAlias(lMethodNum) != eTable || at < 0 || at >= (long)m_children.size())
		return ibValueDynamicMembers::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
	pvarRetValue = new ibValueQueryable(m_children[at]->CreateQueryable(paParams, lSizeArray),
		m_sourceName + ibT(".") + GetMethodName(lMethodNum));
	return true;
}

ibValueQueryable* ibValueQueryable::CloneLink() const
{
	ibValueQueryable* link = new ibValueQueryable();
	link->m_queryable   = m_queryable;
	link->m_sourceName  = m_sourceName;
	link->m_builder     = m_builder;
	link->m_take         = m_take;
	link->m_projectCol   = m_projectCol;
	link->m_projectAlias = m_projectAlias;
	link->m_ops          = m_ops;
	return link;
}

std::shared_ptr<const ibBackendQueryColumn> ibValueQueryable::RowReferenceColumn() const
{
	if (m_queryable == nullptr)
		return nullptr;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> pk = m_queryable->GetPrimaryKeyColumns();
	return pk.size() == 1 ? pk.front() : nullptr;   // composite key (register) = no single row reference
}

ibDataQueryResult ibValueQueryable::ExecuteAccumulated() const
{
	ibReadPageRequest page;
	page.m_count = m_take;   // 0 = all rows
	return m_builder.Execute(page);
}

std::shared_ptr<const ibBackendQueryable> ibValueQueryable::AsSource() const
{
	// Wrap the accumulated builder (From / Join / Where — SELECT * over the restricted rows) as a
	// subquery source the L3 door can read FROM. The copy holds every source the builder does, a
	// Data.From wrapper too, so the subquery is SELF-CONTAINED and outlives this value.
	ibDataQueryBuilder inner = m_builder;
	inner.WithAccessPolicy(nullptr);   // a subquery inside an already-enforced query — no RLS re-entry
	return std::make_shared<ibSubqueryQueryable>(inner, m_take);
}

ibString ibValueQueryable::GetString() const
{
	if (m_ops.empty())
		return ibString::Format(ibT("Queryable(%s)"), m_sourceName);
	ibString ops;
	for (const ibString& op : m_ops)
		ops += (ops.IsEmpty() ? ibT("") : ibT(", ")) + op;
	return ibString::Format(ibT("Queryable(%s | %s)"), m_sourceName, ops);
}

void ibValueQueryable::MaterialiseThenRam(ibLinqMethod method, ibValue& ret, ibValue** args, long n,
	const ibChar* why)
{
	// ⭐⭐ AND IT SAYS SO. Dropping to RAM changes what this step COSTS — every row leaves the
	// database and the op runs over the materialised set — and it used to happen in silence, at five
	// different call sites. One line, here, because here is where they all arrive: which op fell,
	// why, and off which source. Said at INFO: a diagnostic must never interrupt the person (a
	// warning in this engine comes back as a modal dialog).
	ibString opName = ibString::Format(ibT("#%d"), (int)method);
	for (const ibValue::ibLinqMethodInfo& info : ibValue::GetLinqMethodTable())
		if (info.id == method) { opName = info.name; break; }

	// GetString already spells the pipeline as it stands — `Queryable(source | Where, OrderBy)` —
	// so the line says WHICH query fell to RAM, not just which verb.
	ibJournalInfo(ibT("linq"), ibT("%s runs in RAM: %s [%s]"), opName, why, GetString());

	// The RAM floor: stream the ACCUMULATED query into an Array (references for
	// single-key sources, structures otherwise — folded Where/OrderBy/Take stay
	// server-side), then run the op there with the ordinary RAM machinery.
	std::shared_ptr<const ibBackendQueryColumn> refCol = RowReferenceColumn();
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = m_queryable->GetQueryColumns();
	ibValueArray* arr = new ibValueArray();
	ibValue host(arr);   // owns via TYPE_REFFER for the dispatch below
	ibDataQueryResult sel = ExecuteAccumulated();
	while (sel.Next())
		arr->Add(RowValue(sel, refCol, cols, m_projectCol, m_projectAlias));
	host.DispatchLinqMethod(method, ret, args, n);
}

bool ibValueQueryable::JoinPushDown(ibValue& ret, ibValue** args, long n)
{
	// --- arg shape: Join(inner, leftKey, rightKey, projection) -------------------
	if (n < 4 || args == nullptr)
		return false;
	for (long i = 0; i < 4; ++i)
		if (args[i] == nullptr) return false;

	ibValueFunction* leftKeyFn  = nullptr; args[1]->ConvertToValue(leftKeyFn);
	ibValueFunction* rightKeyFn = nullptr; args[2]->ConvertToValue(rightKeyFn);
	ibValueFunction* projFn     = nullptr; args[3]->ConvertToValue(projFn);
	// a non-lambda key / projection -> the RAM floor.
	if (leftKeyFn == nullptr || rightKeyFn == nullptr || projFn == nullptr)
		return false;

	// --- resolve the inner source to a queryable leaf ----------------------------
	// inner is either ANOTHER queryable (taken BARE — its own folds aren't transferred into
	// the join node, so a folded inner would silently lose them) OR a RAM value table, which
	// we wrap as a computed leaf (ibTempTableQueryable, exactly like Data.From), which the
	// composer joins in a base in memory. Anything else
	// (an arbitrary collection / a folded queryable) -> the RAM floor (ibValueJoinState).
	std::shared_ptr<const ibBackendQueryable>   innerQ;
	std::shared_ptr<const ibBackendQueryColumn> innerRef;              // single row reference, or null = structure rows
	ibValueQueryable* iq = nullptr;
	if (args[0]->ConvertToValue(iq)) {
		if (iq->m_queryable == nullptr)            return false;
		if (iq->m_take != 0 || !iq->m_ops.empty()) return false;   // bare only
		innerQ   = iq->m_queryable;
		innerRef = iq->RowReferenceColumn();
	} else {
		ibValueModelTable* tbl = nullptr;
		if (!args[0]->ConvertToValue(tbl) || tbl == nullptr)
			return false;                                          // not a queryable, not a value table -> RAM
		innerQ = std::make_shared<ibTempTableQueryable>(*args[0]);   // RAM table as a computed leaf; innerRef stays null -> structure rows
	}

	// --- source gates ------------------------------------------------------------
	// Self-join is ambiguous in the column model (same leaf) -> RAM. Either side may be
	// reference-keyed (catalog / document) OR structure-shaped (register / Data.From / a
	// wrapped table): the row is reconstructed per side below, so no single-PK requirement.
	if (m_queryable == nullptr || innerQ == nullptr) return false;
	if (m_queryable == innerQ)                       return false;

	// --- outer folded-state gate -------------------------------------------------
	// Outer may carry a Where (it rides the join as a filter on its side); NOT OrderBy / Take — those
	// reshape the order / row set BEFORE the join, which this path does not reproduce
	// server-side.
	if (m_take != 0)                                 return false;
	for (const ibString& op : m_ops)
		if (op.StartsWith(ibT("OrderBy")))           return false;

	// --- key selectors -> ONE join column each -----------------------------------
	// Same recorded AST the text language lowers; a computed / multi-segment key
	// lowers to != 1 column -> the RAM floor.
	std::shared_ptr<ibQueryAstExpr> leftAst  = AstOf(leftKeyFn);
	std::shared_ptr<ibQueryAstExpr> rightAst = AstOf(rightKeyFn);
	if (!leftAst || !rightAst) return false;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> lcols =
		ibQueryLowering::LowerLambdaColumnPath(m_queryable, *leftAst);
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> rcols =
		ibQueryLowering::LowerLambdaColumnPath(innerQ, *rightAst);
	if (lcols.size() != 1 || rcols.size() != 1 || lcols.front() == nullptr || rcols.front() == nullptr)
		return false;

	// --- per-side projection plan -------------------------------------------------
	// A reference-keyed side projects JUST its row-reference column (the projection reads
	// attributes through the rehydrated reference, lazily); a structure-shaped side
	// projects ALL its columns (the row is a structure of them) — exactly the two shapes
	// an ibValueQueryable row takes (RowValue). Distinct alias prefixes ("o"/"i") keep the
	// two sides apart in the select list; read back BY ALIAS, whichever base the statement ran in.
	std::shared_ptr<const ibBackendQueryColumn> outerRef = RowReferenceColumn();

	ibValueQueryable* link = CloneLink();          // carries outer From + folded Where
	ibValue           linkOwner(link);             // own the transient link for this scope
	link->m_builder.Join(innerQ, lcols.front(), rcols.front(), ibQueryJoinKind::Inner);

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> outerCols, innerCols;
	std::vector<ibString>                                    outerAlias, innerAlias;
	auto plan = [](const std::shared_ptr<const ibBackendQueryColumn>& refCol, const std::shared_ptr<const ibBackendQueryable>& q, const ibString& pfx,
	               std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols, std::vector<ibString>& alias) {
		if (refCol != nullptr) {
			cols.push_back(refCol);
			alias.push_back(pfx + ibT("ref"));
			return;
		}
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> all = q->GetQueryColumns();
		for (size_t i = 0; i < all.size(); ++i) {
			if (all[i] == nullptr) continue;
			cols.push_back(all[i]);
			alias.push_back(pfx + ibString::Format(ibT("%lu"), (unsigned long) i));
		}
	};
	plan(outerRef, m_queryable,        ibT("o"), outerCols, outerAlias);
	plan(innerRef, innerQ, ibT("i"), innerCols, innerAlias);
	if (outerCols.empty() || innerCols.empty())
		return false;   // a source with no projectable columns -> RAM
	for (size_t i = 0; i < outerCols.size(); ++i) link->m_builder.Select(outerCols[i], outerAlias[i]);
	for (size_t i = 0; i < innerCols.size(); ++i) link->m_builder.Select(innerCols[i], innerAlias[i]);

	// --- execute (the base's statement, or a base in memory's — the composer decides) --
	ibReadPageRequest page;                        // outer Take gated out -> all joined rows
	ibDataQueryResult sel = link->m_builder.Execute(page);

	// --- result-selector in RAM over the reconstructed (outer, inner) rows -------
	// One row per side: the rehydrated reference cell (reference-keyed source) OR a
	// structure of the side's projected columns — matching RowValue, so the projection
	// lambda sees the same shapes it would on the RAM floor.
	auto rowOf = [&sel](const std::shared_ptr<const ibBackendQueryColumn>& refCol,
	                    const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols,
	                    const std::vector<ibString>& alias) -> ibValue {
		if (refCol != nullptr)
			return sel.GetColumn(alias.front());   // the rehydrated reference cell
		ibValueStructure* st = new ibValueStructure();
		for (size_t i = 0; i < cols.size(); ++i)
			st->Insert(cols[i]->GetName(), sel.GetColumn(alias[i]));
		return ibValue(st);
	};

	ibValueArray* out = new ibValueArray();
	ibValue       result(out);                     // own immediately (exception-safe)
	while (sel.Next()) {
		ibValue  outerRow = rowOf(outerRef, outerCols, outerAlias);
		ibValue  innerRow = rowOf(innerRef, innerCols, innerAlias);
		ibValue  projected;
		ibValue* projArgs[2] = { &outerRow, &innerRow };
		if (!InvokeLambda(*args[3], projArgs, 2, projected))
			return false;                          // gated unreachable; RAM floor re-runs if hit
		out->Add(projected);
	}
	ret = result;
	return true;
}

bool ibValueQueryable::TryJoinThroughL3(ibValue& receiver, ibValue& ret, ibValue** args, long n)
{
	// Layer 2 — the RAM-receiver entry, dispatched from the base LINQ switch when `.Join()`
	// is called on a value table (a non-queryable receiver). It is worth routing to L3 ONLY
	// when the INNER argument is a REAL DB queryable: that table is read only for the keys the
	// RAM receiver holds. (A RAM ⋈ RAM join gains nothing from it -> stay on the RAM
	// hash-join.)
	if (n < 4 || args == nullptr || args[0] == nullptr)
		return false;
	ibValueQueryable* innerQV = nullptr;
	if (!args[0]->ConvertToValue(innerQV) || innerQV->GetQueryable() == nullptr)
		return false;
	if (!innerQV->GetQueryable()->GetProvider().CanJoinOn(nullptr /* the base's statement */))
		return false;   // inner not a table of this base (computed, or another connection's) -> nothing to narrow -> RAM hash-join

	// The receiver must be a value table we can wrap as a computed leaf (an arbitrary RAM
	// collection — array of structures / references — stays on the RAM hash-join).
	ibValueModelTable* tbl = nullptr;
	if (!receiver.ConvertToValue(tbl) || tbl == nullptr)
		return false;

	// Wrap the receiver as a queryable and REUSE the queryable-side push-down: the wrapped
	// RAM table is the OUTER (computed) leaf, the inner DB queryable is args[0]. The composer
	// joins them in a base in memory, the inner read for the outer's keys. leftKey / rightKey /
	// projection map 1:1 onto JoinPushDown's outer / inner / result-selector.
	ibValueQueryable wrapped(std::make_shared<ibTempTableQueryable>(ibValue(&receiver), innerQV->GetQueryable()->GetMetaData()),
	                         ibT("Join"));   // its references are read in the application of the side it joins
	return wrapped.JoinPushDown(ret, args, n);
}

void ibValueQueryable::DispatchLinqMethod(ibLinqMethod method, ibValue& ret, ibValue** args, long n)
{
	using M = ibLinqMethod;

	if (m_queryable == nullptr)
		ibBackendRuntimeException::Error(_("Queryable: the source is not initialised"));

	// ⭐ ONE STATE OF THE DATA FOR THE WHOLE PIPELINE. A terminal here is rarely one read: a join the
	// server would not take is stitched from two, a computed source is materialised, an untranslatable
	// step falls to the RAM floor and reads again. Under read-committed those are separate moments,
	// and a pipeline can then answer out of two different states at once. This is the same holder the
	// text query door and the composer use; null when a transaction is already open.
	//
	// ⚠ THE ITERATOR TAKES ITS OWN SHARE, and must: this local ends with the call, while the iterator
	// hands rows out afterwards from a live cursor. See where it is built below.
	const std::shared_ptr<ibQueryReadState> readsOneState;   // ⛔ NOT OPENED — see queryReadState.h

	switch (method) {

	case M::Where: {
		ibValueFunction* fn = LambdaOf(args, n);
		if (fn == nullptr)
			ibBackendRuntimeException::Error(_("Queryable.Where: a function argument is required"));
		if (std::shared_ptr<ibQueryAstExpr> ast = AstOf(fn)) {
			std::map<ibString, ibValue> captured;
			if (CollectCaptured(*ast, fn, captured)) {
				if (ibQueryPredicatePtr pred = ibQueryLowering::LowerLambdaPredicate(m_queryable, *ast, captured)) {
					ibValueQueryable* link = CloneLink();
					link->m_builder.Where(pred);
					link->m_ops.push_back(ibT("Where"));
					ret = link;
					return;
				}
			}
		}
		// The predicate could not be lowered: either the lambda recorded no query tree (the compile
		// journal says which construct stopped it) or a captured name was not found in any frame.
		MaterialiseThenRam(method, ret, args, n,
			ibT("the predicate does not lower to SQL - see the compile line for this lambda"));
		return;
	}

	case M::OrderBy:
	case M::OrderByDescending: {
		ibValueFunction* fn = LambdaOf(args, n);
		const bool ascending = (method == M::OrderBy);
		if (fn != nullptr) {
			if (std::shared_ptr<ibQueryAstExpr> ast = AstOf(fn)) {
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols =
					ibQueryLowering::LowerLambdaColumnPath(m_queryable, *ast);
				if (!cols.empty()) {
					ibValueQueryable* link = CloneLink();
					if (cols.size() == 1) link->m_builder.OrderBy(cols.front(), ascending);
					else                  link->m_builder.OrderBy(cols, ascending);
					link->m_ops.push_back(ascending ? ibT("OrderBy") : ibT("OrderByDescending"));
					ret = link;
					return;
				}
			}
		}
		MaterialiseThenRam(method, ret, args, n,
			ibT("the sort key is not a plain column of this source"));
		return;
	}

	case M::Take: {
		if (n < 1 || args == nullptr || args[0] == nullptr)
			ibBackendRuntimeException::Error(_("Queryable.Take: a row count is required"));
		const long count = args[0]->GetInteger();
		if (count <= 0)
			ibBackendRuntimeException::Error(_("Queryable.Take: the row count must be positive"));
		ibValueQueryable* link = CloneLink();
		link->m_take = (m_take > 0 && m_take < count) ? m_take : count;
		link->m_ops.push_back(ibString::Format(ibT("Take %ld"), count));
		ret = link;
		return;
	}

	case M::Count: {
		// Server-side COUNT(*) over the folded filter; an explicit Take caps it.
		ibDataQueryBuilder b = m_builder;
		b.Count(ibT("cnt"));
		ibDataQueryResult r = b.SelectAggregate();
		long count = r.Next() ? r.GetColumn(ibT("cnt")).GetInteger() : 0;
		if (m_take > 0 && count > m_take)
			count = m_take;
		ret = ibValue(ibNumber(count));
		return;
	}

	case M::Any: {
		// One-row probe — no aggregate round-trip needed.
		ibReadPageRequest page;
		page.m_count = 1;
		ibDataQueryResult sel = m_builder.Execute(page);
		ret = ibValue(sel.Next());
		return;
	}

	case M::First:
	case M::FirstOrDefault: {
		ibReadPageRequest page;
		page.m_count = 1;
		ibDataQueryResult sel = m_builder.Execute(page);
		if (sel.Next()) ret = RowValue(sel, RowReferenceColumn(), m_queryable->GetQueryColumns(), m_projectCol, m_projectAlias);
		else            ret = ibValue();   // empty selection -> Undefined (both variants, v1)
		return;
	}

	case M::ToArray: {
		std::shared_ptr<const ibBackendQueryColumn> refCol = RowReferenceColumn();
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols = m_queryable->GetQueryColumns();
		ibValueArray* arr = new ibValueArray();
		ibDataQueryResult sel = ExecuteAccumulated();
		while (sel.Next())
			arr->Add(RowValue(sel, refCol, cols, m_projectCol, m_projectAlias));
		ret = arr;
		return;
	}

	case M::ToValueTable: {
		// Materialise into the BUILT-IN value table (ibValueModelTable): every column of
		// the source becomes a typed table column — the result is UI-bindable and
		// round-trips straight back through Data.From.
		//
		// 🛑⭐⭐ THE TABLE IS HELD WHILE ITS ROWS ARE MADE (ibQueryRamTable::ToValueTable). Since 7090aa6f
		// (2026-09-09) a return line HOLDS its model (tabularModel.h, HoldOwnerModel) — the right fix for a row
		// outliving a temporary table. Its other face was the loop that stood here: a table fresh from `new` has
		// refcount 0, the first GetRowAt takes it to 1, and `wxDELETE(line)` brings it back to 0 — which DELETES
		// THE TABLE, so the second row is written into freed memory. MEASURED 2026-09-10:
		// `Data.Catalogs.Goods.ToValueTable()` on a nine-row catalog took the whole application down; the same rows
		// iterated by foreach came back fine.
		ibDataQueryResult sel = ExecuteAccumulated();
		sel.SetMaterialiseColumns(m_queryable->GetQueryColumns());
		ret = sel.Select().Snapshot().ToValueTable();
		return;
	}

	case M::Join: {
		// Try the L3 push-down (DB⋈DB through the door); on anything outside the v1
		// slice fall to the RAM floor — the unchanged ibValueJoinState path.
		if (JoinPushDown(ret, args, n))
			return;
		MaterialiseThenRam(method, ret, args, n,
			ibT("the join could not be folded into the query - see JoinPushDown"));
		return;
	}

	case M::Select: {
		// v1: a scalar projection lowers server-side — the read then yields the projected value
		// per row instead of the whole row. A plain column (x => x.Field) reads by pointer
		// (m_projectCol); a DOT-WALK leaf (x => x.Ref.Field) is projected onto the door via
		// SelectPath AS an alias (m_projectAlias) and read back by name. An arithmetic / CASE
		// projection (x => x.A * 2, x => IIF(c, a, b)) lowers as a computed output column (SelectExpr).
		// A structure (x => new {A, B}) or a projection CHAINED onto an existing scalar projection
		// (the lambda would run over the scalar, not the row) is not yet lowerable -> the RAM floor.
		const bool alreadyProjected = (m_projectCol != nullptr) || !m_projectAlias.IsEmpty();
		if (!alreadyProjected) {
			ibValueFunction* fn = LambdaOf(args, n);
			if (fn != nullptr) {
				if (std::shared_ptr<ibQueryAstExpr> ast = AstOf(fn)) {
					const std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols =
						ibQueryLowering::LowerLambdaColumnPath(m_queryable, *ast);
					if (cols.size() == 1 && cols.front() != nullptr) {
						ibValueQueryable* link = CloneLink();
						link->m_projectCol = cols.front();       // plain column — read by pointer
						link->m_ops.push_back(ibT("Select"));
						ret = link;
						return;
					}
					if (cols.size() > 1) {                        // dot-walk leaf — project through the door
						ibValueQueryable* link = CloneLink();
						const ibString alias = ibT("__proj");
						link->m_builder.SelectPath(cols, alias);
						link->m_projectAlias = alias;
						link->m_ops.push_back(ibT("Select"));
						ret = link;
						return;
					}
					// arithmetic / CASE projection (x => x.A * 2, x => IIF(c, a, b)) — a computed
					// output column lowered server-side, read back by its alias like a dot-walk leaf.
					std::map<ibString, ibValue> captured;
					if (CollectCaptured(*ast, fn, captured)) {
						if (ibQueryColumnExprPtr projExpr = ibQueryLowering::LowerLambdaColumnExpr(m_queryable, *ast, captured)) {
							ibValueQueryable* link = CloneLink();
							const ibString alias = ibT("__proj");
							link->m_builder.SelectExpr(projExpr, alias);
							link->m_projectAlias = alias;
							link->m_ops.push_back(ibT("Select"));
							ret = link;
							return;
						}
					}
				}
			}
		}
		MaterialiseThenRam(method, ret, args, n,
			ibT("the projection is not a column or a dot-walk this source can answer"));
		return;
	}

	default:
		// GroupBy / Skip / Distinct / Contains / ... — the RAM floor: the folded
		// prefix still runs server-side, the rest runs over the materialised refs.
		MaterialiseThenRam(method, ret, args, n,
			ibT("this operator has no server-side form yet (GroupBy / Skip / Distinct / aggregates / set ops)"));
		return;
	}
}

namespace {

// …AND A LOOP'S: the value is read where the compiler put it — this frame, this cell (queryAST.h,
// m_capturedFrame / m_capturedSlot) — and goes to the lowering as the lambda's do, a parameter by the
// Param's name. The tree is the core's and holds constants as the text writes them, so a run's value
// (a reference among them) is not put in it.
//
// False = something is not readable from here, and the caller leaves the filter to the loop. A member the value
// does not have is the refusal the loop's first row would make, made here (ResolveMembers).
bool CollectCaptured(const ibQueryAstExpr& e, const ibRunContext* frame, std::map<ibString, ibValue>& out)
{
	if (e.m_kind == ibQueryAstExprKind::Param) {
		if (frame == nullptr || frame->m_pRefLocVars == nullptr)
			return false;
		if (e.m_capturedFrame != 0)
			return false;                       // an outer frame: not this loop's business
		if (e.m_capturedSlot < 0 || e.m_capturedSlot >= frame->GetLocalCount())
			return false;
		const ibValue* const cell = frame->m_pRefLocVars[e.m_capturedSlot];
		if (cell == nullptr)
			return false;
		ibValue v = *cell;
		ResolveMembers(v, e.m_path);
		out.emplace(e.m_paramName, v);
		return true;
	}
	const ibQueryAstExprPtr* children[] = { &e.m_arg, &e.m_lhs, &e.m_rhs, &e.m_low, &e.m_high, &e.m_else };
	for (const ibQueryAstExprPtr* c : children)
		if (*c && !CollectCaptured(**c, frame, out)) return false;
	for (const ibQueryAstExprPtr& i : e.m_list)
		if (i && !CollectCaptured(*i, frame, out)) return false;
	for (const ibQueryAstExprPtr& i : e.m_args)
		if (i && !CollectCaptured(*i, frame, out)) return false;
	return true;
}

} // namespace

bool ibValueQueryable::NarrowByInstructions(const ibByteCode& byteCode, long from, long to,
	const ibParamRunUnit& rowSlot, const ibParamRunUnit& resultSlot, const ibRunContext* frame)
{
	if (m_queryable == nullptr)
		return false;

	// ⭐⭐ THE TREE IS READ, NOT FETCHED. The loop's predicate is a stretch of ordinary instructions,
	// and the same def-use walk that answers the caret turns it into the query tree — so a chain
	// compiled as a loop reaches the database with nothing stored for it anywhere. See
	// OPER_LINQ_NARROW.
	ibString refused;
	const std::shared_ptr<ibQueryAstExpr> ast =
		ibBuildQueryAstFromRange(byteCode, from, to, rowSlot, resultSlot, &refused);
	if (!ast) {
		// Ordinary, and worth saying once: this is the difference between a server-side filter and
		// streaming every row to be filtered here.
		ibJournalInfo(ibT("linq"), ibT("%s: the loop's filter stays in RAM: %s"),
			m_sourceName, refused.IsEmpty() ? ibString(ibT("(no reason)")) : refused);
		return false;
	}

	// A capture is read where the compiler put it, and handed to the lowering as a parameter.
	std::map<ibString, ibValue> captured;
	if (!CollectCaptured(*ast, frame, captured))
		return false;

	const ibQueryPredicatePtr pred =
		ibQueryLowering::LowerLambdaPredicate(m_queryable, *ast, captured);
	if (!pred) {
		ibJournalInfo(ibT("linq"), ibT("%s: the loop's filter does not lower to SQL"), m_sourceName);
		return false;
	}

	// Narrowed IN PLACE: the loop is about to iterate this very value, so there is no new link to
	// hand back and nobody to hand it to.
	m_builder.Where(pred);
	m_ops.push_back(ibT("Where"));
	return true;
}

void ibValueQueryable::LockByInstructions(const ibByteCode& byteCode, long from, long to,
	const ibParamRunUnit& rowSlot, const ibParamRunUnit& resultSlot, ibQueryLockModeAst mode, const ibRunContext* frame)
{
	// ⭐⭐ THE BLOCK'S `lock` IS THE PACKAGE'S LOCK — `LOCK <this source> WHERE <the where before it>`, run as one, so
	// the table, its keys and the transaction that keeps them are told by the one step (queryLock.cpp). The source
	// is named as a query names it; a value table handed in (`From`) has no such name, and no table of the base.
	ibQueryAstLock lock;
	lock.m_mode = mode;
	lock.m_select = std::make_shared<ibQuerySelect>();
	ibQuerySelect& held = *lock.m_select;
	held.m_from.m_name = ibStringTokenize(m_sourceName, ibT("."));
	if (m_queryable == nullptr || held.m_from.m_name.size() < 2)
		ibBackendRuntimeException::Error(_("lock holds tables of the base, and '%s' is not one"), m_sourceName);

	// No `where` before it: nothing narrows the key, and the table is held whole — as a LOCK with no WHERE.
	std::map<ibString, ibValue> captured;
	if (from < to) {
		ibString refused;
		held.m_where = ibBuildQueryAstFromRange(byteCode, from, to, rowSlot, resultSlot, &refused);
		if (!held.m_where)
			ibBackendRuntimeException::Error(_("lock is keyed by the where before it, and that where does not read as a query's condition: %s"),
				refused.IsEmpty() ? ibString(ibT("(no reason)")) : refused);
		if (!CollectCaptured(*held.m_where, frame, captured))
			ibBackendRuntimeException::Error(_("lock is keyed by the where before it, and a value that where reads is not "
				"a plain variable of this procedure"));
	}

	// The package finds the source by its name in the application in scope, and a block opens none: a New Query
	// opens its session's (valueQuery.cpp), the composer its own. This source knows whose it is — left to the base
	// factory, where no catalog registers, the name was "unknown metaobject kind 'Catalog'" (2026-11-26).
	const ibMetaData* application = m_queryable->GetMetaData();
	if (application == nullptr)
		application = ibSourceMetaDataScope::Get();
	const ibSourceMetaDataScope resolveAgainst(application);

	ibQueryPackage package;
	package.m_statements.emplace_back();
	package.m_statements.back().m_lock = std::make_shared<ibQueryAstLock>(std::move(lock));
	ibQueryLowering::ExecutePackage(package, captured);
}

std::shared_ptr<ibValueIteratorState> ibValueQueryable::CreateIterator()
{
	if (m_queryable == nullptr)
		return nullptr;
	// References for single-key sources, structure rows otherwise (registers / Data.From).
	return std::make_shared<ibQueryableIteratorState>(
		m_builder, m_take, RowReferenceColumn(), m_queryable->GetQueryColumns(), m_projectCol, m_projectAlias);
}

//////////////////////////////////////////////////////////////////////
// ibValueQueryDecorator — universal query decorator (Join / Where fold straight into the target)
//////////////////////////////////////////////////////////////////////

// Optional ON comparison for a decorator Join — default equality; a theta ON (s.Date >= a.From).
static ibJoinCompareOp JoinOpFromString(const ibString& s)
{
	if (s == ibT("<>") || s == ibT("!=")) return ibJoinCompareOp::Ne;
	if (s == ibT("<"))                    return ibJoinCompareOp::Lt;
	if (s == ibT("<="))                   return ibJoinCompareOp::Le;
	if (s == ibT(">"))                    return ibJoinCompareOp::Gt;
	if (s == ibT(">="))                   return ibJoinCompareOp::Ge;
	return ibJoinCompareOp::Eq;   // "=" / anything else
}

// Map a `restrict` ON predicate's Compare op (from its AST) to the join's ON comparison.
static ibJoinCompareOp JoinOpFromCompare(ibQueryCompareOp c)
{
	switch (c) {
	case ibQueryCompareOp::Ne: return ibJoinCompareOp::Ne;
	case ibQueryCompareOp::Lt: return ibJoinCompareOp::Lt;
	case ibQueryCompareOp::Le: return ibJoinCompareOp::Le;
	case ibQueryCompareOp::Gt: return ibJoinCompareOp::Gt;
	case ibQueryCompareOp::Ge: return ibJoinCompareOp::Ge;
	default:                   return ibJoinCompareOp::Eq;
	}
}

ibValueQueryDecorator::ibValueQueryDecorator(ibDataQueryBuilder* target, const std::shared_ptr<const ibBackendQueryable>& source, const ibString& sourceName)
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE), m_target(target), m_source(source), m_sourceName(sourceName)
{
	// No own builder, no policy dance: the target IS the (already policy-nulled) main query, so folding
	// Join/Where in here and running it does NOT re-enter the policy — no recursion.
}

ibString ibValueQueryDecorator::GetString() const
{
	return ibString::Format(ibT("QueryDecorator(%s)"), m_sourceName);
}

// RLS folds ONLY dot-walk conditions; mark each lowered LEAF so the provider renders it as a correlated
// EXISTS (a semi-join that FILTERS once/zero per row, never multiplies) on READS too — matching the write
// path — instead of a projection JOIN. Behavioural tag on the condition (ibQueryCondition::m_asExists);
// takes effect only for a dot-walk leaf (the provider gates on `!m_path.empty()`), a plain leaf is inert.
static void ibMarkRestrictExists(const ibQueryPredicatePtr& pred)
{
	if (!pred)
		return;
	if (pred->m_kind == ibQueryPredicateKind::Leaf)
		pred->m_leaf.m_asExists = true;
	for (const ibQueryPredicatePtr& child : pred->m_children)
		ibMarkRestrictExists(child);
}

// The join ON operator (ibJoinCompareOp) as a filter operator (ibQueryFilterOp) — the semi-join correlation
// stores the latter (the provider's FilterOpToBinOp renders it), so a `restrict … join … on s.k <op> a.k`
// carries its comparison into the EXISTS correlation, not just Eq.
static ibQueryFilterOp ibJoinCompareToFilterOp(ibJoinCompareOp op)
{
	switch (op) {
	case ibJoinCompareOp::Ne: return ibQueryFilterOp::NotEqual;
	case ibJoinCompareOp::Lt: return ibQueryFilterOp::Less;
	case ibJoinCompareOp::Le: return ibQueryFilterOp::LessEqual;
	case ibJoinCompareOp::Gt: return ibQueryFilterOp::Greater;
	case ibJoinCompareOp::Ge: return ibQueryFilterOp::GreaterEqual;
	default:                   return ibQueryFilterOp::Equal;
	}
}

void ibValueQueryDecorator::DispatchLinqMethod(ibLinqMethod method, ibValue& ret, ibValue** args, long n)
{
	using M = ibLinqMethod;
	if (m_source == nullptr || m_target == nullptr)
		ibBackendRuntimeException::Error(_("QueryDecorator: not initialised"));

	// The decorator is a pipeline door of its own, so it needs the same guarantee — see the note in
	// ibValueQueryable::DispatchLinqMethod. Nested: whichever door is entered first opens it and the
	// inner one finds it already open, which is exactly the intent.
	const std::shared_ptr<ibQueryReadState> readsOneState;   // ⛔ NOT OPENED — see queryReadState.h

	switch (method) {

	case M::Where: {
		// Where(predicate) — folds a filter straight into the TARGET query (lazy). The predicate lowers
		// against the decorated SOURCE (its columns), same as the classic queryable's Where.
		ibValueFunction* fn = LambdaOf(args, n);
		if (fn == nullptr)
			ibBackendRuntimeException::Error(_("QueryDecorator.Where: a function argument is required"));
		std::shared_ptr<ibQueryAstExpr> ast = AstOf(fn);
		std::map<ibString, ibValue> captured;
		if (ast && CollectCaptured(*ast, fn, captured)) {
			if (ibQueryPredicatePtr pred = ibQueryLowering::LowerLambdaPredicate(m_source, *ast, captured)) {
				ibMarkRestrictExists(pred);   // RLS dot-walk lowers as a correlated EXISTS on reads too — filter, not JOIN
				m_target->Where(pred);
				ret = new ibValueQueryDecorator(m_target, m_source, m_sourceName);   // chain: same target
				return;
			}
		}
		ibBackendRuntimeException::Error(_("QueryDecorator.Where: the condition cannot be lowered to SQL"));
		return;
	}

	case M::Join: {
		// Join(inner, onCond)                        — the `restrict` form: ONE `(s, a) => s.k <op> a.k`
		//   lambda; its Compare AST splits into left key (vs source) + right key (vs inner) + op.
		// Join(inner, leftKey, rightKey [, opString]) — the explicit LINQ form: separate key selectors,
		//   op as a string 4th arg.
		// inner is a FULL classic ibValueQueryable (Data.Catalogs.X / Data.Registers.Y — its own
		// Where/folds ride along) OR a computed value table (a pre-selected set: "execute a query
		// then join its data"), read in a base in memory. The query still pages.
		if (n < 2 || args == nullptr || args[0] == nullptr || args[1] == nullptr)
			ibBackendRuntimeException::Error(_("QueryDecorator.Join: expects (source, onCond) or (source, leftKey, rightKey [, op])"));

		std::shared_ptr<const ibBackendQueryable> innerBase;     // right-key lowers against this
		std::shared_ptr<const ibBackendQueryable> innerSource;   // the source we join
		ibValueQueryable* innerQ = nullptr;
		if (args[0]->ConvertToValue(innerQ) && innerQ != nullptr && innerQ->GetQueryable() != nullptr) {
			innerBase   = innerQ->GetQueryable();
			innerSource = innerQ->AsSource();                            // carries the inner's OWN Where / folds
		} else {
			ibValueModelTable* tbl = nullptr;
			if (!args[0]->ConvertToValue(tbl) || tbl == nullptr)
				ibBackendRuntimeException::Error(_("QueryDecorator.Join: the first argument must be a Data source or a value table"));
			innerSource = std::make_shared<ibTempTableQueryable>(*args[0]);   // computed set -> DB temp table
			innerBase   = innerSource;
		}

		// Resolve the join to left key (vs source) + right key (vs inner) + op — from ONE ON predicate
		// (the `restrict` form) or from the explicit key-selector arguments.
		std::shared_ptr<ibQueryAstExpr> leftAst, rightAst;
		ibJoinCompareOp op = ibJoinCompareOp::Eq;
		if (n == 2) {
			ibValueFunction* onFn = nullptr; args[1]->ConvertToValue(onFn);
			std::shared_ptr<ibQueryAstExpr> onAst = onFn ? AstOf(onFn) : nullptr;
			if (!onAst || onAst->m_kind != ibQueryAstExprKind::Compare || !onAst->m_lhs || !onAst->m_rhs)
				ibBackendRuntimeException::Error(_("QueryDecorator.Join: the ON must be an `s.k <op> a.k` comparison"));
			leftAst  = onAst->m_lhs;                                     // s.k  — lowers vs source
			rightAst = onAst->m_rhs;                                     // a.k  — lowers vs inner
			op       = JoinOpFromCompare(onAst->m_cmp);
		} else {
			if (args[2] == nullptr)
				ibBackendRuntimeException::Error(_("QueryDecorator.Join: expects (source, leftKey, rightKey [, op])"));
			ibValueFunction* leftFn  = nullptr; args[1]->ConvertToValue(leftFn);
			ibValueFunction* rightFn = nullptr; args[2]->ConvertToValue(rightFn);
			leftAst  = leftFn  ? AstOf(leftFn)  : nullptr;
			rightAst = rightFn ? AstOf(rightFn) : nullptr;
			if (!leftAst || !rightAst)
				ibBackendRuntimeException::Error(_("QueryDecorator.Join: key selectors must be simple field lambdas"));
			op = (n >= 4 && args[3] != nullptr && !args[3]->IsEmpty())
				? JoinOpFromString(args[3]->GetString()) : ibJoinCompareOp::Eq;
		}

		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> lcols = ibQueryLowering::LowerLambdaColumnPath(m_source, *leftAst);
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> rcols = ibQueryLowering::LowerLambdaColumnPath(innerBase, *rightAst);
		if (lcols.size() != 1 || rcols.size() != 1 || lcols.front() == nullptr || rcols.front() == nullptr)
			ibBackendRuntimeException::Error(_("QueryDecorator.Join: each key must be exactly one column - for a multi-hop key restrict with Where(x => x.Ref.Field = ...) instead"));

		// DISPATCH by inner kind (docs/private/access-policy-rls.md — semi-join):
		if (innerQ != nullptr && innerQ->IsSingleSource()) {
			// A REAL, SINGLE-source source (a permission REGISTER / catalog) → a correlated EXISTS (semi-join):
			// the outer row passes iff a permitting row EXISTS in the inner. FILTERS once/zero per row — never
			// multiplies — and runs SERVER-SIDE in the one statement. The inner's OWN conditions (its .Where —
			// incl. dot-walk and captured runtime Params) ride along via GetWherePredicate; the base is metadata
			// (stable for the application's life), the leaf columns are its attributes, so the spec has no on-the-fly
			// ownership. A MULTI-source inner (its own Join/Union — NOT in GetWherePredicate) falls to the full
			// subquery path below, so its inner joins are not silently dropped (which would weaken the filter).
			ibSemiJoinExists sj;
			sj.m_inner    = innerBase;                     // the real register/table
			sj.m_where    = innerQ->GetWherePredicate();   // the inner's own conditions (lowered vs innerBase)
			sj.m_outerKey = lcols.front();                 // s.k
			sj.m_innerKey = rcols.front();                 // a.k
			sj.m_op       = ibJoinCompareToFilterOp(op);
			m_target->AddSemiJoin(sj);
		}
		else {
			// A COMPUTED inner — a value table / JSON-built set, OR a MULTI-source register whose own Join/Union
			// can't collapse into GetWherePredicate (so the register-direct fast path above would drop those inner
			// joins and WEAKEN the filter). To semi-join it (FILTER once/zero — never multiply) it must be a REAL
			// server-side table: a computed-in-RAM leaf has no name for EXISTS to scan. So MATERIALISE it onto the
			// session connection — the inner's own Where/folds are already baked into its rows (AsSource carried
			// them; a value table has none) — and semi-join over the temp: the EXISTS then runs SERVER-SIDE in the
			// one statement, exactly like the register-direct path (the door's TrySemiJoin). On Firebird (no temp
			// dialect) the door says no and we fall back to the RAM-composer INNER JOIN (multiplies — the known FB gap
			// until the pure-SQL-subquery-EXISTS lands; docs/private/access-policy-rls.md).
			if (!m_target->TrySemiJoin(innerSource, lcols.front(), rcols.front()->GetName(), ibJoinCompareToFilterOp(op)))
				m_target->Join(innerSource, lcols.front(), rcols.front(), op, ibQueryJoinKind::Inner);
		}
		ret = new ibValueQueryDecorator(m_target, m_source, m_sourceName);   // chain: same target
		return;
	}

	default:
		ibBackendRuntimeException::Error(_("QueryDecorator: only Join and Where are available on a decorator"));
		return;
	}
}

void ibValueQueryDecorator_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendProp(ibT("Type"), true, false, 0);
}

// The type that names one row of the source — the source's own answer (ibBackendQueryable::GetClassType).
bool ibValueQueryDecorator::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (lPropNum != 0)
		return false;
	pvarPropVal = new ibValueType(m_source != nullptr ? m_source->GetClassType() : 0);
	return true;
}

bool ibValueQueryDecorator::CompareValueEQ(const ibVariant& cParam) const
{
	const ibMetaData* const metaData = m_source != nullptr ? m_source->GetMetaData() : nullptr;
	const ibClassId classType = m_source != nullptr ? m_source->GetClassType() : 0;
	const ibCtorMetaValueType* const ctor = metaData != nullptr && classType != 0 ? metaData->GetTypeCtor(classType) : nullptr;
	ibBackendRuntimeException::Error(_("A source is not compared: its type is - Source.Type = Type(\"%s\")"),
		ctor != nullptr ? ctor->GetClassName() : m_sourceName);
	return false;
}

// System type — vended only (the Data global / future Data.From), never New'ed.
SYSTEM_TYPE_REGISTER(ibValueQueryable, "Queryable", system_to_clsid("VL_QRBL"));

// System type — constructed ONLY by a policy (never vended, never New'ed).
SYSTEM_TYPE_REGISTER(ibValueQueryDecorator, "QueryDecorator", system_to_clsid("VL_QDEC"));
