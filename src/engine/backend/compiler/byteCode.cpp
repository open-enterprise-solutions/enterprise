#include "byteCode.h"

#include "core/compiler/codeDef.h"   // the opcode vocabulary — FindCaret reads the declaration opcodes
#include "compileContext.h"          // DEF_VAR_SKIP — a parameter declared without a default

#include <climits>
#include <shared_mutex>
#include <unordered_map>

////////////////////////////////////////////////////////////////////////
// ibByteCode registry — process-wide map of descriptor GUID → ibByteCode*.
//
// Sole consumer is dependency resolution: a freshly-loaded bytecode
// walks its m_dependencyIds, looks each up via Find, and points
// m_dependencies at the live targets. Until this resolution runs,
// dependent lookups can only see m_parent (which is wired separately
// by the descriptor's SetParent cascade).
//
// Lookup is read-mostly — every Compile call hits Find at least once
// per dep — so a shared_mutex pays for itself. Mutation only happens
// as a code is made or read. Nothing is taken out: a link is weak, a
// code that died is not found, and the module's next one takes its place.
////////////////////////////////////////////////////////////////////////

namespace {
	std::shared_mutex                                                 g_byteCodeRegistryMutex;
	std::unordered_map<ibString, std::weak_ptr<const ibByteCode>>   g_byteCodeRegistry;
}

void ibByteCode::Register(const ibByteCodeConstPtr& bc)
{
	if (bc == nullptr) return;
	if (!bc->m_id.isValid()) return;
	std::unique_lock<std::shared_mutex> lk(g_byteCodeRegistryMutex);
	g_byteCodeRegistry[ibString(bc->m_id)] = bc;
}

ibByteCodeConstPtr ibByteCode::Find(const ibGuid& descId)
{
	if (!descId.isValid()) return nullptr;
	std::shared_lock<std::shared_mutex> lk(g_byteCodeRegistryMutex);
	auto it = g_byteCodeRegistry.find(ibString(descId));
	if (it == g_byteCodeRegistry.end())
		return nullptr;
	// Still the code asked for: a code Reset since stands where it stood, emptied, its m_id no longer this one.
	ibByteCodeConstPtr bc = it->second.lock();
	return bc != nullptr && bc->m_id == descId ? bc : nullptr;
}

void ibByteCode::Reset()
{
	m_id = ibGuid();
	m_descriptorClsid = 0;
	m_lStartModule = 0;
	m_lVarCount = 0;
	m_strModuleName = ibEmptyString;
	m_bCompile = false;
	m_bExpressionOnly = false;
	m_parent = nullptr;
	m_listCode.clear();
	m_listSource.clear();
	m_listConst.clear();
	m_listVar.clear();
	m_listCaptured.clear();
	m_listFunc.clear();
	m_dependencies.clear();
	m_dependencyIds.clear();
	m_dependencyVersions.clear();
	m_version = ibGuid();
	m_numCaretInstruction = -1;
}

const ibByteSource& ibByteCode::GetSource(const ibByteUnit& code) const
{
	static const ibByteSource s_none;
	return code.m_numSource > 0 ? m_listSource[code.m_numSource - 1u] : s_none;
}

unsigned short ibByteCode::AddSource(const ibByteSource& source)
{
	// From the end: an instruction is of the text the one before it was of.
	for (size_t i = m_listSource.size(); i > 0; i--)
		if (m_listSource[i - 1] == source)
			return static_cast<unsigned short>(i);
	ibASSERT(m_listSource.size() < USHRT_MAX);   // …texts, not lines: an application has not so many modules
	m_listSource.push_back(source);
	return static_cast<unsigned short>(m_listSource.size());
}

bool ibByteCode::ResolveAndVerifyDependencies()
{
	// Parallel-vector invariant — Save/Load preserve it; defensive in
	// case a deserialised blob is malformed.
	if (m_dependencyIds.size() != m_dependencyVersions.size())
		return false;

	// Build resolved list in a temp first so a partial walk doesn't
	// leave m_dependencies half-populated when we bail.
	std::vector<ibByteCodeConstPtr> resolved;
	resolved.reserve(m_dependencyIds.size());
	for (size_t i = 0; i < m_dependencyIds.size(); ++i) {
		ibByteCodeConstPtr dep = Find(m_dependencyIds[i]);
		if (dep == nullptr) return false;
		// m_version is an ibGuid — operator== exists; relying on it
		// here keeps the comparison opaque to the storage choice.
		if (!(dep->m_version == m_dependencyVersions[i])) return false;
		resolved.push_back(std::move(dep));
	}
	m_dependencies = std::move(resolved);
	return true;
}

////////////////////////////////////////////////////////////////////////
// ibByteBinder — per-execution binding session                       //
////////////////////////////////////////////////////////////////////////

// m_slots is sized to (max m_slotIndex among bindable entries) + 1 so SetVar /
// pre-flight indexing by slot is in-range. Bindable = External/Context (must-bind)
// plus plain Local (a bound local like a constant's Value). ContextProp is skipped
// — it goes through OPER_GET_A on parent, not a binder slot.
//
// Including ALL Local slots (not just bound ones) is REQUIRED, not cosmetic:
// SetVar writes m_slots[slotIndex] with NO bounds check, and the bytecode var
// info carries no "this local is bound" flag (the bind list lives in the compile
// module, not the bc), so the binder cannot tell a bound local from an ordinary
// one. Sizing to the max Local slot guarantees a bound local's SetVar is in-range.
// The cost is a few extra null slots for ordinary locals — they are never SetVar'd
// and the Execute pre-flight skips null. The vector is built once per Run, not per
// call, so the frame-sized allocation is negligible.
static size_t computeBinderSlotCount(const std::vector<ibByteCode::ibByteCodeVarInfo>& vars)
{
	long maxSlot = -1;
	for (const auto& v : vars) {
		if (!v.IsBindable()) continue;
		if (v.m_slotIndex > maxSlot) maxSlot = v.m_slotIndex;
	}
	return static_cast<size_t>(maxSlot + 1);
}

ibByteBinder::ibByteBinder(const std::vector<ibByteCode::ibByteCodeVarInfo>& vars, bool delta /*= true*/)
	: m_vars(vars),
	  m_delta(delta),
	  m_slots(computeBinderSlotCount(vars), nullptr)
{
}

void ibByteBinder::SetVar(const ibString& name, ibValue* value)
{
	for (const auto& v : m_vars) {
		if (!v.IsBindable()) continue;
		if (!stringUtils::IsSameAs(v.m_strRealName, name)) continue;
		m_slots[v.m_slotIndex] = value;
		return;
	}
	// Name not declared as a bindable (External/Context/Local) — silently
	// ignored. Caller may pass extras; the runtime only reads what bytecode
	// declared.
	//
	// Matching a plain Local by name is safe despite being broader than the old
	// External/Context-only match: var-table names are unique, and a bind name IS
	// its table entry (Pass 1b registers "Value" as the Local), so there is no
	// separate user local of the same name to collide with — SetVar only ever
	// runs with controlled bind names ("Value" / "ThisObject" / "Controls" / …).
}

////////////////////////////////////////////////////////////////////////
// ibByteCode ibByteCode ibByteCode ibByteCode						      //
////////////////////////////////////////////////////////////////////////

// All Find* functions read the unified m_listFunc. Visibility filter
// per kind:
//   - "Export*" variants: skip kind=Local (privates not visible).
//   - Plain (non-Export) variants: see all kinds.
// Function vs procedure split: m_bCodeRet (true = function with return,
// false = procedure).

long ibByteCode::FindMethod(const ibString& strMethodName) const
{
	// The table keeps wx names and the lookup brings the engine's own: the two wide buffers are
	// compared as they lie, nothing converted (ibString::IsSameAs).
	auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
		[&](const auto& fn) { return strMethodName.IsSameAs(fn.m_strRealName, false); });
	if (iterator != m_listFunc.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

long ibByteCode::FindExportMethod(const ibString& strMethodName) const
{
	auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
		[&](const auto& fn) {
			if (fn.IsLocal() || fn.IsProtected()) return false; // Protected isn't an application-wide export
			return strMethodName.IsSameAs(fn.m_strRealName, false);
		});
	if (iterator != m_listFunc.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

long ibByteCode::FindFunction(const ibString& funcName) const
{
	auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
		[&](const auto& fn) { return fn.m_bCodeRet && funcName.IsSameAs(fn.m_strRealName, false); });
	if (iterator != m_listFunc.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

long ibByteCode::FindExportFunction(const ibString& funcName) const
{
	auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
		[&](const auto& fn) {
			if (fn.IsLocal() || fn.IsProtected()) return false; // Protected isn't an application-wide export
			return fn.m_bCodeRet && funcName.IsSameAs(fn.m_strRealName, false);
		});
	if (iterator != m_listFunc.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

long ibByteCode::FindProcedure(const ibString& procName) const
{
	auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
		[&](const auto& fn) { return !fn.m_bCodeRet && procName.IsSameAs(fn.m_strRealName, false); });
	if (iterator != m_listFunc.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

long ibByteCode::FindExportProcedure(const ibString& procName) const
{
	auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
		[&](const auto& fn) {
			if (fn.IsLocal() || fn.IsProtected()) return false; // Protected isn't an application-wide export
			return !fn.m_bCodeRet && procName.IsSameAs(fn.m_strRealName, false);
		});
	if (iterator != m_listFunc.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

bool ibByteCode::GetParamDefValue(const long lCodeLine, const long lParamNum, ibValue& pvarParamDefValue) const
{
	const ibByteFunction* const function = FindFunctionByEntry(lCodeLine);
	if (function == nullptr || lParamNum < 0 || lParamNum >= (long)function->m_listParam.size())
		return false;
	const ibParamRunUnit& def = function->m_listParam[static_cast<size_t>(lParamNum)].m_defaultValue;
	if (def.m_numArray == DEF_VAR_SKIP || def.m_numIndex < 0 || def.m_numIndex >= (long)m_listConst.size())
		return false;
	pvarParamDefValue = m_listConst[static_cast<size_t>(def.m_numIndex)];
	return true;
}

// Bytecode-driven cross-module symbol resolution. Recursive walk:
// self (depth 0) → m_dependencies (depth+1) → m_parent chain
// (depth+1 per step). First match wins. depth = "frames up to root
// descriptor at runtime" — feeds m_numArray on the caller's
// emitted opcode.
//
// Visibility budget — fullVisDepth: at depth ≤ budget, all entries
// visible (Local + Export + ContextMethod). At depth > budget, only
// non-Local (Export + ContextMethod). Default budget 0 = only own
// bytecode sees privates.

namespace {

ibByteCode::ResolvedFunc ResolveFunctionAt(const ibByteCode& bc, const ibString& name, int depth, int fullVisDepth)
{
	auto it = std::find_if(bc.m_listFunc.begin(), bc.m_listFunc.end(),
		[&](const auto& fn) {
			if (depth > fullVisDepth && fn.IsLocal()) return false;
			return stringUtils::IsSameAs(name, fn.m_strRealName);
		});
	if (it != bc.m_listFunc.end())
		return { &(*it), depth };
	for (const ibByteCodeConstPtr& dep : bc.m_dependencies) {
		if (dep == nullptr) continue;
		if (auto r = ResolveFunctionAt(*dep, name, depth + 1, fullVisDepth)) return r;
	}
	if (bc.m_parent != nullptr)
		return ResolveFunctionAt(*bc.m_parent, name, depth + 1, fullVisDepth);
	return {};
}

} // anonymous

ibByteCode::ResolvedFunc ibByteCode::ResolveFunction(const ibString& funcName, int fullVisDepth) const
{
	return ResolveFunctionAt(*this, funcName, 0, fullVisDepth);
}
// WHERE A CARET STANDS — see the note on ibCaretPoint.
//
// One walk of the instruction stream, because both answers come off the same pass: the last
// instruction at or before the position, and the function that was open when it was emitted. The
// stream is in emission order, so "open" is a depth counter over the declaration opcodes — depth,
// not a boolean, because a lambda body sits inside a function body and closes with its own opcode.
//
// ⚠ THE LAST INSTRUCTION AT OR BEFORE, not the nearest. A caret sits in TEXT, and the text between
// two instructions is what is being typed right now; the instruction before it is the last thing
// the compiler understood, which is exactly the context the caret inherits.
bool ibByteCode::FindCaret(ibCaretPoint& point) const
{
	if (m_listCode.empty())
		return false;

	point.m_instruction = -1;

	// ⭐⭐ IF THE COMPILE CLAIMED AN INSTRUCTION FOR THIS CARET, THAT IS THE ANSWER. It knew while it
	// was standing on the dot; the scan below can only guess afterwards, and where an unfinished
	// construct closes itself the guess is not merely uncertain but impossible — see
	// m_numCaretInstruction.
	if (m_numCaretInstruction >= 0 && m_numCaretInstruction < (long)m_listCode.size()) {
		point.m_instruction = m_numCaretInstruction;
		return true;
	}

	long best = -1;

	for (size_t ip = 0; ip < m_listCode.size(); ++ip) {

		const ibByteUnit& code = m_listCode[ip];

		const bool boundary =
			code.m_numOper == OPER_FUNC || code.m_numOper == OPER_LFUNC ||
			code.m_numOper == OPER_ENDFUNC || code.m_numOper == OPER_ENDLFUNC ||
			code.m_numOper == OPER_END;

		// An instruction with no position of its own (a synthesised jump, a fixup) carries zero and
		// must not drag the answer back to the top of the file.
		if (code.m_numString == 0 && ip > 0)
			continue;

		// 🛑 NOT `break` — AND THAT ONE WORD COST EVERY CARET INSIDE A QUERY.
		//
		// Stopping at the first instruction past the caret assumes the tape is emitted in TEXT
		// ORDER, which is true of an ordinary statement and false of everything this compiler does
		// out of order: the LINQ block road reads its clauses by moving the cursor, the chain road
		// parks a position and replays the span later, a join's trampoline is emitted after the loop
		// it belongs inside. So an instruction written EARLY can carry a LATE position, the scan
		// stopped on it, and the caret's own instruction — sitting further down the list — was never
		// reached. Measured 2026-09-08 with the caret battery: `o.` after a dot ANYWHERE inside a
		// query or a lambda body answered with nothing, while the same question one statement later
		// answered correctly. That was the entire difference.
		//
		// The answer wanted is the LAST instruction at or before the caret, and finding it costs one
		// pass whether or not the positions rise. The `break` was an optimisation that quietly
		// encoded an assumption the compiler had already stopped keeping.
		if (code.m_numString > point.m_position)
			continue;

		// ⭐⭐ A BOUNDARY IS WHERE CODE ENDS, NOT WHERE A CARET STANDS. The module's closing marker
		// carries the END of the text as its position and has no destination at all, so answering
		// with it says "nothing here" for every caret at the end of a text that COMPILED — while a
		// text that refused, and so never reached the marker, answered correctly. Measured
		// 2026-09-07: `Catalogs.` (which refuses: a bare expression is not a statement) resolved,
		// and `x = Catalogs.` (which compiles clean) did not. That was the entire difference.
		if (boundary)
			continue;

		// THE NEAREST ONE FROM BELOW, and among equals the LAST written: an attribute step is
		// emitted after the receiver it reads, and both carry the position of the same token.
		if (best < 0 || code.m_numString >= m_listCode[(size_t)best].m_numString)
			best = (long)ip;
	}

	point.m_instruction = best;
	return true;
}
