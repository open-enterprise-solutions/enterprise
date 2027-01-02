////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : Processor unit
////////////////////////////////////////////////////////////////////////////

#include "procUnit.h"
#include "procUnitLambda.h"    // ibValueIterator / ibValueFunction / AsFunction / AsIterator
#include "session/session.h"   // ibSession::Current / PUStateOf — the run's state, resolved once per frame
#include "procUnitLINQ.h"      // ibLinqSource — a loop's where, offered to what it walks
#include "similarNames.h"      // ibSimilarNames - the members spelled similar to one a value does not have
#include "core/fiber/fiber.h"          // StackLow — the depth count is not the only way the stack runs out
#include "core/scopeGuard.h"           // ibON_BLOCK_EXIT_SET — what a handler caught is let go with its frame

#include "debugger/debugServer.h"
#include "debugger/runtimeProfiler.h"   // a measurement is told each frame entered and left
#include "system/systemManager.h"


#include <algorithm>
#include <exception>   // std::exception_ptr — a refusal is rethrown after the catch, not inside it
#include <optional>
#include <utility>   // std::forward — the variadic Raise below

// Operand resolution for the bytecode interpreter. Three slot kinds:
//   slot <= 0           — local frame (mutable).
//   slot == DEF_VAR_CONST — constant in the bytecode template (read-only).
//   else                — outer frame (mutable).
//
// Two access flavours, picked at the call site by the opcode handler:
//   variable(x)  — write target / read-modify-write. const-slot is a
//                  logic error (writing to a constant); throws.
//   cvariable(x) — read-only source. const-slot is returned directly,
//                  no copy and no const_cast.
namespace {

// Outer-frame slot fetch with null guards. The bare deref
// `*pppArrayList[slot + offset][idx]` segfaults (SEH access violation)
// when the outer frame for that depth was never wired — the canonical
// trigger is debugger Evaluate inside a lambda body: eval's pppArrayList
// is laid out as [0=own, 1=host=lambda, 2=host's parent module, …], but
// a lambda has no parent-module frame, so depth ≥ 2 lands on null. The
// guards convert the segfault into an ibBackendException so the watch
// panel surfaces an error message instead of taking down the process.
inline ibRunContext* ResolveOuterFrame(int slot, ibRunContext** ppArrayContext, bool bDelta)
{
	const int depth = slot + (bDelta ? 1 : 0);
	if (ppArrayContext == nullptr || depth < 0)
		return nullptr;
	return ppArrayContext[depth];
}

// The slot, WITH ITS FRAME'S WIDTH CHECKED — nullptr when the index is not one
// this frame has. Reading past the end used to be invisible: the chain held a
// bare pointer row with no length, so an index past the end read whatever lay
// after it, and under the old inline slot buffer what lay after it was the
// frame's OWN spare capacity — ten empty ibValue that answered plausibly. The
// engine only faulted once the spare capacity went away, on a script that had
// been quietly reading rubbish all along.
inline ibValue* SlotOfFrame(ibRunContext* frame, int idx)
{
	if (frame == nullptr || idx < 0 || idx >= frame->GetLocalCount() || frame->m_pRefLocVars == nullptr)
		return nullptr;
	return frame->m_pRefLocVars[idx];
}

// Operand resolution is hot/cold split, and the reason is visible in the
// disassembly rather than deduced: before the split, ResolveWrite and
// ResolveRead were the two most-called targets inside ibProcUnit::Execute —
// 163 and 100 call sites — and they stayed calls even under whole-program
// optimisation, which inlined ibNumber::Compare in the same function.
//
// They carried `inline` and were ignored, because a body containing
// ibBackendRuntimeException::Error (varargs formatting + gettext) is far past
// any inliner's budget, and the /GS stack-cookie prologue that came with it
// made the frame bigger still. The common case, meanwhile, is ONE line: a
// slot in the current frame. Every operand of every opcode paid a call with
// a security-cookie prologue to run it.
//
// Split keeps the frame-local (and, for reads, the constant-pool) case in the
// inlineable part and pushes the outer-frame walk and every raise out of line.
// Behaviour is identical — the cold helper is reached on exactly the inputs
// the old body would have fallen through to.

// --- cold halves: the outer-frame walk and every raise ---------------------
// Defined FIRST so the hot wrappers below can call them without a forward
// declaration — one signature per function instead of two kept in step by hand.

ibValue& ResolveWriteOuter(int slot, int idx, ibRunContext** ppArrayContext, bool bDelta)
{
	// WHICH constant, and AT WHICH INSTRUCTION. The bare sentence named neither,
	// so it could be any operand of any opcode on the line — and the line is only
	// where the emitter stamped it. Reducing a real script to five lines still
	// left the question open; these two numbers close it.
	//
	// Costs nothing on the hot path: the opcode index is already maintained per
	// instruction (`m_lCurLine`), and this is read only while raising.
	if (slot == DEF_VAR_CONST) {
		long lAtOpcode = ibNOT_FOUND;
		if (auto* state = ibSession::GetPUState())
			if (const ibRunContext* rc = state->GetCurrentRunContext())
				lAtOpcode = rc->m_lCurLine;

		ibBackendRuntimeException::Error(
			_("Attempt to write to a constant value (const index %d, at opcode %ld)"),
			idx, lAtOpcode);
	}

	ibRunContext* frame = ResolveOuterFrame(slot, ppArrayContext, bDelta);
	ibValue* pSlot = SlotOfFrame(frame, idx);
	if (pSlot == nullptr) {
		ibBackendException::Error(
			_("Outer frame not bound at depth %d / idx %d (the frame holds %d slots)"),
			slot + (bDelta ? 1 : 0), idx, frame != nullptr ? (int)frame->GetLocalCount() : -1);
	}
	return *pSlot;
}

const ibValue& ResolveReadOuter(int slot, int idx, ibRunContext** ppArrayContext, bool bDelta)
{
	ibRunContext* frame = ResolveOuterFrame(slot, ppArrayContext, bDelta);
	ibValue* pSlot = SlotOfFrame(frame, idx);
	if (pSlot == nullptr) {
		ibBackendException::Error(
			_("Outer frame not bound at depth %d / idx %d (the frame holds %d slots)"),
			slot + (bDelta ? 1 : 0), idx, frame != nullptr ? (int)frame->GetLocalCount() : -1);
	}
	return *pSlot;
}

// `inline` alone is not enough here and the disassembly says so: after the
// split above, ibProcUnit::Execute was byte-for-byte the same size and still
// carried the 163 + 100 calls. With 263 call sites in a function already 27 KB
// long, the inliner's size budget declines even a two-instruction body — so the
// split had added an indirection without removing the call. Forcing it is the
// point of the split, not a decoration.
//
// IB_FORCEINLINE / IB_NOINLINE now live in backend/backend.h — the same wall was
// hit a second time, by ibNumber::Compare, so the macro moved to where both can
// reach it rather than being copied.

// --- raise helpers ---------------------------------------------------------
// Every ibBackendRuntimeException::Error(_("…"), arg) expands, at the call site,
// into wxString + wxFormatString construction and destruction. Inside
// ibProcUnit::Execute that added up to ~163 wx calls scattered through the
// interpreting loop — code that never runs in a healthy execution but is
// permanently part of the function: it inflates it (33 KB), competes for the
// instruction cache and constrains register allocation around the opcodes that
// DO run.
//
// Same medicine as the Resolve* split, and found the same way — by reading the
// disassembly of Execute rather than guessing. The formatting moves behind a
// noinline call, so an opcode's failure path costs one instruction here and the
// message machinery lives out of the loop.
// One raise entry point, not a family. The message is selected by CODE from the
// table the exception layer already owns (backend_exception.h enum +
// gs_listErrorString), so the call site carries a constant instead of building
// a wxString from a literal — which is the whole point: an inline _("…") drags
// wxString + wxFormatString construction into the interpreting loop.
//
// The variadic form covers arguments already at hand; the ibValue one below
// covers a value whose text still has to be spelled.
template <class... Args>
IB_NOINLINE void Raise(int code, Args&&... args)
{
	ibBackendRuntimeException::Error(code, std::forward<Args>(args)...);
}

// Takes the value AS IS on purpose, and the reason is measured rather than
// argued: a call site written Raise(CODE, value.GetString()) evaluates
// GetString() in the CALLER — argument evaluation belongs to the caller,
// noinline or not — so the temporary wxString is built and destroyed inside
// Execute. Across the 8 array sites that cost 1600 bytes and 44 calls
// (29328 -> 30928, 613 -> 657 wx-side 112 -> 120).
IB_NOINLINE void Raise(int code, const ibValue& value)
{
	ibBackendRuntimeException::Error(code, value.GetString());
}

// The same entry for a message that has NO code: the template itself is the argument. Written as
// `Error(_("…"), …)` in a case, its translation and its formatted arguments sat in Execute's own frame —
// MSVC gives every temporary of the function a slot of its own whatever case it is in, so these held 1.6 KB
// of a 5.6 KB frame, paid on every script call (the /FAs listing, 2026-09-28). The call site now carries
// only the literal's address.
//
// ⚠ TRANSLATED HERE, WHEN IT IS SAID — which is why these are not codes. The code table
// (gs_listErrorString) is filled by `_()` when the module loads, before any catalog, so a message moved
// there would reach a translated screen in English. The literal is marked with ibTRANSLATE, which the
// catalog sweep reads as it reads `_` (localization.md; fileKind.cpp does the same).
template <class... Args>
IB_NOINLINE void RaiseText(const char* text, Args&&... args)
{
	ibBackendRuntimeException::Error(ibGetTranslation(text), std::forward<Args>(args)...);   // what `_()` expands to
}

// …and at the call site in one word: `RuntimeError("…", args)` is RaiseText with its literal marked for the
// catalog. The sweep reads it by name (--keyword=RuntimeError, localization.md), as it reads `_`.
#define RuntimeError(text, ...) RaiseText(ibTRANSLATE(text), ##__VA_ARGS__)

IB_FORCEINLINE ibValue& ResolveWrite(int slot, int idx,
							  ibValue** pRefLocVars,
							  ibRunContext** ppArrayContext,
							  bool bDelta)
{
	if (slot <= 0)
		return *pRefLocVars[idx];
	return ResolveWriteOuter(slot, idx, ppArrayContext, bDelta);
}

IB_FORCEINLINE const ibValue& ResolveRead(int slot, int idx,
								   ibValue** pRefLocVars,
								   ibRunContext** ppArrayContext,
								   const ibByteCode& cByteCode,
								   bool bDelta)
{
	if (slot <= 0)
		return *pRefLocVars[idx];
	if (slot == DEF_VAR_CONST)
		return cByteCode.m_listConst[idx];
	return ResolveReadOuter(slot, idx, ppArrayContext, bDelta);
}

} // namespace

#define curCode	codeBase[lCodeLine]   // codeBase: the running tape's instructions, taken once per function

#define index1	curCode.m_param1.m_numIndex
#define index2	curCode.m_param2.m_numIndex
#define index3	curCode.m_param3.m_numIndex
#define index4	curCode.m_param4.m_numIndex

#define array1	curCode.m_param1.m_numArray
#define array2	curCode.m_param2.m_numArray
#define array3	curCode.m_param3.m_numArray
#define array4	curCode.m_param4.m_numArray

#define locVariable1 *m_pRefLocVars[index1]
#define locVariable2 *m_pRefLocVars[index2]
#define locVariable3 *m_pRefLocVars[index3]
#define locVariable4 *m_pRefLocVars[index4]

#define variable(x)  ResolveWrite(array##x, index##x, pRefLocVars, ppArrayContext, bDelta)

#define variable1 variable(1)
#define variable2 variable(2)
#define variable3 variable(3)
#define variable4 variable(4)

#define cvariable(x) ResolveRead (array##x, index##x, pRefLocVars, ppArrayContext, cByteCode, bDelta)

#define cvariable1 cvariable(1)
#define cvariable2 cvariable(2)
#define cvariable3 cvariable(3)
#define cvariable4 cvariable(4)

// ONE DEFINITION OF "AN ARGUMENT THAT IS A CONSTANT", for every call-family loop.
//
// Four loops load arguments — OPER_NEW, OPER_CALL, OPER_CALL_METHOD,
// OPER_CALL_LINQ, plus phase 1 of OPER_CALL_LAMBDA. Their ELSE branches
// genuinely differ (a `Val` clone, a parameter default, whether a read-only
// REFERENCE is copied or bound) and are left alone: forcing one shape on all
// five would be a rule that is not right for any of them.
//
// This branch does NOT differ, and every divergence in it has been a defect:
//   - a negative index is the DEF_VAR_DEFAULT sentinel, not a constant. A call
//     emits one opcode per DECLARED parameter and pads the tail the caller did
//     not write; indexing the const pool with -2 walks off the vector. Leaving
//     the slot untouched IS what an omitted argument means.
//   - the index addresses the pool of the module named by the opcode. A literal
//     written at the call site belongs to the CALLER (module 0, the running one);
//     a parameter default compiled with the callee belongs to ITS module.
//
// Both facts now live here once, so the next loop added inherits them.
// ⚠ MODULE 0 IS THE CODE THIS FRAME RUNS — the `cByteCode` it took at entry; a named parent's
// constants are its own code's. (When lambdas ran on a shared session unit whose code was swapped per
// call, reaching module 0 through `m_ppArrayCode[0]` read whatever was swapped in last, and broke
// `Message("…")` in coderunner and the studio while every test stayed green.)
#define LOAD_ARG_CONST(slot)                                                    \
	do {                                                                        \
		if (index1 >= 0) {                                                      \
			const ibByteCode& _argPool = (array2 == 0)                           \
				? cByteCode                             /* the SNAPSHOT */      \
				: *m_ppArrayCode[array2]->GetByteCode(); /* a named parent */   \
			CopyValue((slot), _argPool.m_listConst[index1]);                    \
		}                                                                       \
	} while (0)

//**************************************************************************************************************
//*                                              support error place                                           *
//**************************************************************************************************************

void ibProcUnit::Reset()
{
	delete[] m_ppArrayContext;
	m_ppArrayContext = nullptr;
	m_cCurContext.m_ppArrayContext = nullptr;   // the module frame's view of the list just freed
	m_ppArrayCode.reset();

	// Clear the active session's currentRunModule pointer if it was us.
	// Hits the per-session interpreter state directly through GetPUState
	// rather than going through any TLS forwarder.
	if (auto* state = ibSession::GetPUState()) {
		if (state->GetCurrentRunModule() == this)
			state->ClearCurrentRunModule();
	}

	m_numAutoDeleteParent = 0;

	m_pByteCode = nullptr;
	m_bExecuted = false;

	// The bytecode is going, and the cache is keyed by entry addresses INTO it —
	// keeping the rows would mean answering calls into a tape that no longer
	// exists, with results computed by code that may no longer be there.
	m_cachedResults.reset();
}

void ibProcUnit::BuildScopeChain(ibRunContext* localScope)
{
	const unsigned int nParentCount = GetParentCount();

	// ⭐ MEASURED 2026-09-04, worth keeping as a fact: the two ladders agree in length. The
	// compiler counts rungs up the BYTECODE chain, this builds the frame array from the PROCUNIT
	// chain, and for every module of the sample application both came out equal (an object
	// module: 1 and 1). So the depth that lands past the end does NOT come from the descriptor
	// hierarchy being shorter at run time — look at what ELSE adds a rung on the compile side
	// (an eval's host frame does; see GetVariable step 2).

	m_ppArrayCode = std::make_unique<ibProcUnit*[]>(nParentCount + 1);
	m_ppArrayCode[0] = this;

	// ⭐⭐ ONE ROW MORE THAN THERE ARE FRAMES, AND IT IS NULL — a terminator (Max, 2026-09-01:
	// *"can we put a null at array + 1?"*).
	//
	// 🛑 A SLOT PAST THE END USED TO READ THE HEAP. ResolveOuterFrame indexes this array by the
	// frame number the BYTECODE asked for and hands the row on; the guard after it tests `*row` for
	// null. Past the end lies the debug allocator's fill, 0xFDFDFDFD — which is not null, so the
	// guard passed it and the next read landed at 0xFDFDFDFD + idx*4. That is the fault address in
	// the dump of this date, to the byte: frame 3, index 42, read at 0xFDFDFEA5, in a unit whose
	// chain has two frames.
	//
	// With a null terminator the first step past the end meets the guard instead of the heap, and
	// the engine says which frame and which variable were asked for.
	//
	// ⚠ IT GUARDS ONE STEP, not any distance: a frame number two past the end still reads whatever
	// is there. The real bound is the count, and the real defect is upstream — the compiler emitting
	// a frame index that this chain never had.
	m_ppArrayContext = new ibRunContext * [nParentCount + 3];
	m_ppArrayContext[nParentCount + 2] = nullptr;

	m_ppArrayContext[0] = localScope;
	m_ppArrayContext[1] = localScope;//start with 1, because 0 means local context
	localScope->m_ppArrayContext = m_ppArrayContext;   // the module's frame reads the module's list

	for (unsigned int i = 0; i < nParentCount; i++) {
		ibProcUnit* pCurUnit = GetParent(i);
		m_ppArrayCode[i + 1] = pCurUnit;
		// THE FRAME, not a copy of its slot row — the frame outlives every resize
		// of the row, and it is the only thing that knows how wide the row is.
		m_ppArrayContext[i + 2] = &pCurUnit->m_cCurContext;
	}
}

//**************************************************************************************************************
//*                                              stack support                                                 *
//**************************************************************************************************************

// THE STATE IS HANDED IN, NOT LOOKED UP AGAIN.
//
// `ibSession::GetPUState()` is not a field read: it goes through Current(), which
// takes a shared_lock on a shared_mutex, hashes the thread id into an
// unordered_map and locks a weak_ptr — two atomic read-modify-writes at least. It
// was asked FOUR times per call (guard ctor, BeginByteCode, guard dtor,
// EndByteCode) for an answer that cannot change while a call is running.
//
// A profile of a thin pipeline lambda put GetPUState + Current at 9.13% of the
// run, against 14.83% for the interpreter itself. See docs/private/runtime-perf.md §1i.
// (Since 2026-09-28 a bound thread answers Current() from its own copy — ~2 ns, no
// lock — so that is what these lines measured, not what a lookup costs now.)
//
// Passing it in is also the more CORRECT shape: entering and leaving a call
// through two independently-resolved states would be a bug, not a feature.
inline void BeginByteCode(ibProcUnitState* st, ibRunContext* pCode) {
	if (st != nullptr) st->AddRunContext(pCode);
}
inline bool EndByteCode(ibProcUnitState* st)
{
	unsigned int n = st ? st->GetCountRunContext() : 0;
	if (n > 0 && st)
		st->BackRunContext();
	n--;
	if (n <= 0)
		return false;
	return true;
}

//Stack reset
inline void ResetByteCode() { auto* st = ibSession::GetPUState(); while (EndByteCode(st)); }

// The runaway-recursion refusal, OUT OF LINE. It formats the whole stack, and built inside the guard
// below it gave every script call a 384-byte frame, seven saved registers and a stack-cookie check (the
// disassembly, 2026-09-28) — for a message a correct script never reaches. Same shape as the raise
// helpers above. Two reasons share it, each through its own name below.
IB_NOINLINE void RaiseWithCallStack(ibProcUnitState* state, const ibString& reason)
{
	// ⚠ THE REPEAT IS THE WHOLE POINT, SO IT IS COUNTED AND NOT REPRINTED. A runaway is
	// recursion, so the frame that ran away is BY DEFINITION on the stack hundreds of
	// times — and printing each one buries the two lines that say anything: where it
	// started, and what is going round. Measured 2026-09-04: the message came back as two
	// hundred identical lines, tens of kilobytes of them, and a person had to scroll past
	// all of it to learn nothing it had not said in the first two.
	//
	//     ApplicationModule (#line 4)
	//     SharedModule.CachedProbe (#line 9) x 197
	//
	// Consecutive identical frames only: a cycle through several functions still shows
	// every one of them, because there the repetition IS the shape worth reading.
	ibString strError;
	ibString previous;
	long repeats = 0;

	// Closes the run of identical frames that has just ended — writes the frame once, and
	// how many times it stood there when that is more than once.
	const auto flush = [&strError, &previous, &repeats]() {
		if (previous.IsEmpty())
			return;
		strError += ibT("\n") + previous;
		if (repeats > 1)
			strError += ibString::Format(ibT(" x %ld"), repeats);
	};

	for (unsigned int i = 0; i < state->GetCountRunContext(); i++) {
		const ibRunContext* stackContext = state->GetRunContext(i);
		ibASSERT(stackContext);
		const ibByteCodeConstPtr& stackByteCode = stackContext->GetByteCode();
		ibASSERT(stackByteCode);

		const ibString frame = ibString::Format(ibT("%s (#line %u)"), stackByteCode->m_strModuleName, stackContext->GetLineNumber());

		if (frame == previous) {
			repeats++;
			continue;
		}

		flush();
		previous = frame;
		repeats = 1;
	}
	flush();

	// ⚠ THE STACK IS DATA. Concatenating it onto the literal made the WHOLE thing the format
	// argument, and a frame carries names the author wrote — a per cent sign in one of them
	// is a conversion specifier `FormatV` then reads a missing argument for. Same shape as
	// the compile-error site in backend_exception.cpp; passed as an argument here too.
	ibBackendRuntimeException::Error(ibT("%s"), reason + strError);
}

// The count a script sees (MAX_REC_COUNT).
IB_NOINLINE void RaiseRecursionLimit(ibProcUnitState* state)
{
	RaiseWithCallStack(state, _("Number of recursive calls exceeded the maximum allowed value!\nCall stack :"));
}

// The native stack ran out before the count did (ibFiber::StackLow).
IB_NOINLINE void RaiseStackLimit(ibProcUnitState* state)
{
	RaiseWithCallStack(state, _("The native stack is too low to continue this call.\nCall stack :"));
}

struct ibProcStackGuard {

	// The state is HANDED IN by the only caller (ibProcUnit::Execute), which has
	// already resolved the session for its own cancel check. See BeginByteCode
	// above for what a lookup costs, and why entering and leaving one call through
	// two independently-resolved states would be a bug rather than a saving.
	//
	// ⭐ A CANCEL IS FOR WHAT IS RUNNING (ibProcUnitState::m_runState). The stack at empty is where a run
	// begins and ends, so the guard says so there: Running as the first frame comes, Idle as the last goes —
	// which is also where a cancel that stopped the run comes down. Only the run it began: a script run inside
	// a wait for the person finds the wait's run (ibWorkerPool::Await) and leaves it to the wait — a cancel it
	// heard stays up for the wait to hear.
	ibProcStackGuard(ibRunContext* runContext, ibProcUnitState* state) {
		// Active state is required — ibProcUnit::Execute is reached only
		// through a bound session (ibSessionScope / ibSessionThreadBinding).
		m_state = state;
		ibASSERT(state != nullptr);
		// The count is the limit a script sees (MAX_REC_COUNT). The stack
		// probe lives in Execute, ahead of this frame: a check here runs
		// only after the prologue has committed it, which is the overflow
		// on a reserve this frame does not fit. On kStackReserve the count
		// is reached first, and it raises from a frame that fit.
		if (state->m_recCount > MAX_REC_COUNT)
			RaiseRecursionLimit(state);
		state->m_recCount++;
		m_currentContext = runContext;

		// WHICH MODULE IS RUNNING IS A PROPERTY OF THE RUN, NOT OF THE OBJECT.
		// It used to be stored per opcode and never taken back, so it outlived the
		// interpreter it named: after the unit died the ambient state still
		// pointed at it, and the next exception CONSTRUCTED anywhere on this
		// thread read the corpse. Saved and put back here, nothing can outlive the
		// run — including a run that leaves by throwing.
		// The run context already carries the interpreter running it, so the
		// guard asks it rather than being handed the same thing twice.
		m_prevRunModule = state->GetCurrentRunModule();
		state->SetCurrentRunModule(runContext->GetProcUnit());

		// Idle -> Running, and nothing else: a job's session cancelled before its script began stays Cancelled,
		// and the script hears it at its first poll — and after it, a cancel this guard did not raise the run for.
		if (state->GetCountRunContext() == 0) {
			ibRunState idle = ibRunState::Idle;
			m_raised = state->m_runState.compare_exchange_strong(idle, ibRunState::Running);
		}
		BeginByteCode(state, runContext);

		if (ibRuntimeProfiler::IsRunning())
			ibRuntimeProfiler::Enter(state, runContext);
	}

	~ibProcStackGuard() {
		if (ibProcUnitState* const state = m_state) {
			if (ibRuntimeProfiler::IsRunning())
				ibRuntimeProfiler::Leave(state, m_currentContext);
			state->m_recCount--;
			state->SetCurrentRunModule(m_prevRunModule);

			// The error PLACE names bytecode, and bytecode belongs to the compiler
			// that produced it. It is deliberately left standing while an error
			// travels outward — the module above must see where it started — so it
			// is only cleared when the stack is back to empty and there is nothing
			// left to tell.
			if (state->GetCountRunContext() == 0)
				state->m_errorPlace.Reset();
		}
		EndByteCode(m_state);
		if (m_state != nullptr && m_raised)
			m_state->m_runState = ibRunState::Idle;
	}

private:
	ibRunContext*    m_currentContext;
	ibProcUnit*      m_prevRunModule = nullptr;
	// Resolved once in the ctor and reused on the way out — the same state must
	// see both ends of the call.
	ibProcUnitState* m_state = nullptr;
	// It made the run Running, and so lowers it — the first frame of a run it began.
	bool             m_raised = false;
};

//**************************************************************************************************************
//*                                              inline functions                                              *
//**************************************************************************************************************

// THE DESTINATION MAY BE ONE OF THE OPERANDS.
//
// `x = x + 1` and `x = y - x` compile to a single instruction whose result slot
// IS the variable, because the compiler writes the operation straight into its
// destination (compileCode.cpp, EmitAssign). So `cValue1` and `cValue2` — or
// `cValue3` — can be the same object, and everything below has to survive that.
//
// Releasing the destination's old reference before the operands are read would
// be releasing an OPERAND: DecrRef deletes at zero, and the operand's tag still
// says REFFER, so the very next GetType() follows a dangling pointer.
//
// The release is simply SKIPPED when the destination is one of the operands, and
// that is not a leak: a reference wraps VALUE / ENUM / OLE / FUNCTION / ITERATOR
// only, so an arithmetic or comparison operation on one raises a type error
// without storing anything — the destination keeps the reference it already had,
// which is exactly right. Two pointer compares inside a branch that was already
// there, rather than a guard object on the hottest path in the interpreter.
//
// 🛑 AND THE RELEASE IS A Reset, NOT A BARE DecrRef. The destination used to keep its tag and its
// pointer after the release, and every operation below that clears the destination again - the
// string branch (MakeStringValue, SetString) - released the SAME reference a second time. A temporary
// slot that held an array or a lambda and then received `"text" + n` took the object's count below
// what its holders really held, and it was freed while a variable still pointed at it: the three
// corpus scripts ASan stopped on (test_closure_iterator, test_closure_linq, test_linq_chain_extended,
// develop at 7de8aec2). Reset releases and clears in one step, so a second clear finds nothing.
#define CHECK_READONLY(Operation)\
if(cValue1.m_bReadOnly)\
{\
 ibValue cVal;\
 Operation(cVal,cValue2,cValue3);\
 cValue1.SetValue(cVal);\
 return;\
}\
if(cValue1.m_typeClass==ibValueTypes::TYPE_REFFER\
 && &cValue1!=&cValue2 && &cValue1!=&cValue3)\
 cValue1.Reset();\

// The same for a comparison, which also hands on whether it stands in a filter (IS_THREE_VALUED_NULL).
#define CHECK_READONLY_COMPARE(Operation)\
if(cValue1.m_bReadOnly)\
{\
 ibValue cVal;\
 Operation(cVal,cValue2,cValue3,threeValued);\
 cValue1.SetValue(cVal);\
 return;\
}\
if(cValue1.m_typeClass==ibValueTypes::TYPE_REFFER\
 && &cValue1!=&cValue2 && &cValue1!=&cValue3)\
 cValue1.Reset();\

// Append a value's text onto `out`.
//
// A STRING IS APPENDED FROM WHERE IT LIES: `m_sData` is the text itself, and
// appending it to an empty `out` merely shares it. Only a value that has no text yet (number, date,
// object) builds one, through GetString().
//
// A reference to a string IS a string, so the chain is followed rather than
// coerced — the same hop GetString() makes for the same reason.
inline void AddStringValue(ibString& out, const ibValue& value)
{
	const ibVariant* held = &value;
	while (held->m_typeClass == ibValueTypes::TYPE_REFFER && held->m_pRef != nullptr)
		held = held->m_pRef;

	if (held->m_typeClass == ibValueTypes::TYPE_STRING) {
		out += held->m_sData;
	}
	else {
		out += held->GetString();                            // number / date / object: build it
	}
}

// Make `dest` a string holding `text` — taken over whole, a handle and no characters copied.
//
// 🛑 The caller must have established that dest is not read-only, which SetString handles by
// redirecting the write into the referenced value. `text` is finished before dest is touched, so
// dest may well be one of the operands it was built from.
static inline void MakeStringValue(ibValue& dest, ibString&& text)
{
	if (dest.m_typeClass != ibValueTypes::TYPE_STRING) {
		if (dest.m_typeClass != ibValueTypes::TYPE_EMPTY) dest.Reset();   // an empty value's word is zero already
		dest.m_typeClass = ibValueTypes::TYPE_STRING;
	}
	dest.m_sData = std::move(text);
}

// …and the number twin: `dest` made a number holding `number`.
//
// 🛑 THE TYPED NUMBER OPERATIONS WROTE THE FIGURE AND NEVER THE TYPE. A variable declared `Number y` starts
// as an empty value — the declaration checks what arrives, it does not change it (OPER_SET_TYPE) — so
// `Number y = 5; Result = y + 1;` put 5 and then 6 into values that still said "no type", and read back as
// Undefined; a typed parameter did the same the moment it was computed with (measured 2026-09-17: `F(Number x)
// { return x + 1; }` returned Undefined, `F(x)` returned 8). The string operations always made their result a
// string (MakeStringValue); these now make theirs a number.
static inline void MakeNumberValue(ibValue& dest, const ibNumber& number)
{
	if (dest.m_typeClass != ibValueTypes::TYPE_NUMBER) {
		if (dest.m_typeClass != ibValueTypes::TYPE_EMPTY) dest.Reset();   // an empty value's word is zero already
		dest.m_typeClass = ibValueTypes::TYPE_NUMBER;
	}
	dest.m_fData = number;
}

// …and the date one. 🛑 A RESULT IS NEVER STAMPED OVER WHAT THE DESTINATION HELD: a string's text and
// a heap-tier number share the union with the date and the number, so the old value is Reset() —
// its text let go — before the new kind is written. Stamping the tag and writing the field (as the
// arithmetic below used to) leaked the text, and a number written over a boolean read its byte as a
// heap pointer.
static inline void MakeDateValue(ibValue& dest, const ibDateTime& date)
{
	if (dest.m_typeClass != ibValueTypes::TYPE_DATE) {
		if (dest.m_typeClass != ibValueTypes::TYPE_EMPTY) dest.Reset();   // an empty value's word is zero already
		dest.m_typeClass = ibValueTypes::TYPE_DATE;
	}
	dest.m_dData = date;
}

// A date operand, read off the field where the tag says the field holds one — the arithmetic's hot
// path — and through GetDate where it does not (a reference to a date, whose field is a pointer).
static inline ibDateTime DateOperand(const ibValue& operand)
{
	return operand.m_typeClass == ibValueTypes::TYPE_DATE ? operand.m_dData : operand.GetDate();
}

// What a right-hand operand moves a date by: its distance from the empty date - a number is that many
// seconds (GetDate reads it so), a date its own count.
static inline long long DateShift(const ibValue& operand)
{
	return DateOperand(operand) - ibDateTime();
}

static inline void MakeBooleanValue(ibValue& dest, bool flag)
{
	if (dest.m_typeClass != ibValueTypes::TYPE_BOOLEAN) {
		if (dest.m_typeClass != ibValueTypes::TYPE_EMPTY) dest.Reset();   // an empty value's word is zero already
		dest.m_typeClass = ibValueTypes::TYPE_BOOLEAN;
	}
	dest.m_bData = flag;
}

// The class id an OPER_NEW or an OPER_SET_TYPE names — a number in the const pool, the operand its index: an operand
// is an int, an id 64 bits (compileCode.cpp, ClassIdConst).
static inline ibClassId ClassIdOf(const ibValue& constant)
{
	unsigned long long clsid = 0;
	constant.m_fData.ToInt(clsid);
	return static_cast<ibClassId>(clsid);
}

// ⭐ TWO NUMBERS ARE TAKEN WHERE THEY LIE — the commonest case of every arithmetic and comparison
// helper below, read straight off the fields: no GetType dispatch, no virtual GetNumber() copies. The
// result is made before the destination is touched (it may be an operand), and a number is never
// NULL, so the three-valued question of a comparison does not arise. `make` says what the result is:
// MakeNumberValue for arithmetic, MakeBooleanValue for a comparison.
#define NUMBERS_IN_PLACE(make, op)                                                                     \
	if (cValue2.m_typeClass == ibValueTypes::TYPE_NUMBER && cValue3.m_typeClass == ibValueTypes::TYPE_NUMBER) { \
		make(cValue1, cValue2.m_fData op cValue3.m_fData);                                                  \
		return;                                                                                            \
	}

// …and the same for a division, which asks its divisor first.
#define NUMBERS_IN_PLACE_DIVISOR(op)                                                                   \
	if (cValue2.m_typeClass == ibValueTypes::TYPE_NUMBER && cValue3.m_typeClass == ibValueTypes::TYPE_NUMBER) { \
		if (cValue3.m_fData.IsZero())                                                                      \
			Raise(ibScriptError_DivideByZero);                                                                   \
		MakeNumberValue(cValue1, cValue2.m_fData op cValue3.m_fData);                                      \
		return;                                                                                            \
	}

//Functions for quickly working with the ibValue type
inline void AddValue(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3)
{
	CHECK_READONLY(AddValue);
	// Dispatch on the SOURCE type — do NOT pre-stamp cValue1.m_typeClass.
	// The string branch goes through SetString(), which Reset()s cValue1 on
	// its CURRENT type and frees the correct union member. Pre-stamping
	// TYPE_STRING (the old code) made Reset() treat a stale NON-string union
	// value (the string aliases m_pRef) as a string and free it -> AV.
	// It only bit when the result slot already held a non-string value (a
	// reused temp inside a loop), so a single `s = s + "x"` was fine but the
	// same line in a While loop access-violated.
	// READ BOTH OPERANDS, THEN STAMP. The destination can be an operand, and a
	// tag written onto it first is a tag the read then believes: `x = 1 + x` with
	// a string `x` would stamp TYPE_NUMBER and GetNumber() would hand back the
	// stale union bytes instead of converting the string.
	NUMBERS_IN_PLACE(MakeNumberValue, +);
	const ibValueTypes resultType = cValue2.GetType();
	if (resultType == ibValueTypes::TYPE_NUMBER) {
		const ibNumber numResult = cValue2.GetNumber() + cValue3.GetNumber();
		MakeNumberValue(cValue1, numResult);
	}
	else if (resultType == ibValueTypes::TYPE_DATE) {
		if (cValue3.m_typeClass == ibValueTypes::TYPE_DATE) { //date + date -> number
			const ibNumber numResult = ibNumber(DateShift(cValue2) + DateShift(cValue3));
			MakeNumberValue(cValue1, numResult);
		}
		else {
			// On the wall, where every day is 86 400 seconds (fdatetime.h).
			MakeDateValue(cValue1, DateOperand(cValue2).AddMilliseconds(DateShift(cValue3)));
		}
	}
	else {
		// Fused `s = s + expr`: the shortLet peephole rewrote the ADD dest to be
		// the LHS slot, so cValue1 (dest) and cValue2 (left) resolve to the SAME
		// ibValue. Append onto s in place instead of building `s + expr` into a
		// fresh string and copying it back — turns accumulate-in-a-loop from
		// O(n^2) into O(n). A text the slot shares with another value is made its
		// own on the first append (copy on write), and appended in place after that.
		if (&cValue1 == &cValue2 && &cValue1 != &cValue3 &&
			cValue1.m_typeClass == ibValueTypes::TYPE_STRING) {
			AddStringValue(cValue1.m_sData, cValue3);
		}
		else {
			// Built beside the destination and handed over whole: the result is complete
			// before the destination is touched, so it may well be one of the operands. The
			// first operand is shared rather than copied (appending to nothing takes the
			// text), and the second makes it a text of its own.
			ibString result;
			AddStringValue(result, cValue2);
			AddStringValue(result, cValue3);
			MakeStringValue(cValue1, std::move(result));
		}
	}
}

inline void SubValue(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3)
{
	CHECK_READONLY(SubValue);
	// The type is read into a LOCAL and the tag written only once the result
	// exists — the destination may be one of the operands (see AddValue).
	NUMBERS_IN_PLACE(MakeNumberValue, -);
	const ibValueTypes resultType = cValue2.GetType();
	if (resultType == ibValueTypes::TYPE_NUMBER) {
		const ibNumber numResult = cValue2.GetNumber() - cValue3.GetNumber();
		MakeNumberValue(cValue1, numResult);
	}
	else if (resultType == ibValueTypes::TYPE_DATE) {
		if (cValue3.m_typeClass == ibValueTypes::TYPE_DATE) { //date - date -> seconds
			// ⚠ SECONDS — THE UNIT `date ± number` SPEAKS. A date is held in milliseconds and a number added
			// to one is read as seconds (GetDate multiplies it by 1000), so the difference has to come back
			// in seconds for `(d + 86400) - d` to be 86400. It came back in milliseconds, a thousand times
			// the span: a day count written the ordinary way, `(to - from) / 86400 + 1`, gave 13001 for a
			// two-week vacation (the payroll demo, 2026-09-10).
			// …and counted on the wall, where every day is 86400 seconds (fdatetime.h).
			const ibNumber numResult = ibNumber(DateOperand(cValue2) - DateOperand(cValue3)) / ibNumber(1000LL);
			MakeNumberValue(cValue1, numResult);
		}
		else {
			MakeDateValue(cValue1, DateOperand(cValue2).AddMilliseconds(-DateShift(cValue3)));
		}
	}
	else {
		ibBackendRuntimeException::Error(_("Subtraction operation cannot be applied for this type (%s)"), cValue2.GetClassName());
	}
}

inline void MultValue(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3)
{
	CHECK_READONLY(MultValue);
	NUMBERS_IN_PLACE(MakeNumberValue, *);
	const ibValueTypes resultType = cValue2.GetType();
	if (resultType == ibValueTypes::TYPE_NUMBER) {
		const ibNumber numResult = cValue2.GetNumber() * cValue3.GetNumber();
		MakeNumberValue(cValue1, numResult);
	}
	else if (resultType == ibValueTypes::TYPE_DATE) {
		// Over the counts, as it always was: a product of dates means nothing on the calendar.
		if (cValue3.m_typeClass == ibValueTypes::TYPE_DATE) { //date * date -> number
			const ibNumber numResult = ibNumber(DateShift(cValue2)) * ibNumber(DateShift(cValue3));
			MakeNumberValue(cValue1, numResult);
		}
		else {
			MakeDateValue(cValue1, ibDateTime(DateShift(cValue2) * DateShift(cValue3)));
		}
	}
	else {
		ibBackendRuntimeException::Error(_("Multiplication operation cannot be applied for this type (%s)"), cValue2.GetClassName());
	}
}

inline void DivValue(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3)
{
	CHECK_READONLY(DivValue);
	// The divisor is read BEFORE the tag is written, which is also what keeps the
	// zero guard honest: with the tag stamped first, `x = y / x` on a string `x`
	// read a stale number, IsZero() was false, and the division went through.
	NUMBERS_IN_PLACE_DIVISOR(/);
	const ibValueTypes resultType = cValue2.GetType();
	if (resultType == ibValueTypes::TYPE_NUMBER) {
		const ibNumber flNumber3 = cValue3.GetNumber();
		if (flNumber3.IsZero())
			Raise(ibScriptError_DivideByZero);
		const ibNumber numResult = cValue2.GetNumber() / flNumber3;
		MakeNumberValue(cValue1, numResult);
	}
	else {
		ibBackendRuntimeException::Error(_("Division operation cannot be applied for this type (%s)"), cValue2.GetClassName());
	};
}

inline void ModValue(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3)
{
	CHECK_READONLY(ModValue);
	NUMBERS_IN_PLACE_DIVISOR(%);
	const ibValueTypes resultType = cValue2.GetType();
	if (resultType == ibValueTypes::TYPE_NUMBER) {
		const ibNumber num3 = cValue3.GetNumber();
		if (num3.IsZero())
			Raise(ibScriptError_DivideByZero);
		const ibNumber num2 = cValue2.GetNumber();
		MakeNumberValue(cValue1, num2 % num3);
	}
	else {
		ibBackendRuntimeException::Error(_("Modulo operation cannot be applied for this type (%s)"), cValue2.GetClassName());
	}
}

// Definition of the LINQ-filter three-valued NULL flag (declared in procUnitLambda.h).
constinit thread_local bool ts_threeValuedNullCompare = false;

namespace {

struct ibRegisterThreeValuedLocal {
	ibRegisterThreeValuedLocal()
	{
		ibFiberLocals::RegisterTrivial<bool>(
			[](void* dst) { *static_cast<bool*>(dst) = ts_threeValuedNullCompare; },
			[](const void* src) { ts_threeValuedNullCompare = *static_cast<const bool*>(src); });
	}
} s_registerThreeValuedLocal;

} // namespace


// SQL three-valued NULL: in a filter, a comparison with a NULL operand yields UNKNOWN
// instead of a Boolean. UNKNOWN is represented as TYPE_NULL (SQL: unknown ≡ null), so it both
// reads as "null" to the Kleene NOT/AND/OR (IsNullOperand) and drops in the WHERE (IsHasValue is
// false for TYPE_NULL). Returns true when it set the result to UNKNOWN (caller skips).
// `threeValued` is the instruction's answer — IS_THREE_VALUED_NULL (procUnitLambda.h).
inline bool CompareYieldsUnknown(ibValue& out, const ibValue& a, const ibValue& b, const bool threeValued)
{
	if (!threeValued) return false;
	if (!IsNullOperand(a) && !IsNullOperand(b)) return false;
	if (out.m_typeClass != ibValueTypes::TYPE_NULL) {
		if (out.m_typeClass != ibValueTypes::TYPE_EMPTY) out.Reset();   // a string's text or a heap-tier number is let go
		out.m_typeClass = ibValueTypes::TYPE_NULL;
	}
	return true;
}

//Implementation of comparison operators
inline void CompareValueGT(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CHECK_READONLY_COMPARE(CompareValueGT);
	NUMBERS_IN_PLACE(MakeBooleanValue, >);
	if (CompareYieldsUnknown(cValue1, cValue2, cValue3, threeValued)) return;
	const bool bResult = cValue2.CompareValueGT(cValue3) > 0;   // three-way int -> boolean '>'
	MakeBooleanValue(cValue1, bResult);
}

inline void CompareValueGE(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CHECK_READONLY_COMPARE(CompareValueGE);
	NUMBERS_IN_PLACE(MakeBooleanValue, >=);
	if (CompareYieldsUnknown(cValue1, cValue2, cValue3, threeValued)) return;
	const bool bResult = cValue2.CompareValueGE(cValue3);
	MakeBooleanValue(cValue1, bResult);
}

inline void CompareValueLS(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CHECK_READONLY_COMPARE(CompareValueLS);
	NUMBERS_IN_PLACE(MakeBooleanValue, <);
	if (CompareYieldsUnknown(cValue1, cValue2, cValue3, threeValued)) return;
	const bool bResult = cValue2.CompareValueLS(cValue3) < 0;   // three-way int -> boolean '<'
	MakeBooleanValue(cValue1, bResult);
}

inline void CompareValueLE(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CHECK_READONLY_COMPARE(CompareValueLE);
	NUMBERS_IN_PLACE(MakeBooleanValue, <=);
	if (CompareYieldsUnknown(cValue1, cValue2, cValue3, threeValued)) return;
	const bool bResult = cValue2.CompareValueLE(cValue3);
	MakeBooleanValue(cValue1, bResult);
}

inline void CompareValueEQ(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CHECK_READONLY_COMPARE(CompareValueEQ);
	NUMBERS_IN_PLACE(MakeBooleanValue, ==);
	if (CompareYieldsUnknown(cValue1, cValue2, cValue3, threeValued)) return;
	const bool bResult = cValue2.CompareValueEQ(cValue3);
	MakeBooleanValue(cValue1, bResult);
}

inline void CompareValueNE(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CHECK_READONLY_COMPARE(CompareValueNE);
	NUMBERS_IN_PLACE(MakeBooleanValue, !=);
	if (CompareYieldsUnknown(cValue1, cValue2, cValue3, threeValued)) return;
	const bool bResult = cValue2.CompareValueNE(cValue3);
	MakeBooleanValue(cValue1, bResult);
}

// `x in (item)` — equal to the item, or to an element of it when it is a list. Unknown when none is equal and one was NULL, as a
// query's IN answers.
inline void CompareValueIN(ibValue& cValue1, const ibValue& cValue2, const ibValue& cValue3, const bool threeValued)
{
	CompareValueEQ(cValue1, cValue2, cValue3, threeValued);
	if (IsHasValue(cValue1))
		return;
	std::vector<ibValue> values;
	if (!cValue3.GetListValues(values))
		return;   // one value: compared already
	bool unknown = false;
	for (const ibValue& element : values) {
		CompareValueEQ(cValue1, cValue2, element, threeValued);
		if (IsHasValue(cValue1))
			return;
		unknown = unknown || IsNullOperand(cValue1);
	}
	if (unknown)
		cValue1.m_typeClass = ibValueTypes::TYPE_NULL;
	else
		MakeBooleanValue(cValue1, false);
}

// CopyValue / MoveValue / IsEmptyValue / IsHasValue / SetTypeBoolean /
// SetTypeNumber moved to procUnitLambda.h — procUnitLINQ.cpp uses
// them as well. Math + compare helpers stay below (only Execute uses
// them).

// Was a macro that expanded BOTH raises at each of its three call sites, i.e.
// six formatted-message blocks inside the interpreting loop. The message choice
// is a property of the failure, not of the opcode, so it belongs in one
// out-of-line place — see the raise-helper note above.
IB_NOINLINE void RaiseMemberNotFound(const ibValue& variable, const ibString& name)
{
	// Which of the two it is depends on the VALUE, not on the opcode — so the
	// choice belongs here rather than at each of the call sites.
	if (!variable.IsReference())
		Raise(ibScriptError_MemberNotAggregate, name);

	// ⭐ THE RECEIVER IS NAMED BY ITS TYPE, and the members it has spelled similar to the one asked for beside it (Max,
	// 2026-11-19: a guess that is refused once goes into the platform - `Choose` asked of a query's result and
	// `TableHeight` of a spreadsheet document came back "Aggregate object field not found", naming neither). It was
	// left unnamed on 2026-09-04 because asking a reference what it is meant reading; a reference names its type from
	// its metaobject's type factory (reference.cpp, GetClassName), and the members are the table the lookup that missed
	// has just asked - nothing is read. A value whose class is not registered cannot say its type, and this refusal is
	// not to become that one: the value is then left unnamed.
	ibString type;
	try {
		type = variable.GetClassName();
	}
	catch (const ibCoreException&) {
		type = _("this value");
	}

	// ⭐ THE NAME IS THE VALUE'S, OF THE OTHER KIND: a property asked and a method of that name there, or a method asked
	// (RaiseMethodNotFound ends here) and a property. `RegisterRecords.Stock.Write = true` was refused "'Write' is not a
	// member of … - a member with a similar name: Write" (2026-12-09, a stand run) - the refusal offering the very name
	// it refused. A member a module keeps to itself is not seen through the dot, and is not named here either.
	const ibValue* const receiver = variable.GetRef();
	if (const long method = receiver->FindMethod(name); method >= 0 && !receiver->IsMethodScoped(method))
		Raise(ibScriptError_MemberIsMethod, name, type);
	if (const long prop = receiver->FindProp(name); prop >= 0 && !receiver->IsPropScoped(prop))
		Raise(ibScriptError_MemberIsProperty, name, type);

	const ibString similarNames = ibSimilarNames(name, variable);
	Raise(ibScriptError_MemberNotFound, name, similarNames.IsEmpty() ? type
		: ibString::Format(_("%s - a member with a similar name: %s"), type, similarNames));
}

// A METHOD the value does not have. A GLOBAL FUNCTION asked of a value is the commonest shape of
// this failure and the one a plain "no such member" explains worst. `x.ValueIsFilled()` reads like
// a method call, but ValueIsFilled is a function that TAKES the value — no receiver anywhere has
// it, so no amount of looking at x helps.
//
// ⚠ ONLY FOR A CALL (#365). A member READ or WRITE is a property, and a property is named whatever
// it is named: `Doc.Date` and `Params.Type` were answered "'Date' is a global function - it is not
// a member of this value" when the receiver simply had no such property, which reads as the
// compiler taking `.Date` for a call of Date() - and sent people looking at the parser instead of
// at the value.
IB_NOINLINE void RaiseMethodNotFound(const ibValue& variable, const ibString& name)
{
	const ibValue::ibMemberTable* const globals =
		ibValue::ibMemberTable::Shared<&ibValueSystemFunction_BindNames>();
	if (globals != nullptr && globals->FindMethod(name) >= 0) {
		Raise(ibScriptError_MemberIsGlobalFunction, name);
	}

	RaiseMemberNotFound(variable, name);
}

//Index arrays
inline bool SetArrayValue(ibValue& cValue1, const ibValue& cValue2, ibValue& cValue3)
{
	return cValue1.SetAt(cValue2, cValue3);
}

inline bool SetArrayValue(ibValue& cValue1, const ibValue& cValue2, ibValue&& cValue3)
{
	ibValue tmp = std::move(cValue3);
	return cValue1.SetAt(cValue2, tmp);
}

inline bool GetArrayValue(ibValue& cValue1, ibValue& cValue2, const ibValue& cValue3)
{
	ibValue retValue;
	if (cValue2.GetAt(cValue3, retValue)) {
		CopyValue(cValue1, retValue);
		return true;
	}
	return false;
}

void GetPropValue(ibValue& value, const ibValue& owner, const ibString& name)
{
	// ⭐ THE OBJECT THE SLOT HOLDS, ASKED FOR ONCE. A reference answers every question (FindProp, IsPropReadable,
	// GetPropVal…) through a virtual call that walks to its object first, so a read that asked the slot three times went
	// there three times, the same way to the same object. A value that is not a reference is its own object.
	ibValue* const receiver = owner.GetRef();
	const long lPropNum = receiver->FindProp(name);
	if (lPropNum < 0) RaiseMemberNotFound(owner, name);
	if (!receiver->IsPropReadable(lPropNum)) Raise(ibScriptError_PropNotReadable, name);
	ibValue vRet; const bool result = receiver->GetPropVal(lPropNum, vRet);
	if (result && vRet.IsReference())
		value = vRet;
	else if (result)
		CopyValue(value, vRet);
	// A module's own non-public variable is not seen through the dot; asked only of a refused read.
	else if (receiver->IsPropScoped(lPropNum))
		RaiseMemberNotFound(owner, name);
}

inline ibValue GetValue(const ibValue& cValue1)
{
	if (cValue1.m_bReadOnly
		&& !cValue1.IsReference()) {
		ibValue cVal;
		CopyValue(cVal, cValue1);
		return cVal;
	}
	return cValue1;
}

// ibValueIterator / ibValueFunction class definitions moved to
// procUnitLambda.h so procUnitLINQ.cpp (and any other future LINQ-
// adjacent TU) can hold them by value. Implementation-side artefacts —
// wxIMPLEMENT_DYNAMIC_CLASS + the CLSID statics + ibValueFunction's
// out-of-line bits — stay in this TU.

// g_valueIterator / g_valueFunction are now header-defined inline constexpr (procUnitLambda.h).

// LINQ machinery — CallLambdaWithArg / CallLambdaWith2Args /
// InvokeLambdaWithArg, the iterator-state classes, ibValueQuery,
// ibValueLinqDispatchImpl, ibValue::DispatchLinqMethod, and the
// FindLinqMethodByName resolver all live in procUnitLINQ.cpp.

//////////////////////////////////////////////////////////////////////
//						Construction/Destruction                    //
//////////////////////////////////////////////////////////////////////

// Out of line, and kept small. ExecuteFrame's prologue commits that whole
// frame before any of its checks run; on MSVC that commit is _chkstk, and
// the page past the reserve becomes a stack overflow the check never
// reaches. Asking here, the refusal still has kStackSlack under it.
// A native overflow is not turned into a script error from here: that
// catch skipped the frame guards, and the dump is the record of it.
IB_NOINLINE void ibProcUnit::Execute(ibRunContext* pContext, ibValue* pvarRetValue, bool bDelta)
{
	if (ibFiber::StackLow())
		RaiseStackLimit(ibSession::PUStateOf(ibSession::Current()));
	ExecuteFrame(pContext, pvarRetValue, bDelta);
}

IB_NOINLINE void ibProcUnit::ExecuteFrame(ibRunContext* pContext, ibValue* pvarRetValue, bool bDelta)
{
	struct ibTryLabel {

		ibTryLabel() :m_lStartLine(0), m_lEndLine(0) {}
		ibTryLabel(const long& lStartLine, const long& lEndLine) :m_lStartLine(lStartLine), m_lEndLine(lEndLine) {}

		long m_lStartLine, m_lEndLine;
	};

#ifdef DEBUG
	if (pContext == nullptr) {
		RuntimeError("No execution context defined!");
		if (m_pByteCode == nullptr)
			RuntimeError("No execution code set!");
	}
#endif

	pContext->SetProcUnit(this);

	// ONE Current() FOR THE WHOLE CALL. It used to be three: the guard resolved
	// the state, then the two caches below resolved the session and the state
	// again — and GetPUState() is Current() plus a member address, so every one of
	// them took the shared_lock and locked a weak_ptr. Resolved here, above the
	// guard, and handed down.
	ibSession*       const cancelSession = ibSession::Current();
	ibProcUnitState* const state         = ibSession::PUStateOf(cancelSession);

	ibProcStackGuard stackGuard(pContext, state);

	ibValue** pRefLocVars = pContext->m_pRefLocVars;

	// The frames this body reads by depth — THE FRAME'S, set by whoever made it: the unit's own list for a call of
	// this module, the lambda's for a lambda body (ibValueFunction::Execute). Never the unit's member read here: a
	// lambda running on this unit has a list of its own, and a named call beside it reads the module's.
	ibRunContext** const ppArrayContext = pContext->m_ppArrayContext;
	ibASSERT(ppArrayContext != nullptr);

	// The code, by a reference taken once — the loop reads it on every instruction; the unit holds it (m_pByteCode).
	const ibByteCode& cByteCode = *m_pByteCode;
	// …and its instructions by a plain pointer, taken once: `curCode` — which every operand macro
	// reads, several times per instruction — indexes this, not the vector. No reload of the vector
	// through the bytecode after every call, and in Debug no checked `operator[]` per operand. The
	// tape does not change while it runs (only the compiler appends to it).
	const ibByteUnit* const codeBase = cByteCode.m_listCode.data();

	long lCodeLine = pContext->m_lStart;
	// Loop walks to the bytecode tail; explicit termination is on
	// OPER_RET / OPER_ENDFUNC / OPER_ENDLFUNC / OPER_END (all set
	// lCodeLine = lFinish; break). Lambda invocation lands m_lStart
	// at info->lo + 1 and runs until OPER_ENDLFUNC — same termination
	// path as named functions.
	long lFinish = (long)cByteCode.m_listCode.size();
	long lPrevLine = ibNOT_FOUND;

	std::vector<ibTryLabel> tryList;

	// Cache once per Execute — interpreter state pointer + session
	// pointer. Both stable for the whole Execute (binding doesn't
	// change while the script thread runs); going through GetPUState
	// per opcode would pay shared_lock + map find via Current() each
	// time. Single cache-line reads in the hot loop instead.
	// (cancelSession / state resolved once at the top of Execute, above the guard.)

	// evalMode is a session-level flag the debugger toggles ONLY around a
	// watch-eval (a separate nested Execute); it never changes within one
	// Execute frame. Resolve it ONCE here instead of calling
	// ibBackendException::IsEvalMode() (= Current() + acquire-load) twice per
	// opcode in the hot loop below. cancelSession already IS Current().
	const bool evalMode = (cancelSession != nullptr && cancelSession->IsEvalMode());

	// Cooperative cancel / force-exit abort long-running loops; a sub-us
	// latency is invisible, so poll them once every kCancelPoll opcodes rather
	// than paying two acquire-loads on EVERY instruction. opTick is global to
	// the run, so even a 3-opcode tight loop is polled ~every kCancelPoll/3
	// iterations. (docs: interpreter hot-loop per-opcode overhead trim.)
	constexpr unsigned kCancelPoll = 1024;   // power of two -> mask test, not modulo
	unsigned opTick = 0;

	// A FAILURE MET IN THIS MODULE'S RUN — taken by its innermost Try (the run goes on at `lCodeLine`), or placed and
	// said. The same exception is rethrown after the catch has returned: a throw inside the handler is another frame on
	// MSVC, and a chain of them overflows the slack.
	std::exception_ptr propagate;
	// WHAT EACH HANDLER OF THIS FRAME CAUGHT, for the `Raise` with nothing after it: the failure itself - its kind goes with it - and
	// where it happened. The last error the thread made is not it: an undone transaction makes and swallows its own on the way, and
	// that one went up under the line of the `Raise` (2026-12-27). Kept by the handler's own lines, as a Try inside it has a handler too.
	// Made with the first one caught: a call that catches nothing pays for no list.
	struct ibCaughtError {
		long               m_from = 0;   // the handler's first instruction…
		long               m_to = 0;     // …and the one after its last
		std::exception_ptr m_error;
		ibErrorPlace       m_place;
	};
	std::optional<std::vector<ibCaughtError>> caughtList;
	// …and its words, ErrorDescription()'s answer, are the caller's again as this frame ends: a procedure called in a handler, with a Try
	// of its own, left its failure in place of the one being handled.
	ibON_BLOCK_EXIT_SET(state->m_caughtError, state->m_caughtError);
	// Any failure, of any kind: the innermost Try of this module takes it.
	const auto tryTakes = [&](const ibCoreException& err) -> bool {

		const long trySize = tryList.size() - 1;
		if (trySize < 0)
			return false;

		const long tryCodeLine = tryList[trySize].m_lEndLine;
		ibCaughtError caught;
		caught.m_from = tryCodeLine;
		caught.m_to = cByteCode.m_listCode[tryCodeLine - 1].m_param1.m_numIndex;   // where the Try's own end leaps over the handler
		caught.m_error = std::current_exception();
		caught.m_place = state->m_errorPlace;
		if (caught.m_place.IsEmpty())
			caught.m_place.Set(m_pByteCode, lCodeLine);
		if (!caughtList)
			caughtList.emplace();
		std::erase_if(*caughtList, [&caught](const ibCaughtError& held) { return held.m_from >= caught.m_from && held.m_to <= caught.m_to; });
		caughtList->push_back(std::move(caught));

		state->m_errorPlace.Reset(); //Error is handled in this module - erase the error location
		state->m_caughtError = err.GetErrorDescription();

		tryList.resize(trySize);
		lCodeLine = tryCodeLine;
		return true;
	};
	// Said as it leaves the run — by the run's first frame, from where the run met it. Said in the frame it happened in,
	// a failure a caller's Try takes reached the person as one, and the run went on behind it (#794). Thrown after the
	// catch, from this frame, not from the handler.
	// (An evaluation says it at every frame; the first said it, and the place it said it from is gone.)
	const auto report = [&](const ibCoreException& err) {
		if ((evalMode || state->GetCountRunContext() == state->m_runContextBase + 1) && !state->m_errorPlace.IsEmpty()) {
			const ibErrorPlace& place = state->m_errorPlace;
			ibBackendException::ProcessError(err, *place.m_byteCode, place.m_byteCode->m_listCode[place.m_errorLine]);
			state->m_errorPlace.Reset();
		}
	};

start_label:
	propagate = nullptr;

	// 🛑 NO SCRATCH BUFFERS LIVE HERE, and the attempt that put four of them here is
	// worth recording rather than repeating.
	//
	// A member read spells its property name out of the const pool through
	// `GetString()`, which returns a wxString BY VALUE — so the obvious move was
	// the allocation-free `GetString(ibString&)` plus one assign into a wxString
	// hoisted out of the loop. THE LISTING SAYS IT BUYS NOTHING: `FindProp` takes
	// a wxString, so a wxString must exist either way, and `wxString::assign` is
	// itself an `__imp_` call — every wxString operation in this build crosses the
	// DLL boundary. One imported call was traded for another, plus an indirection.
	//
	// ⚠ AND HOISTING HAS ITS OWN PRICE, which the loop hides: `Execute` is
	// RE-ENTERED — a nested module, a call, a method — so a buffer declared here is
	// constructed and destroyed once per CALL, not once per run. What looks like
	// amortising over a long loop is a tax on every short one (Max, 2026-09-09).
	//
	// The only place a saving was real is where wxString leaves the path
	// ENTIRELY — the string opcodes below, which carry `ibString` end to end.
	// GetString() now hands a string value's text out SHARED (one more owner, no
	// characters copied), so there is no buffer left to hoist at all.
	try { //slower by 2-3% for each nested module
		while (lCodeLine < lFinish) {

			// The line is per-opcode because a breakpoint asks for it; the MODULE
			// is not. It was written here too — the same pointer, on every single
			// instruction — and the guard around this run now sets it once and
			// puts back what was there.
			if (!evalMode)
				pContext->m_lCurLine = lCodeLine;

			// Cooperative cancel + force-exit, polled every kCancelPoll opcodes
			// (see prologue) instead of two acquire-loads on the per-opcode path
			// — the hot-loop win; abort latency stays sub-microsecond.
			//   force-exit: admin kick / GUI close / debug Destroy -> break, let
			//               the host clean up.
			//   cancel:     ibSession::Cancel (from anyone) -> unwind via
			//               ibBackendInterruptException.
			if (((++opTick & (kCancelPoll - 1)) == 0) && cancelSession != nullptr) {
				if (cancelSession->IsForceExit())
					break;
				if (ibRunCancelled(&state->m_runState))
					ibBackendInterruptException::Error();
			}

			//enter in debugger
			//
			// "Is anyone debugging?" is asked HERE, inline — it is EnterDebugger's own first line. A debug
			// server exists whenever an application is loaded (metadataApplication.cpp), attached or
			// not, so every instruction of every run made an out-of-line call only to hear "no" (2026-09-28).
			if (ibDebuggerServer* const dbg = debugServer; dbg != nullptr && !evalMode && dbg->IsDebugging())
				dbg->EnterDebugger(state, pContext, curCode, lPrevLine);

			switch (curCode.m_numOper)
			{
			// ⭐⭐ A TYPED OPERAND PICKS A DIFFERENT OPCODE, AND EVERY ONE IT CAN PICK IS ANSWERED HERE.
			// The compiler adds a tier to the instruction when it knows a type at compile time --
			// TYPE_DELTA1 number, 2 string, 3 date, 4 boolean (CorrectTypeDef / CheckTypeDef,
			// compileCode.cpp): on a subscript's index, on an If's condition, on a LET, and on a binary
			// operator whose LEFT side is a declared typed variable. A tier exists to skip the dispatch
			// where reading the payload straight off is the whole operation; where there is no such
			// shortcut the instruction still has to DO the thing.
			//
			// It did not. This switch has no default, so an opcode nobody wrote a case for falls
			// through and the instruction simply does not run: no value written, no error raised. Four
			// tiers times the opcodes a type can reach leaves gaps, and they were ordinary code -
			// MEASURED with scripts, not read off this file:
			//
			//   Procedure P(String a, String b)   `if (a = b)` never took the branch, for any pair.
			//   Procedure P(Boolean t, Boolean f) `if (t And Not f)` never took it either.
			//   A container read by a boolean key answered Undefined, and `c[True] = v` wrote nothing.
			//
			// The tiers that have no shortcut are ANSWERED BY THE GENERAL BODY, which is what they
			// would have run untyped: comparing two strings, AND / OR of anything, arithmetic on a kind
			// that has none (a boolean minus a boolean raises here, as it always should have). The two
			// subscript tiers below join the same bodies for the same reason - the typed array cases
			// that DO exist are byte-for-byte the untyped one, so there was never a shortcut to pick.
			//
			// The rule this keeps: a tier the compiler can write, this switch can run.
			//
			// Two opcodes are still outside it, untiered and with no case at all - OPER_CHECK_ARRAY
			// (compileCode.cpp ~2955, the check under a second subscript) and OPER_SET_ARRAY_SIZE
			// (~1075, the dimensions a declaration names). They fall through the same way and are
			// left for a change of their own: what they should DO is a question, not a label.
			case OPER_CONST: CopyValue(variable1, cByteCode.m_listConst[index2]); break;
			case OPER_CONSTN: SetTypeNumber(variable1, index2); break;
			// ⭐ AND WHAT THE DATE AND BOOLEAN TIERS DID WITH A VALUE was write its field and leave the
			// tag alone, exactly as the comparisons did: `Date dst; dst = src;` came out EMPTY, and so
			// did a boolean one (measured). The date arithmetic was wrong a second way - two dates
			// subtracted to raw MILLISECONDS in a date-shaped slot, where the general body answers
			// seconds as a Number, which is the answer a script is written against (SubValue says so
			// where it divides by 1000). Neither tier had a shortcut worth keeping, so both are gone
			// and the general bodies answer for them: a copy that copies, arithmetic that means what
			// it means elsewhere, and a kind that has no arithmetic raising rather than staying quiet.
			case OPER_ADD + TYPE_DELTA3:
			case OPER_ADD + TYPE_DELTA4:
			case OPER_ADD: AddValue(variable1, cvariable2, cvariable3); break;
			case OPER_SUB + TYPE_DELTA3:
			case OPER_SUB:
			case OPER_SUB + TYPE_DELTA2:
			case OPER_SUB + TYPE_DELTA4: SubValue(variable1, cvariable2, cvariable3); break;
			case OPER_DIV + TYPE_DELTA3:
			case OPER_DIV:
			case OPER_DIV + TYPE_DELTA2:
			case OPER_DIV + TYPE_DELTA4: DivValue(variable1, cvariable2, cvariable3); break;
			case OPER_MOD + TYPE_DELTA3:
			case OPER_MOD:
			case OPER_MOD + TYPE_DELTA2:
			case OPER_MOD + TYPE_DELTA4: ModValue(variable1, cvariable2, cvariable3); break;
			case OPER_MULT + TYPE_DELTA3:
			case OPER_MULT:
			case OPER_MULT + TYPE_DELTA2:
			case OPER_MULT + TYPE_DELTA4: MultValue(variable1, cvariable2, cvariable3); break;
			case OPER_LET + TYPE_DELTA3:
			case OPER_LET + TYPE_DELTA4:
			case OPER_LET:
				if (array2 == DEF_VAR_TEMP_MOVE)   // an expression's temporary — compileContext.h
					MoveValue(std::move(variable1), std::move(variable2));
				else
					CopyValue(variable1, cvariable2);
				break;
			case OPER_INVERT + TYPE_DELTA3:
			case OPER_INVERT + TYPE_DELTA4:
			case OPER_INVERT: SetTypeNumber(variable1, -cvariable2.GetNumber()); break;
			case OPER_NOT:
			case OPER_NOT + TYPE_DELTA1:
			case OPER_NOT + TYPE_DELTA2:
			case OPER_NOT + TYPE_DELTA3:
				// Kleene NOT(UNKNOWN)=UNKNOWN in a LINQ filter (IS_THREE_VALUED_NULL); else two-valued.
				if (IS_THREE_VALUED_NULL(curCode) && IsNullOperand(cvariable2)) variable1.m_typeClass = ibValueTypes::TYPE_NULL;   // UNKNOWN == SQL NULL (IsNullOperand keys on TYPE_NULL)
				else SetTypeBoolean(variable1, IsEmptyValue(cvariable2));
				break;
			case OPER_AND:
			case OPER_AND + TYPE_DELTA1:
			case OPER_AND + TYPE_DELTA2:
			case OPER_AND + TYPE_DELTA3:
			case OPER_AND + TYPE_DELTA4:
				if (IS_THREE_VALUED_NULL(curCode)) {           // FALSE dominates; else UNKNOWN if any; else TRUE
					const bool aF = !IsHasValue(cvariable2) && !IsNullOperand(cvariable2);
					const bool bF = !IsHasValue(cvariable3) && !IsNullOperand(cvariable3);
					if (aF || bF) SetTypeBoolean(variable1, false);
					else if (IsNullOperand(cvariable2) || IsNullOperand(cvariable3)) variable1.m_typeClass = ibValueTypes::TYPE_NULL;   // UNKNOWN == SQL NULL (IsNullOperand keys on TYPE_NULL)
					else SetTypeBoolean(variable1, true);
				}
				else if (IsHasValue(cvariable2) && IsHasValue(cvariable3)) SetTypeBoolean(variable1, true);
				else SetTypeBoolean(variable1, false);
				break;
			case OPER_OR:
			case OPER_OR + TYPE_DELTA1:
			case OPER_OR + TYPE_DELTA2:
			case OPER_OR + TYPE_DELTA3:
			case OPER_OR + TYPE_DELTA4:
				if (IS_THREE_VALUED_NULL(curCode)) {           // TRUE dominates; else UNKNOWN if any; else FALSE
					if (IsHasValue(cvariable2) || IsHasValue(cvariable3)) SetTypeBoolean(variable1, true);
					else if (IsNullOperand(cvariable2) || IsNullOperand(cvariable3)) variable1.m_typeClass = ibValueTypes::TYPE_NULL;   // UNKNOWN == SQL NULL (IsNullOperand keys on TYPE_NULL)
					else SetTypeBoolean(variable1, false);
				}
				else if (IsHasValue(cvariable2) || IsHasValue(cvariable3)) SetTypeBoolean(variable1, true);
				else SetTypeBoolean(variable1, false);
				break;
			case OPER_IN: CompareValueIN(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_EQ:
			case OPER_EQ + TYPE_DELTA2: CompareValueEQ(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_NE:
			case OPER_NE + TYPE_DELTA2: CompareValueNE(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_GT:
			case OPER_GT + TYPE_DELTA2: CompareValueGT(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_LS:
			case OPER_LS + TYPE_DELTA2: CompareValueLS(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_GE:
			case OPER_GE + TYPE_DELTA2: CompareValueGE(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_LE:
			case OPER_LE + TYPE_DELTA2: CompareValueLE(variable1, cvariable2, cvariable3, IS_THREE_VALUED_NULL(curCode)); break;
			case OPER_IF: {
				// A boolean condition — what a comparison leaves — is read where it lies; anything else
				// asks its own emptiness.
				//
				// An `and` marks its test (m_param4 = LINQ_THREE_VALUED_NULL) so a SQL NULL left
				// side does not skip the right one. UNKNOWN does not decide the conjunction.
				const ibValue& condition = cvariable1;
				if (curCode.m_param4.m_numIndex == LINQ_THREE_VALUED_NULL && IsNullOperand(condition))
					break;
				if (condition.m_typeClass == ibValueTypes::TYPE_BOOLEAN ? !condition.m_bData : IsEmptyValue(condition))
					lCodeLine = index2 - 1;
				break;
			}
			case OPER_FOR:
				if (cvariable1.m_typeClass != ibValueTypes::TYPE_NUMBER)
					RuntimeError("Only variables with type can be used to organize the loop \"number\"");
				// PAST THE BOUND, not equal to it — and the difference is two defects.
				//
				// `==` meant the body ran for [from, to) while the language reference
				// says the range is INCLUSIVE (docs/private/script-language.md §"for (i = 1 To
				// 10) — numeric range, inclusive") and the syntax helper shows the same
				// shape. Every counted loop in every application silently dropped its
				// last iteration: a probe function summing 0.01 a thousand times
				// returned 9.99, which reads as a rounding bug in the money type rather
				// than as an off-by-one in the loop.
				//
				// And an EMPTY OR BACKWARDS RANGE never met the equality at all, so
				// `for (i = 5 To 1)` did not run zero times — it ran forever. Measured:
				// 51 iterations before a hand-written Break stopped it. That is the
				// commonest way an empty collection is walked (`1 To arr.Count()` when
				// the count is 0 hits the same wall from the other side).
				//
				// One comparison answers both, because "have we gone past the end" is
				// the question the loop was always asking.
				{
					// The bound is read as a number whatever it holds: a number's own field, anything
					// else through GetNumber — its word may be a string's text or a boolean's byte.
					const ibValue& bound = cvariable2;
					if (cvariable1.m_fData > (bound.m_typeClass == ibValueTypes::TYPE_NUMBER ? bound.m_fData : bound.GetNumber()))
						lCodeLine = index3 - 1;
				}
				break;
			case OPER_FOREACH:
			{
				bool needsCreate = (g_valueIterator != variable3.GetClassType());
				if (!needsCreate) {
					// Slot already holds an iterator. If we did NOT arrive
					// via OPER_NEXT_ITER, an enclosing-loop iteration left
					// the cursor mid-walk (Break leak). Drop and rebuild
					// from variable2 — the OPER_LET above may have reassigned
					// the iterable, so keeping the old snapshot would walk
					// stale data.
					ibValueIterator* it = AsIterator(variable3);
					if (!it->ConsumeHot()) {
						variable3.Reset();
						needsCreate = true;
					}
				}
				if (needsCreate) {
					auto newIterator = variable2.CreateIterator();
					// Said with the value's own name and the road that works: an object MANAGER
					// (`Documents.Orders`) is the one people reach for in `from o in …`, and it holds no
					// rows — the rows of the database are walked through `Data.Documents.Orders`.
					if (!newIterator)
						RuntimeError("A value of type '%s' cannot be walked - it has no rows to go through. The rows of the database "
						             "are walked through Data (Data.Catalogs.Goods, Data.Documents.Orders), not through a manager.",
							variable2.GetClassName());
					CopyValue(variable3, ibValue(new ibValueIterator(std::move(newIterator))));
				}
				ibValueIterator* iterator = AsIterator(variable3);
				if (!iterator->MoveNext(variable1)) {
					variable3.Reset(); lCodeLine = index4 - 1;
				}
			} break;
			case OPER_NEXT:
			{
				if (variable1.m_typeClass == ibValueTypes::TYPE_NUMBER)
					variable1.m_fData++;
				lCodeLine = index2 - 1;
			} break;
			case OPER_NEXT_ITER:
			{
				// Sign the slot "hot" so the next OPER_FOREACH knows we
				// arrived through normal iteration (not through Break +
				// outer-loop re-entry). Advance happens inside
				// OPER_FOREACH's MoveNext.
				if (variable1.GetClassType() == g_valueIterator) {
					ibValueIterator* it = AsIterator(variable1);
					it->MarkHot();
				}
				lCodeLine = index2 - 1;
			} break;
			case OPER_NEW:
			{
				ibValue* pRetValue = &variable1;
				ibRunContextSmall cRunContext(array2, ibRunLifetime::PerCall);
				cRunContext.m_lParamCount = array2;

				// 🛑 READ BEFORE THE LOOP. `index3` is a macro over `curCode`, which is
				// `m_listCode[lCodeLine]` — and the argument loop below ADVANCES lCodeLine. Reading
				// the class after it would read the LAST ARGUMENT's third operand, which is zero,
				// and the refusal says "Error creating object '0'" (measured 2026-09-09: every test
				// whose `New` had arguments; `New Array` with none was fine, which is what made it
				// look like a type problem rather than a cursor one). The name this replaces was
				// read here for exactly the same reason.
				const ibClassId classId = ClassIdOf(cByteCode.m_listConst[index3]);

				//load parameters
				for (long i = 0; i < cRunContext.m_lParamCount; i++) {
					lCodeLine++;
					// A CONSTANT ARRIVES AS OPER_SETCONST, and this loop did not
					// read the opcode at all — it inspected the operand and hoped.
					// The hope was that a const-pool entry is always m_bReadOnly;
					// where it is not, the else branch WRITE-resolves a const slot
					// and raises "Attempt to write to a constant value" —
					// `New Structure("Name, Amount", "A", 100)`, i.e. every
					// structure literal the corpus builds.
					//
					// The rule already exists twice, on OPER_CALL_METHOD and
					// OPER_CALL_LINQ, and EmitArgument's own comment says three
					// emitters share it. This was the fourth reader and it did not.
					if (curCode.m_numOper == OPER_SETCONST) {
						LOAD_ARG_CONST(cRunContext.m_pLocVars[i]);
					}
					else if (index1 >= 0) {
						if (cvariable1.m_bReadOnly && !cvariable1.IsReference()) {
							CopyValue(cRunContext.m_pLocVars[i], cvariable1);
						}
						else {
							cRunContext.m_pRefLocVars[i] = &variable1;
						}
					}
				}
				// ⭐⭐ BY ID, AND THE COMPILER WROTE IT DOWN. This used to read the class NAME out of
				// the const pool — a wxString built and destroyed per execution, through a DLL
				// import — and hand it to `CreateObject(name, …)`, which is `GetIdObjectFromString`
				// followed by the very call below. The compiler had already proved the name names a
				// registered value ctor (compileCode.cpp refuses to emit otherwise), so the lookup
				// was re-deciding at runtime, per `New`, a question already answered at compile time.
				//
				// The id round-trips through the operand as a signed 64 (`w_s64` / `r_s64`), which
				// preserves the bit pattern of the uint64 it is; the cast back is what makes it the
				// same number, not a conversion.
				CopyValue(*pRetValue, ibValue::CreateObject(classId,
					cRunContext.m_lParamCount > 0 ? cRunContext.m_pRefLocVars : nullptr, cRunContext.m_lParamCount));
			} break;
			case OPER_SET_A:
			case OPER_SET_SCOPE://writable member of a scope binding — identical parent+prop write
			{//setting attribute
				// A member's name lies in the constant pool as a STRING value (the compiler writes it so),
				// and its text is read where it lies — no copy, nothing converted on the way to FindProp.
				const ibString& strPropName = cByteCode.m_listConst[index2].m_sData;
				ibValue* pVariable1 = &variable1;
				// The object asked once — see OPER_GET_A. The write itself goes through the slot: a read-only
				// (const) reference refuses it there.
				const ibValue* const receiver = pVariable1->GetRef();
				const long lPropNum = receiver->FindProp(strPropName);
				if (lPropNum < 0) RaiseMemberNotFound(*pVariable1, strPropName);
				if (!receiver->IsPropWritable(lPropNum)) Raise(ibScriptError_PropNotWritable, strPropName);
				// A module's own non-public variable is not seen through the dot; asked only of a refused write.
				if (!pVariable1->SetPropVal(lPropNum, GetValue(cvariable3)) && receiver->IsPropScoped(lPropNum))
					RaiseMemberNotFound(*pVariable1, strPropName);
				if (array1 == DEF_VAR_TEMP_MOVE)
					pVariable1->Reset();   // the link before is let go — see OPER_GET_A
			} break;
			case OPER_GET_A://get attribute
			case OPER_GET_SCOPE://bare member of a scope binding — identical parent+prop resolve
			{
				ibValue* pVariable2 = &variable2;
				const ibString& strPropName = cByteCode.m_listConst[index3].m_sData;
				// Scope-local props (ThisObject / ThisForm / RegisterRecords)
				// are bc-internal: host's own code reaches them through
				// its own m_listVar (compile-time), not through chain
				// access. In eval mode (`m_bExpressionOnly`) any chain
				// hop landing on such a prop must be denied — debugger
				// watch should not be able to walk into a foreign
				// object's "self" handle. Asked first, and only there: the
				// read is the one door (GetPropValue).
				if (cByteCode.m_bExpressionOnly) {
					const ibValue* const receiver = pVariable2->GetRef();
					const long lPropNum = receiver->FindProp(strPropName);
					if (lPropNum >= 0 && receiver->IsPropScoped(lPropNum))
						Raise(ibScriptError_PropScopeLocal, strPropName);
				}
				GetPropValue(variable1, *pVariable2, strPropName);
				// ⭐ A LINK LETS GO OF THE LINK BEFORE when that one is an expression's temporary
				// (compileContext.h, DEF_VAR_TEMP_MOVE) — read once, it carried the value here and nothing
				// reads it again. It held the object until the frame ended, so `Excel.Workbooks.Count` kept
				// a Workbooks, and with it Excel, alive after `Quit` (2026-11-03). The same in every link:
				// a method, an index, a member or an element written.
				if (array2 == DEF_VAR_TEMP_MOVE)
					pVariable2->Reset();
				break;
			}
			case OPER_GET_EXTERN://named binder handle (export) — value staged in the slot (m_param2)
			case OPER_GET_CONTEXT://named binder handle (context: ThisObject/ThisForm) — same
			{
				// Lazy: the relaxed pre-flight leaves an unbound slot Undefined;
				// copy the slot value out to the dest temp, preserving references
				// so member access (`.X`) walks the live handle.
				ibValue* pRetValue = &variable1;
				if (variable2.IsReference())
					*pRetValue = variable2;
				else
					CopyValue(*pRetValue, variable2);
				break;
			}
			case OPER_SET_EXTERN://assign back to a named handle's slot (rare — handles are read-only)
			case OPER_SET_CONTEXT:
			{
				CopyValue(variable1, GetValue(cvariable3));
				break;
			}
			case OPER_CALL_METHOD://method call
			{
				ibValue* pRetValue = &variable1;
				ibValue* pVariable2 = &variable2;
				// The object asked once — see OPER_GET_A; a call asks it five times and more.
				ibValue* const receiver = pVariable2->GetRef();
				// Asked here: loading the arguments below moves curCode to the last of them.
				const bool receiverMoves = array2 == DEF_VAR_TEMP_MOVE;

				const ibString& funcName = cByteCode.m_listConst[index3].m_sData;
				// THE NUMBER THE COMPILER FOUND (index4, plus one; 0 = not stamped) when the receiver's
				// method there carries the name's hash the compiler stamped beside it (array4) — two
				// integers, a context method's, whose table the compiler read — and by name otherwise. The
				// bytecode stays a const template: nothing is written back into it (the runtime cache that
				// once patched m_param4 was removed for that). LINQ pipeline ops (Where / Select / ...) are
				// NOT here — the compiler emits OPER_CALL_LINQ.
				long lMethodNum = static_cast<long>(index4) - 1;
				uint32_t hash = 0;	// 0 = no answer: not stamped, or no such method there
				if (lMethodNum >= 0)
					receiver->GetMethodName(lMethodNum, &hash);
				if (hash == 0 || hash != static_cast<uint32_t>(array4)) {
					lMethodNum = receiver->FindMethod(funcName);
					// A module's own non-public procedure is not seen through the dot. Asked here only: a
					// number the compiler stamped is a context's method, and a scoped one is never pushed.
					if (lMethodNum >= 0 && receiver->IsMethodScoped(lMethodNum))
						lMethodNum = ibNOT_FOUND;
				}

				if (lMethodNum < 0)
					RaiseMethodNotFound(variable2, funcName);

				// The frame must cover what the METHOD may read, not merely what
				// the caller passed: implementations index paParams[0..GetNParams)
				// without consulting the count they were given (ibValueArray::Add
				// does `*paParams[0]` outright), and the arity check below only
				// catches TOO MANY arguments, never too few. So a slot the method
				// can reach must exist and be empty rather than absent.
				//
				// This used to be std::max(array3, MAX_STATIC_VAR) — 25 slots for
				// every method call, whatever its arity, which is what made the
				// frame work land nowhere on this path (docs/private/runtime-perf.md §5.6).
				// The method's own arity is the honest bound, and it is already
				// being fetched for the check. ibNOT_FOUND means "arity unknown",
				// and there a blanket width is the only safe answer — a width chosen
				// for THIS question (procContext.h, kSlotsWhenArityUnknown) rather than
				// MAX_STATIC_VAR, which answered a different one and answered it by
				// the size of a pointer.
				const long paramCount = receiver->GetNParams(lMethodNum);
				ibRunContextSmall cRunContext(paramCount == ibNOT_FOUND
					? std::max((long)array3, kSlotsWhenArityUnknown)
					: std::max((long)array3, paramCount), ibRunLifetime::PerCall);
				cRunContext.m_lParamCount = array3;

				// TWO DIFFERENT COUNTS, and only one of them is the frame's.
				//
				// The frame covers every slot the METHOD may reach (array3 =
				// declared), because implementations index paParams[] by their own
				// arity. What an implementation is TOLD, though, must be what the
				// CALLER wrote — `lSizeArray > 1` is how it asks whether an
				// optional argument was given, and answering with the declared
				// count made it read a padded, empty slot as a real one:
				// `Message("text")` raised "Variable type does not support this
				// operation" on the commonest line in the language.
				// …and on THIS emitter the caller's count is array3. The operand
				// layout is the emitter's convention, not a universal one: the
				// tree compiler put the DECLARED count in m_param3 and had to
				// carry the caller's in m_param4, while this one puts the
				// caller's count in m_param3 directly (`m_param3.m_numArray =
				// listParam.size()`) and never writes m_param4 at all.
				//
				// Reading m_param4 here — carried over from that other emitter —
				// made every `obj.Method(arg)` report ZERO arguments, so every
				// optional-argument overload took the wrong branch:
				// `arr.Sum(selector)` silently summed without the selector.
				// A runtime half moved without its compiler half.
				const long realParamCount = array3;

				// THE INVARIANT the frame sizing above exists for: every slot the
				// method may reach by its own declared arity is constructed, so a
				// call that passes fewer arguments hands it an empty value rather
				// than uninitialised memory. Implementations index paParams[i]
				// without checking lSizeArray, and this is what makes that safe.
				// It is pinned by tests/test_methodArity.cpp.
				//
				// NOT a wxASSERT here: wxDEBUG_LEVEL is 1 even in Release, so an
				// assert survives into the shipped build as a branch plus a
				// wxOnAssert call carrying file / line / function / message.
				// Measured here it was small (38 736 -> 38 624 bytes when
				// removed), but it buys nothing this loop needs — the invariant
				// is pinned by tests/test_methodArity.cpp, which is both stronger
				// and free at run time.

				// too many parameters — per-class methods have a meaningful
				// compile-time GetNParams.
				{
					// ibNOT_FOUND = "as many as it is given" (a negative declared
					// arity), and the frame above is already sized for it. It must
					// be excluded from the upper bound FIRST — `-1 < anything` is
					// true, so the bound rejected every call to such a method and
					// the clause below it, which is the one written for this case,
					// could never be reached.
					if (paramCount != ibNOT_FOUND && paramCount < cRunContext.m_lParamCount)
						Raise(ibScriptError_ManyParams, funcName);
					else if (paramCount == ibNOT_FOUND && cRunContext.m_lParamCount == 0)
						Raise(ibScriptError_ManyParams, funcName);
				}

				//load parameters
				for (long i = 0; i < cRunContext.m_lParamCount; i++) {
					lCodeLine++;
					// OPER_SETCONST passes a constant directly from the
					// const-pool. Without this branch the default OPER_SET
					// path resolves param1 as a frame slot (m_numArray=0,
					// m_numIndex=const-pool-idx) — fetches garbage, breaks
					// `obj.Method("name", value)` where the name string is
					// emitted as OPER_SETCONST. Mirrors the OPER_CALL
					// arg-load below; missing here until first script call
					// chain emitted via select-{ } anon Structure exposed it.
					// AN OMITTED ARGUMENT IS ALSO AN OPER_SETCONST. A call emits one
					// argument opcode per DECLARED parameter, and the tail the caller
					// did not write is padded with the DEF_VAR_DEFAULT sentinel (-2)
					// — so `index1` is negative and indexing the const pool with it
					// walks off the vector. `Message("text")` is exactly that shape:
					// the procedure declares two parameters and scripts pass one.
					//
					// The guard belongs on BOTH branches, and the one below has always
					// had it. Its absence here left the slot untouched — which is what
					// an omitted argument means — only by accident of the sentinel
					// failing the sibling test.
					if (curCode.m_numOper == OPER_SETCONST) {
						LOAD_ARG_CONST(cRunContext.m_pLocVars[i]);
					}
					else if (index1 >= 0) {
						if (cvariable1.m_bReadOnly && !cvariable1.IsReference()) {
							CopyValue(cRunContext.m_pLocVars[i], cvariable1);
						}
						else {
							cRunContext.m_pRefLocVars[i] = &variable1;
						}
					}
					// ⭐ A HOLE ASKS THE VALUE WHOSE METHOD IT IS. The default is the callee's — a script's
					// function answers from its declaration, a built-in answers nothing and keeps the empty
					// slot it always got. An argument written as Undefined is an argument, and is not asked.
					if (index1 < 0)
						receiver->GetParamDefValue(lMethodNum, i, cRunContext.m_pLocVars[i]);
				}

				if (receiver->HasRetVal(lMethodNum)) {
					// ⭐ A METHOD THAT ANSWERED NOTHING ANSWERS UNDEFINED — never the previous call's value. This slot is
					// the one calls write their answers into; a method that returned false without writing it left
					// whatever the call before had put there, and the script read that as THIS call's answer
					// (SpreadsheetDocument.Area past a table's end repeated its last figure, 2026-09-28).
					if (!receiver->CallAsFunc(lMethodNum, *pRetValue, cRunContext.m_pRefLocVars, realParamCount))
						*pRetValue = ibValue();
				}
				else {
					// `x = SomeProcedure()` — caught by LOOKING AT THE NEXT OPCODE:
					// if it copies this call's return slot somewhere, the caller
					// wanted a value from something that returns none.
					//
					// The operand is READ, not write-resolved. It used to be taken
					// through `variable2` (ResolveWrite), and a write-resolve of a
					// CONSTANT raises — so an ordinary
					//
					//     Message("text")
					//     k = 3
					//
					// died with "Attempt to write to a constant value", because the
					// unrelated assignment simply happened to be the next opcode
					// and its source is a const-pool entry. Every procedure call
					// followed by assigning a literal had it.
					if (cByteCode.m_listCode[lCodeLine + 1].m_numOper == OPER_LET) {
						lCodeLine++;
						const ibValue* pNextVariable2 = &cvariable2;
						lCodeLine--;
						if (static_cast<const ibValue*>(pRetValue) == pNextVariable2)
							Raise(ibScriptError_UseProcedureAsFunction, funcName);
					}
					else if (cByteCode.m_listCode[lCodeLine + 1].m_numOper == OPER_RET) {
						lCodeLine++;
						const ibValue* pNextVariable1 = &cvariable1;
						lCodeLine--;
						if (static_cast<const ibValue*>(pRetValue) == pNextVariable1)
							Raise(ibScriptError_UseProcedureAsFunction, funcName);
					}
					// ⭐ A PROCEDURE THE VALUE DID NOT CARRY OUT IS REFUSED, not passed over: false is how a value says
					// it did nothing, and the module went on as if it had (backend_exception.cpp says where).
					if (!receiver->CallAsProc(lMethodNum, cRunContext.m_pRefLocVars, realParamCount))
						Raise(ibScriptError_ProcedureNotDone, funcName);
				}
				if (receiverMoves)
					pVariable2->Reset();   // the link before is let go — see OPER_GET_A
			} break;
			// ⭐⭐ THE LOOP OFFERS ITS PREDICATE TO THE SOURCE — see OPER_LINQ_NARROW in codeDef.h.
			//
			// The tree is READ off the instructions standing right here, so nothing had to be stored
			// for this: no query tree in the bytecode, no serialisation of one, no version for it.
			// A source that can run the predicate server-side replaces itself with a narrowed one;
			// anything else leaves the slot exactly as it was and the loop filters as it would have.
			//
			// Silent by design: this is an OFFER, and a refusal is the ordinary answer. What the
			// step DID is said by the source itself when it matters (valueQueryable.cpp).
			case OPER_LINQ_NARROW:
			{
				if (ibLinqSource* source = nullptr; index2 != 0 && variable1.ConvertToValue(source))
					source->NarrowByInstructions(cByteCode, (long)index2, (long)curCode.m_param2.m_numArray, curCode.m_param4, curCode.m_param3,
						[pRefLocVars, ppArrayContext, &cByteCode, bDelta](long frame, long slot) -> const ibValue& {
							return ResolveRead(frame, slot, pRefLocVars, ppArrayContext, cByteCode, bDelta); });
				break;
			}
			// ⭐⭐ THE BLOCK'S `lock`, before its loop reads a row — see OPER_LINQ_LOCK in codeDef.h and ibLinqLock.
			// Not an offer: a source that cannot be held refuses, and so does the source itself when the where
			// says no key. p3 = 0: the block wrote no `lock`, the place stays empty.
			case OPER_LINQ_LOCK:
				if (curCode.m_param3.m_numIndex != 0)
					ibLinqLock(variable1, cByteCode, (long)index2, (long)curCode.m_param2.m_numArray,
						curCode.m_param4, curCode.m_param3.m_numIndex == 2,
						[pRefLocVars, ppArrayContext, &cByteCode, bDelta](long frame, long slot) -> const ibValue& {
							return ResolveRead(frame, slot, pRefLocVars, ppArrayContext, cByteCode, bDelta); });
				break;

			// ⭐⭐ WHAT A COMPILED PIPELINE DOES TO ITS OWN COLLECTION — see codeDef.h for the operands
			// and procUnitLINQ.cpp for why that collection is not a script Array. Three instructions
			// and no object built by name: the collection is made in its frame slot on first use.
			case OPER_LINQ_SEEN:
				SetTypeBoolean(variable1, ibLinqSeen(variable2, cvariable3));
				break;

			// p2 = the row (SKIP when this instruction carries only a further key), p3 = the key
			// (SKIP when the query does not order), p4 = which key it is (index) and its way (array,
			// 1 = descending). See ibLinqKeep.
			case OPER_LINQ_KEEP:
				ibLinqKeep(variable1,
					array2 == DEF_VAR_SKIP ? nullptr : &cvariable2,
					array3 == DEF_VAR_SKIP ? nullptr : &cvariable3,
					(long)curCode.m_param4.m_numIndex,
					curCode.m_param4.m_numArray != 0);
				break;

			// p2 = the rows to skip, p3 = the rows to take; the side this clause is not is SKIP. See ibLinqWindow.
			case OPER_LINQ_WINDOW:
				ibLinqWindow(variable1,
					array2 == DEF_VAR_SKIP ? nullptr : &cvariable2,
					array3 == DEF_VAR_SKIP ? nullptr : &cvariable3);
				break;

			case OPER_LINQ_BUCKET:
				ibLinqBucket(variable1, cvariable2, cvariable3);
				break;

			case OPER_LINQ_BUCKET_GET:
				ibLinqBucketGet(variable1, variable2, cvariable3);
				break;

			case OPER_LINQ_RESULT:
				// index3: what it answers with, array3: in what order — LINQ_RESULT_* / LINQ_ORDER_* (procUnit.h).
				if (index3 == LINQ_RESULT_GROUPS) ibLinqGroups(variable1, variable2);
				else             ibLinqResult(variable1, variable2, (int)array3, (int)index3,
					index4 > 0 ? cByteCode.m_listConst[index4 - 1].m_sData : ibEmptyString);
				break;

			// The projection. The names are read from the const pool only while the shape is being
			// made — once per query; the field stores that follow carry positions, not names.
			// THE NAMES ARE HANDED OVER PER ROW EVEN THOUGH THE SHAPE IS BUILT ONCE — `ibLinqRow`
			// splits them for the FIRST row only. So they are lent where they lie (m_sData): the
			// callee takes the engine's own string, and nothing is built per row. (With a wxString
			// parameter one was built on every row either way — measured 2026-09-09.)
			case OPER_LINQ_ROW:
				ibLinqRow(variable1, variable2,
					cByteCode.m_listConst[index3].m_sData, (long)array3);
				break;

			case OPER_LINQ_FIELD:
				ibLinqField(variable1, cvariable2, (long)index3);
				break;

			case OPER_CALL_LINQ:
			{ //universal pipeline method on an iterable receiver — Where /
				// Select / OrderBy / GroupBy / Join / Skip / Take / ... .
				// Compile-side (compileCode.cpp method-call emit) detects
				// LINQ method names via ibValue::FindLinqMethodByName and
				// chooses this opcode over OPER_CALL_METHOD. Operand layout
				// mirrors OPER_CALL_METHOD with one diff:
				//   m_param3.m_numIndex = ibLinqMethod enum value
				//                         (NOT a const-string index)
				//   m_param3.m_numArray = caller arg count
				// Runtime reads the enum id straight, no FindMethod string
				// walk, no const-pool lookup.
				ibValue* pRetValue = &variable1;
				ibValue* pVariable2 = &variable2;
				const long enumId   = index3;   // ibLinqMethod (as long)
				const long argCount = array3;

				// THE CALLER'S COUNT IS THE FRAME, and here that is not merely an
				// honest bound but the whole cost. This used to be
				// std::max(argCount, MAX_STATIC_VAR) — the last survivor of the
				// blanket sizing that OPER_CALL_METHOD shed above (§5.6 of
				// docs/private/runtime-perf.md) — so every LINQ step built ten ibValue on
				// x86 and TWENTY-FIVE on x64 to hold the nought-to-two a pipeline
				// operator takes. On the path where a pipeline runs an operator
				// PER ELEMENT.
				//
				// It is safe because the LINQ contract is checked rather than
				// assumed: every handler in procUnitLINQ.cpp gates on `n` before
				// touching args[i] (`if (n < 1 || args[0] == nullptr)`), unlike the
				// member-method implementations above, which index by their own
				// declared arity and are why THAT frame is sized by GetNParams.
				// Two different contracts, and each frame follows its own.
				ibRunContextSmall cRunContext(argCount, ibRunLifetime::PerCall);
				cRunContext.m_lParamCount = argCount;

				//load parameters — same SET/SETCONST tape as OPER_CALL_METHOD, and the same guard: an argument left out
				// (`Catalogs.X.Select(, Owner)` — a value's own method reached by a LINQ name) is DEF_VAR_SKIP, no slot
				// at all, and stays the empty one. Read as a slot it walked off the frame (SIGSEGV, #698).
				for (long i = 0; i < cRunContext.m_lParamCount; i++) {
					lCodeLine++;
					if (curCode.m_numOper == OPER_SETCONST) {
						LOAD_ARG_CONST(cRunContext.m_pLocVars[i]);
					}
					else if (index1 >= 0) {
						if (cvariable1.m_bReadOnly && !cvariable1.IsReference()) {
							CopyValue(cRunContext.m_pLocVars[i], cvariable1);
						}
						else {
							cRunContext.m_pRefLocVars[i] = &variable1;
						}
					}
				}

				// Virtual dispatch — subclasses can specialise behavior
				// (e.g. ibValueArray short-circuiting Count / ElementAt /
				// Contains to direct vector access). Default base impl
				// walks TYPE_REFFER chain and delegates to the file-scope
				// ibValueLinqDispatchImpl state-class machinery.
				ibLinqCall(*pVariable2,
					static_cast<ibValue::ibLinqMethod>(enumId),
					*pRetValue,
					cRunContext.m_pRefLocVars,
					cRunContext.m_lParamCount);
				break;
			}
			case OPER_CALL:
			{ //call a regular function. Its frame is the call and ends with it — a lambda made in the
				// body takes the variables it references as cells (ibRunContext::Enter), never the frame.
				const long lModuleNumber = array2;
				ibRunContext cRunContext(index3, ibRunLifetime::PerCall);
				cRunContext.m_lStart = index2;
				cRunContext.m_lParamCount = array3;
				// ⭐ THE OUTSIDE OF A NAMED FUNCTION IS ITS MODULE, not its caller — the capture walk
				// (OPER_LFUNC) counts the rungs the compiler counted, and the compiler counts the text.
				cRunContext.m_parentRunContext = &m_ppArrayCode[lModuleNumber]->m_cCurContext;
				// …and it reads ITS MODULE's frames, whichever list the caller reads — a lambda's among them (#821).
				cRunContext.m_ppArrayContext = m_ppArrayCode[lModuleNumber]->m_ppArrayContext;
				// Function bodies exit via OPER_RET / OPER_ENDFUNC /
				// OPER_ENDLFUNC (all fall through to lCodeLine = lFinish;
				// break), so callers don't need to range-bound the
				// invocation — the terminator opcodes handle exit.
				// (The callee's bytecode used to be pulled out here to read argument
				// constants from. It is not the right pool for a caller-written
				// literal, and the loop below names its pool per opcode instead.)
				//
				// m_currentFunction is no longer set here — the OPER_FUNC
				// opcode at function entry sets it as part of tape
				// execution flow (opcode-driven runtime state).
				ibValue* pRetValue = &variable1;
				//load parameters
				for (long i = 0; i < cRunContext.m_lParamCount; i++) {
					lCodeLine++;
					if (curCode.m_numOper == OPER_SETCONST) {
						LOAD_ARG_CONST(cRunContext.m_pLocVars[i]);
					}
					else {
						// Read-resolve via cvariable1 — read-only check safely
						// passes a DEF_VAR_CONST slot. variable1 (write-resolve)
						// would throw on const slots before reaching the
						// m_bReadOnly check, breaking const literal args like
						// `someFunc(3, 5)`. Mirrors OPER_CALL_METHOD and OPER_CALL_LAMBDA.
						if (index2 == 1) {
							// `Val` — a real copy, or a raise if the type has none.
							CopyValue(cRunContext.m_pLocVars[i], cvariable1.CloneValue());
						}
						else if (cvariable1.m_bReadOnly) {
							// A constant is independent already — nothing to clone.
							CopyValue(cRunContext.m_pLocVars[i], cvariable1);
						}
						else {
							cRunContext.m_pRefLocVars[i] = &variable1;
						}
					}
				}
				m_ppArrayCode[lModuleNumber]->Execute(&cRunContext, pRetValue, false);
				break;
			}
			case OPER_SET_ARRAY:
			case OPER_SET_ARRAY + TYPE_DELTA1:
			case OPER_SET_ARRAY + TYPE_DELTA2:
			case OPER_SET_ARRAY + TYPE_DELTA3:
			case OPER_SET_ARRAY + TYPE_DELTA4:
			{//setting the array value
				ibValue* pVariable1 = &variable1;
				// The object asked once — see OPER_GET_A. A read-only (const) reference is left to the slot, which
				// refuses the write (ibValue::SetAt hands only a plain reference on), as OPER_SET_A leaves it.
				ibValue* const receiver = pVariable1->IsConstReference() ? pVariable1 : pVariable1->GetRef();
				if (!SetArrayValue(*receiver, cvariable2, GetValue(cvariable3)))
					Raise(ibScriptError_ArraySet, cvariable3);
				if (array1 == DEF_VAR_TEMP_MOVE)
					pVariable1->Reset();   // the link before is let go — see OPER_GET_A
			} break;
			case OPER_GET_ARRAY:
			case OPER_GET_ARRAY + TYPE_DELTA1:
			case OPER_GET_ARRAY + TYPE_DELTA2:
			case OPER_GET_ARRAY + TYPE_DELTA3:
			case OPER_GET_ARRAY + TYPE_DELTA4:
			{//getting the array value
				ibValue* pVariable2 = &variable2;
				// The object asked once — see OPER_GET_A: the slot's GetAt was a virtual call that walked to it
				// and asked it a second one.
				if (!GetArrayValue(variable1, *pVariable2->GetRef(), cvariable3))
					Raise(ibScriptError_ArrayGet, cvariable3);
				if (array2 == DEF_VAR_TEMP_MOVE)
					pVariable2->Reset();   // the link before is let go — see OPER_GET_A
			} break;
			case OPER_GOTO: case OPER_ENDTRY:
			{
				const long tryCodeLine = index1;
				const long trySize = tryList.size() - 1;
				// A forward call jumps to the real call at the end of the module and
				// jumps back. The outbound jump is marked (param2 != 0) so it does not
				// drop the try it is standing in: the call still runs inside the handler.
				// ENDTRY and a goto the program wrote still leave the handler.
				if (trySize >= 0 && !(curCode.m_numOper == OPER_GOTO && index2 != 0)) {
					if (tryCodeLine >= tryList[trySize].m_lEndLine ||
						tryCodeLine <= tryList[trySize].m_lStartLine) {
						tryList.resize(trySize);//exit from try..catch scope
					}
				}
				lCodeLine = tryCodeLine - 1;//since we'll add 1 later
			} break;
			case OPER_TRY:
				tryList.emplace_back(lCodeLine, index1);
				break; //transition on error
			case OPER_RAISE:
			{
				// The innermost handler this line stands in: the failure it caught goes on, from where it happened.
				const ibCaughtError* caught = nullptr;
				if (caughtList)
					for (const ibCaughtError& held : *caughtList)
						if (held.m_from <= lCodeLine && lCodeLine < held.m_to && (caught == nullptr || held.m_from > caught->m_from))
							caught = &held;
				if (caught == nullptr)   // outside of any handler: what the thread failed with last
					ibBackendRuntimeException::Error(ibBackendException::GetLastError());
				state->m_errorPlace = caught->m_place;
				std::rethrow_exception(caught->m_error);
			}
			// 🛑 THE OPERAND IS A SLOT, NOT A CONST-POOL INDEX. `Raise(<expr>)` compiles its argument
			// with GetExpression — which yields the SLOT the computed value landed in — and this read
			// `m_listConst[index1]`, i.e. it took that slot NUMBER as a position in the constant pool.
			// So the message was whatever constant happened to sit at that ordinal, and in a procedure
			// with more slots than constants it walked off the end: `vector subscript out of range`
			// inside the standard library, from a line of script that only wanted to raise an error
			// (measured 2026-09-08, stack straight through ibProcUnit::Execute).
			//
			// Read like every other operand in this switch — through ResolveRead, which knows the
			// difference between a frame slot and a constant because the operand says which it is.
			case OPER_RAISE_T: ibBackendRuntimeException::Error(ibT("%s"), cvariable1.GetString()); break;   // the script's text is DATA, not a format
			case OPER_RET:
				if (index1 != DEF_VAR_NORET) {
					if (pvarRetValue == nullptr)
						RuntimeError("Cannot set return value in procedure!");
					CopyValue(*pvarRetValue, cvariable1);
				}
			case OPER_ENDFUNC:
			case OPER_ENDLFUNC:
			case OPER_END:
				// `Cached` — the other half of the pair opened at OPER_FUNC.
				// Reached only by a body that RETURNED: a raise unwinds past
				// here, so a failed call is never answered from the store.
				if (pContext->m_cachedEntry != ibNOT_FOUND && pvarRetValue != nullptr) {
					// The store is MADE HERE, at the first result worth keeping —
					// which is the only moment this unit is known to need one.
					if (!m_cachedResults)
						m_cachedResults.reset(new std::unordered_map<long, ibCachedByArguments>());

					// emplace, not insert_or_assign — a recursive call may have
					// kept this very tuple already, and the first result stands.
					(*m_cachedResults)[pContext->m_cachedEntry].emplace(
						std::move(pContext->m_cachedKey), *pvarRetValue);
					pContext->m_cachedEntry = ibNOT_FOUND;
				}
				lCodeLine = lFinish;
				break; //exit
			case OPER_FUNC: if (bDelta) {
				// Module-init walk skips through the named-function body
				// to its OPER_ENDFUNC. Anonymous lambdas use a distinct
				// opcode pair (OPER_LFUNC / OPER_ENDLFUNC) so an inline
				// lambda nested inside a named function body does NOT
				// terminate this skip prematurely — the matcher here
				// is opcode-specific.
				while (lCodeLine < lFinish) {
					if (curCode.m_numOper != OPER_ENDFUNC) {
						lCodeLine++;
					}
					else break;
				}
			}
			else {
				// Function entry — opcode-driven runtime state update.
				// Replaces the legacy FindFunctionByEntry call sites at
				// OPER_CALL / CallAsProc / CallAsFunc — m_currentFunction
				// is now established as the tape itself executes, which
				// is the natural "ibRunContext updated as commands run"
				// model that the AOT-friendly self-describing tape design
				// requires (see project_bytecode_tape_design memory).
				//
				// BY THE INDEX THE COMPILER STAMPED (m_param4 — EmitFunctionBody), not by walking the
				// module's functions for this entry line: that walk ran on every call, 176 bytes a step,
				// and a function declared after a hundred others paid +31 ns for it (RuntimeBench.CallCost,
				// 2026-09-28). Taken only when it names THIS entry; a tape without it — written before the
				// stamp, or a list rearranged since — walks as before, and can never land on another function.
				//
				// The frame enters it here, defaults filled, before the cached key is built from the arguments.
				{
					const std::vector<ibByteCode::ibByteFunction>& functions = cByteCode.m_listFunc;
					const long entryIndex = (long)index4;
					pContext->Enter(
						entryIndex >= 0 && entryIndex < (long)functions.size() && (long)functions[entryIndex] == lCodeLine
							? &functions[entryIndex]
							: cByteCode.FindFunctionByEntry(lCodeLine),
						cByteCode);
				}

				// `Cached` — DECIDED HERE, and here only.
				//
				// ⭐ THIS IS WHERE EVERY ROAD INTO A BODY ARRIVES. A direct call
				// (OPER_CALL), a call through a module value — which is what
				// `SharedModule.Function(...)` is, arriving by name through
				// CallAsFunc — a manager's method, a handler fired from C++:
				// they build a frame by different means and all of them execute
				// the tape from the function's entry, which is this opcode. So
				// the modifier is applied once, for roads nobody has to
				// enumerate, instead of being taught to each caller in turn.
				//
				// It also costs nothing to ask: the lookup above already ran,
				// for its own reasons, on every call.
				if (pContext->m_currentFunction != nullptr
					&& pContext->m_currentFunction->m_valueCached
					&& pvarRetValue != nullptr) {

					// The key is the argument tuple, through the one key policy
					// in value.h. Built into the reused probe, so a hit costs a
					// hash and a compare and no allocation.
					std::vector<ibValue>& probe = state->m_cacheProbe;
					probe.clear();
					probe.reserve((size_t)pContext->m_lParamCount);
					for (long i = 0; i < pContext->m_lParamCount; i++)
						probe.emplace_back(*pContext->m_pRefLocVars[i]);

					// READ WITHOUT CREATING: a unit that has never kept anything
					// has no store at all, and asking must not give it one.
					if (m_cachedResults) {
						const auto forFunction = m_cachedResults->find(lCodeLine);
						if (forFunction != m_cachedResults->end()) {
							const auto itKept = forFunction->second.find(probe);
							if (itKept != forFunction->second.end()) {
								CopyValue(*pvarRetValue, itKept->second);
								lCodeLine = lFinish;   // the body does not run AT ALL
								break;
							}
						}
					}

					// A miss: remember what to keep it under, on the FRAME, and
					// let the body run. OPER_RET closes the pair.
					pContext->m_cachedEntry = lCodeLine;
					pContext->m_cachedKey = probe;
				}

				// THE DECLARATORS ARE STEPPED OVER, NOT RUN. Every parameter and local is an
				// OPER_FUNC_PARAM / OPER_FUNC_LOCAL right after this opcode — the debugger and the
				// AOT writer read them off the tape — and their case below is an empty `break`. Run,
				// each one cost a full turn of the loop (the line store, the cancel tick, the debugger
				// check, the dispatch): ~6 ns per parameter and per local, on every call
				// (RuntimeBench.CallCost, 2026-09-28). The debugger loses nothing: it never stops on a
				// declarator (IsSteppableOpcode, debugServer.cpp).
				while (lCodeLine + 1 < lFinish
					&& (codeBase[lCodeLine + 1].m_numOper == OPER_FUNC_PARAM
						|| codeBase[lCodeLine + 1].m_numOper == OPER_FUNC_LOCAL))
					lCodeLine++;
			}
			break;
			case OPER_LFUNC: {
				// Operand layout (stamped at compile time):
				//   m_param1                = dest slot for the resulting
				//                             ibValueFunction value
				//   m_param2.m_numIndex     = end IP (matching OPER_ENDLFUNC)
				//   m_param3.m_numIndex     = INDEX into m_listFunc — the lambda's
				//                             own ibByteFunction entry (frame size,
				//                             params and the pushdown AST live there).
				//                             This line read "varCount (frame size)"
				//                             until 2026-08-09; the code below has
				//                             always used it as an index, and the
				//                             stale wording cost a wrong emission.
				//   m_param3.m_numArray     = paramCount
				//   m_param4.m_numIndex     = bCodeRet (1 = function, 0 = procedure)
				// Start IP is the current opcode itself (lCodeLine).
				//
				// Materialisation runs in BOTH bDelta paths — unlike
				// OPER_FUNC (named function declaration; module-init
				// only registers, doesn't execute), OPER_LFUNC is a
				// value-producing expression. Module-level
				// `var f = Function() ... EndFunction` runs the LFUNC
				// at module-init (bDelta=true) so the dest slot
				// holds a real ibValueFunction by the time the
				// follow-on OPER_LET copies it into `f`.
				const long endIp     = (long)index2;
				const long funcIdx   = (long)index3;
				// Range sanity — guards against a corrupted OPER_LFUNC
				// (compile-time bug or AOT cache mismatch).
				if (lCodeLine < 0 || endIp <= lCodeLine ||
				    endIp >= (long)cByteCode.m_listCode.size() ||
				    funcIdx < 0 || funcIdx >= (long)cByteCode.m_listFunc.size())
				{
					RuntimeError("Cannot create function value (invalid lambda operands)");
				}
				// Held from its first line; it looks at THIS unit weakly and runs on it (ibValueFunction::Execute), and
				// holds the code it is written in (the unit's share of it).
				const ibValuePtr<ibValueFunction> newFn(new ibValueFunction(m_pByteCode, funcIdx, weak_from_this()));
				const std::vector<ibParamRunUnit>& captured = cByteCode.m_listFunc[funcIdx].m_listCaptured;
				// ⭐⭐ THE LAMBDA TAKES THE VARIABLES IT REFERENCES, NOT THE FRAMES (2026-11-03). Walk the LEXICAL
				// chain via m_parentRunContext — a named function's outside is its module, a lambda's the frame it
				// was written in, every road that builds a frame says so — and take from each frame on it the
				// entries of m_listCaptured at its depth: the nearest is depth 1, the next depth 2, the depths the
				// compiler emitted (GetVariable, numParent - numContext). Each is a cell, shared with the frame
				// and with every other lambda that took it (ibRunCaptureContext).
				ibRunCaptureContext* outermost = nullptr;
				for (ibRunContext* p = pContext; p != nullptr; p = p->m_parentRunContext) {

					// ⭐⭐ THE MODULE BODY'S FRAME IS NOT A RUNG: it lives as long as the module, and the lambda
					// reaches it by its own road — see ibValueFunction::m_moduleFrame for the measurement. Asked
					// by its KIND, which a function's frame, a lambda's, an eval block's and what a lambda took
					// are not. The FIRST one found wins: walking further would reach a parent module, whose
					// variables this lambda reaches by name through the bytecode chain, not by frame depth.
					//
					// ⭐ …BUT AN EXPRESSION'S FRAME IS A RUNG, though it is retained as a module's is (a watch keeps it): the compiler
					// counts it, a step before the frame the expression stands in. Passed over, a function made in one read every
					// name one frame short, and a report whose parameter is worked out by an expression could not be composed by
					// any code of a module — "Outer frame not bound at depth 4" (2026-12-31).
					if (p->GetLifetime() == ibRunLifetime::Retained && !p->IsExpressionOnly()) {
						if (newFn->m_moduleFrame == nullptr)
							newFn->m_moduleFrame = p;
						continue;
					}

					// ⭐ A RUNG STAYS EVEN WHEN NOTHING IS TAKEN FROM IT: the compiler counts every function the
					// text nests the lambda in, and a rung left out read everything further out one frame short
					// (a module variable as the root's `Data`, 2026-10-28). Linked to the next rung, not to the
					// frame it was taken from: a lambda made while this one runs walks these links, and the frame
					// may be gone by then.
					ibRunCaptureContext* const rung = new ibRunCaptureContext(*p, captured, (long long)newFn->m_capturedFrames.size() + 1);
					if (outermost != nullptr)
						outermost->m_parentRunContext = rung;
					newFn->m_capturedFrames.emplace_back(rung);
					outermost = rung;
				}
				if (outermost != nullptr)
					outermost->m_parentRunContext = newFn->m_moduleFrame;
				CopyValue(variable1, newFn);
				// Skip past the body — body opcodes are inert at
				// module-init walk and reached only via OPER_CALL_LAMBDA
				// during normal execution.
				lCodeLine = endIp;
				break;
			}
			case OPER_CALL_LAMBDA: {
				
				// m_param4 = source ibValue holding the callable (must
				//            wrap an ibValueFunction via TYPE_REFFER + m_pRef)
				// m_param1 = return value dest
				// Frame size + paramCount + body range — on the captured
				// ibLambdaInfo. Lambda body lives inline in info->parentBc;
				// it runs on the unit it was written in, with the frames it
				// took laid on its call frame (ibValueFunction::Execute).
				// Caller-supplied arg count — stamped at compile by EmitCallVal
				// in m_param2.m_numIndex (= listParam.size() at the call site).
				// Read before the param-bind loop shifts curCode off CALL_VAL.
				const long callerArgCount = (long)index2;
				ibValueFunction* fn = AsFunction(cvariable4);
				if (fn != nullptr && fn->HasModuleEnded())
					RuntimeError("Cannot call: the module this function was written in has ended");
				const ibByteCode::ibByteFunction* bfn = fn ? fn->GetFunction() : nullptr;
				if (bfn == nullptr)
					RuntimeError("Cannot call: value is not a callable function");

				const ibByteCodeConstPtr& pLocalByteCode = fn->GetParentBc();
				const long lambdaParamCount = (long)bfn->m_listParam.size();
				const long lambdaVarCount   = bfn->m_lVarCount;
				const long lambdaEntryIp    = bfn->m_lCodeLine;

				// Arg-count validation — too many is a hard error;
				// too few is OK iff missing tail has defaults (checked
				// in phase 2 below).
				if (callerArgCount > lambdaParamCount)
					RuntimeError("Too many arguments to function value: passed %ld, expected at most %ld",
						callerArgCount, lambdaParamCount);

				// The lambda's frame is the call, as a named function's is: a lambda made in its body takes the
				// variables it references as cells (ibRunContext::Enter), never the frame.
				ibRunContext  stackCtx(lambdaVarCount, ibRunLifetime::PerCall);
				ibRunContext* const pNewCtx = &stackCtx;
				pNewCtx->m_lStart          = lambdaEntryIp + 1;  // first body opcode
				pNewCtx->m_lParamCount     = lambdaParamCount;
				// For OPER_LFUNC chain-walks inside this lambda body to
				// reach the lambda's LEXICAL outer scope (not its dynamic
				// caller), wire m_parentRunContext to the first rung of what
				// the lambda took — the frame it was written in; each rung
				// links to the next outwards, the closure's defining scope.
				// No rung at all (a top-level lambda) falls back to the
				// dynamic caller so debugger / stack-walk still sees
				// something sensible.
				ibRunContext* const lexicalOuter = fn->GetCaptured();
				pNewCtx->m_parentRunContext = lexicalOuter != nullptr
					? lexicalOuter
					: (fn->m_moduleFrame != nullptr ? fn->m_moduleFrame : pContext);
				ibValue* pRetValue = &variable1;

				// Phase 1 — consume caller-supplied OPER_SET / OPER_SETCONST.
				// Strict opcode validation: a non-SET opcode here means
				// the compiler stamped a wrong arg count on CALL_VAL,
				// or the bytecode tape was corrupted — both are invariant
				// violations, not user errors.
				for (long i = 0; i < callerArgCount; i++) {
					lCodeLine++;
					if (index1 < 0) {
						// A hole the call was written with — Enter fills it.
						pNewCtx->m_pRefLocVars[i] = nullptr;
					}
					else if (curCode.m_numOper == OPER_SETCONST) {
						// Phase 1 is CALLER-supplied arguments, so the caller's pool —
						// this used the LAMBDA's parent bytecode, which is right only for
						// the DEFAULTS filled in phase 2 below. It was also the one branch
						// of the six without the sentinel guard; the macro carries both.
						LOAD_ARG_CONST(pNewCtx->m_pLocVars[i]);
					}
					else if (curCode.m_numOper == OPER_SET) {
						if (index2 == 1) {
							CopyValue(pNewCtx->m_pLocVars[i], cvariable1.CloneValue());
						}
						else if (cvariable1.m_bReadOnly) {
							CopyValue(pNewCtx->m_pLocVars[i], cvariable1);
						}
						else {
							pNewCtx->m_pRefLocVars[i] = &variable1;
						}
					}
					else {
						RuntimeError("Lambda call: malformed argument tape (expected OPER_SET/SETCONST at param %ld)", i);
					}
				}

				// Phase 2 — the tail the caller did not write is left out too, and
				// the frame enters the lambda the way a named body is entered: the
				// debugger and the call stack read the function from it, and the
				// defaults come from the lambda's own module.
				for (long i = callerArgCount; i < lambdaParamCount; i++)
					pNewCtx->m_pRefLocVars[i] = nullptr;
				pNewCtx->Enter(bfn, *pLocalByteCode);

				fn->Execute(pNewCtx, pRetValue, false);
				break;
			}
			// Tape declarators (self-describing bytecode, AOT-ready).
			// NOP at runtime — they exist to let an AOT loader / debugger
			// reconstruct ibByteFunction's m_listParam / m_listLocals and
			// block scopes by walking the tape, without parallel maps.
			// Compile-time still populates the parallel maps for the live
			// path; AOT phase makes them derived from these declarators.
			case OPER_FUNC_PARAM:
			case OPER_FUNC_LOCAL:
				break;
			case OPER_CTX_BEGIN:
				// Block enter — bump runtime scope depth. SendLocalVariables
				// filter (entry.m_scopeDepth <= m_currentScopeDepth) then
				// includes vars stamped at this depth or shallower.
				++pContext->m_currentScopeDepth;
				break;
			case OPER_CTX_END:
				// Block exit — drop depth. No slot Reset: block-locals
				// are stamped m_scopeDepth > new current, so they're
				// invisible to Locals via the filter; user code can't
				// reach them through compile-time scope rules either.
				// Loop re-entry's first OPER_LET overwrites the slot
				// anyway.
				if (pContext->m_currentScopeDepth > 0)
					--pContext->m_currentScopeDepth;
				break;
			case OPER_SET_TYPE:
			{
				// A DECLARED TYPE MEETING A VALUE — one question, two outcomes.
				//
				// The TYPE answers whether the value may pass (AllowValue on its
				// runtime factory). It may, and the value is left exactly as it is; it
				// may not, and that is a type mismatch — raised here rather than
				// converted around, because a declaration states what a value IS and
				// is not a request to change it.
				//
				// Nothing here knows which types say yes to what. A barrier admitting a
				// whole family (`AnyRef`, `CatalogRef`), a class admitting only itself,
				// a plugin's type admitting whatever it likes — all answer the same
				// question, so a family that grows later needs no edit in the
				// interpreter. This used to be a chain of special cases; it is one call.
				const ibClassId typeId = ClassIdOf(cByteCode.m_listConst[index2]);
				const ibCtorAbstractType* typeCtor = ibValue::GetAvailableCtor(typeId);
				const ibValue& arrived = cvariable1;   // an assignment's value may be a constant
				if (typeCtor == nullptr || !typeCtor->AllowValue(arrived.GetClassType())) {
					if (array3 == DEF_VAR_CONST)   // …and names what it is put into
						RuntimeError("'%s' holds '%s', and a value of type '%s' does not fit it",
							cvariable3.GetString(), ibValue::GetNameObjectFromId(typeId), arrived.GetClassName());
					RuntimeError("Type mismatch: a value of type '%s' does not fit the declared type '%s'",
						arrived.GetClassName(), ibValue::GetNameObjectFromId(typeId));
				}
				break;
			}
				//Operators for working with typed data
				//NUMBER
			// The figure is computed first and then stored: the destination may be one of the operands, and
			// making it a number (MakeNumberValue) resets a value that did not say so yet.
			case OPER_ADD + TYPE_DELTA1: { const ibNumber r = cvariable2.m_fData + cvariable3.m_fData; MakeNumberValue(variable1, r); break; }
			case OPER_SUB + TYPE_DELTA1: { const ibNumber r = cvariable2.m_fData - cvariable3.m_fData; MakeNumberValue(variable1, r); break; }
			case OPER_DIV + TYPE_DELTA1: { if (cvariable3.m_fData.IsZero()) { Raise(ibScriptError_DivideByZero); } const ibNumber r = cvariable2.m_fData / cvariable3.m_fData; MakeNumberValue(variable1, r); break; }
			case OPER_MOD + TYPE_DELTA1: { if (cvariable3.m_fData.IsZero()) { Raise(ibScriptError_DivideByZero); } const ibNumber r = cvariable2.m_fData.Round() % cvariable3.m_fData.Round(); MakeNumberValue(variable1, r); break; }
			case OPER_MULT + TYPE_DELTA1: { const ibNumber r = cvariable2.m_fData * cvariable3.m_fData; MakeNumberValue(variable1, r); break; }
			case OPER_LET + TYPE_DELTA1: { const ibNumber r = cvariable2.m_fData; MakeNumberValue(variable1, r); break; }
			case OPER_INVERT + TYPE_DELTA1: { const ibNumber r = -cvariable2.m_fData; MakeNumberValue(variable1, r); break; }
			// ⭐ A COMPARISON ANSWERS A VALUE, not a payload - the rule the boolean NOT below already
			// follows, and the same reason it gives: "a declared type is a GATE (it permits a write, it
			// does not convert), so nothing types the slot beforehand". These wrote the raw field and
			// left the tag alone - variable1.m_fData = (a == b), for a result the compiler calls Boolean
			// - which reads back only where the consumer reaches for that same field. An If does, so
			// `if (a = b)` was right; anything that TAKES the value does not, and `var same = (a = b);`
			// came out EMPTY for two typed Numbers (measured with a script, not read off this file).
			// SetTypeBoolean writes both halves. It is the door NOT, AND and OR use; the general
			// comparisons write the same two fields inline (CompareValueEQ and its family), so what
			// this changes is the tier, not the answer.
			case OPER_EQ + TYPE_DELTA1: SetTypeBoolean(variable1, (cvariable2.m_fData == cvariable3.m_fData)); break;
			case OPER_NE + TYPE_DELTA1: SetTypeBoolean(variable1, (cvariable2.m_fData != cvariable3.m_fData)); break;
			case OPER_GT + TYPE_DELTA1: SetTypeBoolean(variable1, (cvariable2.m_fData > cvariable3.m_fData)); break;
			case OPER_LS + TYPE_DELTA1: SetTypeBoolean(variable1, (cvariable2.m_fData < cvariable3.m_fData)); break;
			case OPER_GE + TYPE_DELTA1: SetTypeBoolean(variable1, (cvariable2.m_fData >= cvariable3.m_fData)); break;
			case OPER_LE + TYPE_DELTA1: SetTypeBoolean(variable1, (cvariable2.m_fData <= cvariable3.m_fData)); break;
			case OPER_IF + TYPE_DELTA1: if (cvariable1.m_fData.IsZero()) lCodeLine = index2 - 1; break;
				//STRING
			// ⭐⭐ NATIVE END TO END — the one string site where wxString leaves the path
			// entirely rather than being obtained a different way. `a + b` used to build two
			// wxStrings out of native buffers, join them into a third and convert the result
			// back: four crossings of the boundary type to join two strings that were already
			// native. `ibString` has its own `operator+` and `SetString(ibString&&)` STEALS
			// the buffer. Verified in the /FAsc listing: not one `__imp_wxString` left here.
			//
			// AND NO SCRATCH IS PASSED IN, because a string value is already holding its
			// text — `m_sData`. The destination is holding one too, so it
			// is opened and written through directly: no local built to be moved out of,
			// and no lvalue ibString that could slide into SetString(const wxString&) via
			// the implicit conversion. An operand with no text yet builds it straight into
			// the destination rather than into a scratch somebody had to carry.
			//
			// 🛑 THE OPERANDS ARE MACROS — every mention is another ResolveWrite/ResolveRead
			// call — so each is bound to a reference ONCE here. The address comparisons that
			// follow are free only because of that binding; written against the macros they
			// would be three extra resolves per instruction.
			case OPER_ADD + TYPE_DELTA2: {
				ibValue& dest = variable1;
				const ibValue& left = cvariable2;
				const ibValue& right = cvariable3;
				if (&dest == &left && &dest != &right &&
					dest.m_typeClass == ibValueTypes::TYPE_STRING) {
					AddStringValue(dest.m_sData, right);          // fused `s = s + expr`, in place
				}
				else {
					ibString result;                              // complete before dest — maybe an operand — is touched
					AddStringValue(result, left);
					AddStringValue(result, right);
					if (!dest.m_bReadOnly) MakeStringValue(dest, std::move(result));
					else dest.SetString(std::move(result));       // read-only: SetString redirects the write
				}
				break;
			}
			case OPER_LET + TYPE_DELTA2: {
				ibValue& dest = variable1;
				const ibValue& src = cvariable2;
				if (&dest == &src) break;                         // `a = a` — nothing to do
				ibString text;
				AddStringValue(text, src);                        // a string shares its text; anything else builds one
				if (!dest.m_bReadOnly) MakeStringValue(dest, std::move(text));
				else dest.SetString(std::move(text));             // read-only: SetString redirects the write
				break;
			}
			case OPER_IF + TYPE_DELTA2: if (cvariable1.IsEmpty()) lCodeLine = index2 - 1; break;
				//DATE
			// ⚠ A DATE IS 64 BITS, AND BOTH SIDES OF THESE TWO WERE NARROWED TO 32.
			//
			// `m_dData` is milliseconds since year 1 — about 6.4e13 for any modern date, so `(int)` kept
			// the low 32 bits INCLUDING the sign, and the divisor was worse: `GetInteger()` runs through
			// `ibNumber::ToInt()`, which CLAMPS at 2147483647. Every real date divided by exactly that,
			// whatever was written. The zero guard reads the raw 64-bit field, so a value of 1..999 passed
			// it while the clamped divisor came out 0 — an integer division by zero, past the check that
			// exists to prevent it.
			//
			// Both operands are the same field now, and the guard tests what is actually divided by.
			case OPER_EQ + TYPE_DELTA3: SetTypeBoolean(variable1, (cvariable2.m_dData == cvariable3.m_dData)); break;
			case OPER_NE + TYPE_DELTA3: SetTypeBoolean(variable1, (cvariable2.m_dData != cvariable3.m_dData)); break;
			case OPER_GT + TYPE_DELTA3: SetTypeBoolean(variable1, (cvariable2.m_dData > cvariable3.m_dData)); break;
			case OPER_LS + TYPE_DELTA3: SetTypeBoolean(variable1, (cvariable2.m_dData < cvariable3.m_dData)); break;
			case OPER_GE + TYPE_DELTA3: SetTypeBoolean(variable1, (cvariable2.m_dData >= cvariable3.m_dData)); break;
			case OPER_LE + TYPE_DELTA3: SetTypeBoolean(variable1, (cvariable2.m_dData <= cvariable3.m_dData)); break;
			case OPER_IF + TYPE_DELTA3: if (cvariable1.m_dData.IsEmpty()) lCodeLine = index2 - 1; break;
				//BOOLEAN
			case OPER_NOT + TYPE_DELTA4:
				// Boolean-tier NOT — the typed path a `Not (comparison)` lambda hits. Kleene
				// NOT(UNKNOWN)=UNKNOWN under the LINQ three-valued flag (the comparison left an
				// empty/UNKNOWN operand); else the usual two-valued boolean NOT.
				//
				// THE OPERATOR TYPES ITS OWN RESULT. Writing m_bData alone assumed the slot
				// had already been made BOOLEAN — which a declared type used to do as a side
				// effect of OPER_SET_TYPE. A declared type is a GATE (it permits a write, it
				// does not convert), so nothing types the slot beforehand any more: an
				// untyped slot took the value and stayed EMPTY, and the row read as no
				// result at all. Both branches here now say what they produced, exactly as
				// the untyped tier does through SetTypeBoolean.
				if (IS_THREE_VALUED_NULL(curCode) && IsNullOperand(cvariable2)) variable1.m_typeClass = ibValueTypes::TYPE_NULL;   // UNKNOWN == SQL NULL (IsNullOperand keys on TYPE_NULL)
				else SetTypeBoolean(variable1, !cvariable2.m_bData);
				break;
			case OPER_EQ + TYPE_DELTA4: SetTypeBoolean(variable1, (cvariable2.m_bData == cvariable3.m_bData)); break;
			case OPER_NE + TYPE_DELTA4: SetTypeBoolean(variable1, (cvariable2.m_bData != cvariable3.m_bData)); break;
			case OPER_GT + TYPE_DELTA4: SetTypeBoolean(variable1, (cvariable2.m_bData > cvariable3.m_bData)); break;
			case OPER_LS + TYPE_DELTA4: SetTypeBoolean(variable1, (cvariable2.m_bData < cvariable3.m_bData)); break;
			case OPER_GE + TYPE_DELTA4: SetTypeBoolean(variable1, (cvariable2.m_bData >= cvariable3.m_bData)); break;
			case OPER_LE + TYPE_DELTA4: SetTypeBoolean(variable1, (cvariable2.m_bData <= cvariable3.m_bData)); break;
			case OPER_IF + TYPE_DELTA4:
				// Same mark as the untyped test: a boolean-tier comparison can still be SQL NULL,
				// and that must not skip the right operand of `and`.
				if (curCode.m_param4.m_numIndex == LINQ_THREE_VALUED_NULL && IsNullOperand(cvariable1))
					break;
				if (!cvariable1.m_bData) lCodeLine = index2 - 1;
				break;
			}
			lCodeLine++;
		}
	}
	catch (const ibBackendInterruptException&) {

		// (Said once, by the outermost frame as the cancel leaves the run - see below - not here: this block
		// runs at every level the cancel walks through, and printed the same sentence at each.)

		// The next instruction asks the cancel again, not the 1024th: out of this loop, the code after it
		// must not run while the cancel still stands - it throws there and this block walks it out of the
		// next loop, level by level (measured 2026-09-11: asked 1024 opcodes later, the question was put
		// inside the NEXT pass of the outer loop, and the run went on pass after pass).
		opTick = kCancelPoll - 1;

		while (lCodeLine < lFinish) {
			if (curCode.m_numOper != OPER_GOTO
				&& curCode.m_numOper != OPER_NEXT
				&& curCode.m_numOper != OPER_NEXT_ITER) {
				lCodeLine++;
			}
			else {
				lCodeLine++;
				goto start_label;
				break;
			}
		}

		if (auto* puState = ibSession::GetPUState())
			puState->m_errorPlace.Reset(); //Error is handled in this module - erase the error location

	}
	// A FAILURE OF THE SCRIPT no Try here took: the module and the line go with it.
	catch (const ibBackendScriptException& err) {
		// The frame it happened in is the first to meet it unplaced: where goes with the failure, whether a Try takes it or not - a
		// handler may raise it again.
		const long errorLine = lCodeLine;
		const bool placed = err.IsErrorPlaced();
		if (!placed) {
			const ibByteUnit& unit = cByteCode.m_listCode[errorLine];
			err.SetErrorPlace(cByteCode.GetSource(unit).m_strModuleName, unit.m_numLine + 1);   // 1-based, as the report writes it
		}
		if (tryTakes(err))
			goto start_label;

		//there is no handler in this module - save the error location for the following modules
		//But we don't throw an error right away, because we don't know if there are any handlers further
		if (!placed)
			state->m_errorPlace.Set(m_pByteCode, errorLine);
		report(err);
		propagate = std::current_exception();
	}
	// Every other refusal — the engine's, the core's below, an access, a lock, a query: it has no line of its own, the
	// run's place is its place. The frame it happened in is the first to meet it, the place still empty.
	catch (const ibCoreException& err) {
		if (tryTakes(err))
			goto start_label;

		if (state->m_errorPlace.IsEmpty())
			state->m_errorPlace.Set(m_pByteCode, lCodeLine);
		report(err);
		propagate = std::current_exception();
	}
	if (propagate)
		std::rethrow_exception(propagate);

	// ⭐ THE CANCEL GOES UP, TO WHOEVER CALLED. This frame has run out - of the loops the block above walked it
	// out of, or of its code - and while the cancel stands it throws on: the frame that called this one hears
	// it at the call, its own block walks it out of ITS loops, and so on - and past the outermost frame to the
	// caller of the run (a form's command, a job, an assistant's code_run), which is the one to say what it
	// was. The cancel comes down as the last frame unwinds (ibProcStackGuard).
	//
	// ONE SENTENCE FOR ONE CANCEL: the outermost frame of the run says it as the cancel leaves it (this frame is
	// still on the stack here, so the outermost counts one) - the exception's own words.
	if (ibRunCancelled(&state->m_runState)) {
		if (state->GetCountRunContext() == 1)
			ibValueSystemFunction::Message(_("The program was stopped by the user!"), ibStatusMessage::ibStatusMessage_Error);
		ibBackendInterruptException::Error();
	}
}

//nRunModule parameters:
//false-do not run
//true-run
void ibProcUnit::Execute(const ibByteCodeConstPtr& byteCode, ibByteBinder& br, ibValue* pvarRetValue)
{
	const ibByteCode& cByteCode = *byteCode;
	const std::vector<ibValue*>& bindings = br.GetSlots();
	// `bDelta` here is the unified flag — historically the API split
	// it into bRunModule (run-or-skip) + bDelta (skip-function-bodies-
	// during-initial-pass), but the two always moved together. The
	// variable() macro expands to use bDelta directly, so keep the name.
	const bool bDelta = br.IsDelta();

	// Build the frame only when it isn't already built-and-clean for THIS
	// bytecode. AttachRuntime runs each module twice — Run(false) builds the
	// structure (no body, leaves it CLEAN), Run(true) executes it. The frame
	// (locals + parent tables) depends only on the bytecode, so Run(true) REUSES
	// the frame prepared by Run(false) instead of Reset + re-allocating (which
	// would leak the first frame's heap locals). Rebuild when: bytecode changed,
	// no frame yet, or the frame is DIRTY — m_bExecuted means a previous body run
	// left live state in the locals, so a fresh run needs a clean frame. (Pre-
	// flight below still refreshes live bindings on every pass, reused or not.)
	const bool bNeedsBuild = (m_pByteCode != byteCode || m_ppArrayCode == nullptr || m_bExecuted);
	if (bNeedsBuild) {
	Reset();

	if (!cByteCode.m_bCompile)
		ibBackendException::Error(_("Module: %s not compiled!"), cByteCode.m_strModuleName);

	auto* state = ibSession::GetPUState();
	ibASSERT(state != nullptr);
	// The count of nested calls begins with a run, not with a module brought up in the middle of one (an object made, a shared
	// module's first call): counted anew there, a runaway through a new object each time was never counted out.
	if (state != nullptr && state->GetCountRunContext() == 0) state->m_recCount = 0;

	m_pByteCode = byteCode;

	//check the conformity of modules (compiled and running)
	if (GetParent() && GetParent()->GetByteCode() != m_pByteCode->m_parent) {
		// 🛑⭐⭐ THE REPORT USED TO CRASH WHILE REPORTING. Both names were read straight off pointers
		// that this very branch exists because they DISAGREE — and the commonest disagreement is
		// that one of them is NULL: a parent unit that has never executed anything has no bytecode.
		// MEASURED 2026-09-06 from a crash dump: a background session's root ProcUnit carries no
		// bytecode (a background session does not run the main module), so this branch fired,
		// dereferenced `GetParent()->m_pByteCode` and took the whole application down — with no
		// error reported anywhere, because the reporting is what died.
		const ibString parentOfCode = cByteCode.m_parent != nullptr
			? cByteCode.m_parent->m_strModuleName : ibString(ibT("(none)"));
		const ibString parentOfUnit = GetParent()->m_pByteCode != nullptr
			? GetParent()->m_pByteCode->m_strModuleName : ibString(ibT("(nothing executed yet)"));
		m_pByteCode = nullptr;
		ibBackendException::Error(_("System error - compilation failed (#1)\nModule:%s\nParent1:%s\nParent2:%s"),
			cByteCode.m_strModuleName, parentOfCode, parentOfUnit
		);
	}
	else if (!GetParent() && m_pByteCode->m_parent) {
		m_pByteCode = nullptr;
		ibBackendException::Error(_("System error - compilation failed (#2)\nModule1:%s\nParent1:%s"),
			cByteCode.m_strModuleName,
			cByteCode.m_parent->m_strModuleName
		);
	}

	m_cCurContext.SetLocalCount(cByteCode.m_lVarCount);
	m_cCurContext.m_lStart = cByteCode.m_lStartModule;

	BuildScopeChain(&m_cCurContext);
	} // end frame allocation (bNeedsBuild) — structure reused on a repeat Execute

	// Pre-flight runs on EVERY Execute, including the reused-frame pass: it copies
	// the binder's LIVE values into the frame. So a Run(true) following a Run(false)
	// prepare pulls the CURRENT bindings (e.g. shared-module values initialised in
	// between the two passes), not the stale ones captured on the first pass.
	// Pre-flight: every required binding (m_listVar entry with
	// kind ∈ {External, Context}) must be wired and its class type
	// must match. Catches missed SetVar() calls (slot still null) and
	// type mismatches early — before the dispatch loop hits an
	// OPER_GET / OPER_GET_A on a stale slot. Bytecode is a const
	// template; only the binder supplies live values. Slot index in
	// the binder's m_slots vector matches the entry's m_slotIndex
	// (= runtime frame slot), so we copy 1:1 into m_pRefLocVars.
	for (const auto& v : cByteCode.m_listVar) {
		const size_t slot = static_cast<size_t>(v.m_slotIndex);
		ibValue* val = (slot < bindings.size()) ? bindings[slot] : nullptr;
		if (!v.IsBindRequired()) {
			// Bound LOCAL (e.g. a constant's Value backed by &m_constValue): the
			// binder seeded its slot — fill it, no required/type pre-flight. An
			// ordinary unbound local leaves a null binding and keeps its frame
			// default; ContextProp/Export carry no binder slot at all.
			if (val != nullptr)
				m_cCurContext.m_pRefLocVars[slot] = val;
			continue;
		}
		if (val == nullptr) {
			// EXPORT: present-or-not is fine — the slot stays Undefined and the
			// OPER_GET_EXTERN handler copies it out lazily.
			if (v.IsExternal()) continue;
			// CONTEXT (ThisObject / ThisForm): a required, typed self-handle —
			// it must be wired before the module runs.
			ibBackendException::Error(
				_("Required binding not provided: '%s' (slot %zu)"),
				v.m_strRealName, slot);
		}
		// Type check only for CONTEXT bindings (ThisObject / ThisForm) — a stable,
		// typed self-handle worth validating against the compile-time stamp (its
		// VALUE mutates, hence lazy access, but its TYPE is fixed). EXPORT bindings
		// (RegisterRecords / Filter / Controls / DataSource) are loose: present or
		// not, this type or that — no difference to the script, so the check is
		// pointless there.
		if (v.IsContext() && v.m_clsid != 0 && val->GetClassType() != v.m_clsid) {
			ibBackendException::Error(
				_("Binding type mismatch for '%s': expected clsid %u, got %u"),
				v.m_strRealName,
				(unsigned)v.m_clsid,
				(unsigned)val->GetClassType());
		}
		m_cCurContext.m_pRefLocVars[slot] = val;
	}

	//Initial initialization of module variables
	unsigned int lFinish = m_pByteCode->m_listCode.size();
	ibValue** pRefLocVars = m_cCurContext.m_pRefLocVars;

	// Only MODULE-level OPER_SET_TYPE is initialised here. Both a named FUNCTION body
	// (OPER_FUNC … OPER_ENDFUNC) and an anonymous lambda (OPER_LFUNC … OPER_ENDLFUNC) are
	// inlined into this same bc, and each carries its OWN OPER_SET_TYPE whose slots index
	// ITS frame, not this module frame. Those are applied when the function / lambda runs
	// (the dispatch loop's OPER_SET_TYPE case + OPER_FUNC skip mirror this exactly), so the
	// module-init walk must step OVER both bodies. Applying a function-local typed temp
	// against the smaller module frame reads pRefLocVars out of range -> AV — latent until a
	// clause (e.g. a LINQ `skip` block) grows the function's local count enough to push the
	// index past the module frame. Resolve from THIS opcode (`byte`), not the stale main-loop
	// `curCode` the variable1/array2 macros read.
	int lambdaDepth = 0;
	for (unsigned int lCodeLine = 0; lCodeLine < lFinish; lCodeLine++) {
		const ibByteUnit& byte = m_pByteCode->m_listCode[lCodeLine];
		if (byte.m_numOper == OPER_FUNC) {
			// Skip the whole named-function body — same walk the dispatch loop makes
			// on a module-init pass (OPER_FUNC case). Its SET_TYPEs belong to the
			// function's own frame, applied when it is called.
			while (lCodeLine < lFinish &&
			       m_pByteCode->m_listCode[lCodeLine].m_numOper != OPER_ENDFUNC)
				lCodeLine++;
			continue;
		}
		if (byte.m_numOper == OPER_LFUNC) { ++lambdaDepth; continue; }
		if (byte.m_numOper == OPER_ENDLFUNC) { if (lambdaDepth > 0) --lambdaDepth; continue; }
		// A DECLARATION'S gate, which has no name with it: an assignment's only checks the value that comes, a constant perhaps.
		if (lambdaDepth == 0 && byte.m_numOper == OPER_SET_TYPE && byte.m_param3.m_numArray != DEF_VAR_CONST) {
			ResolveWrite(byte.m_param1.m_numArray, byte.m_param1.m_numIndex, pRefLocVars, m_ppArrayContext, bDelta)
				.SetType(ibValue::GetVTById(ClassIdOf(m_pByteCode->m_listConst[byte.m_param2.m_numIndex])));
		}
	}

	// Constants are marked read-only at compile finalize — bc is a
	// const template at runtime, no per-Execute mutation here.

	if (bDelta) {
		// Module-body entry — m_currentFunction stays null (frame is
		// not inside a function). Runtime carries no compile-context
		// at all — eval / debugger pull all metadata from bytecode.
		// Mark the frame DIRTY: once the body has run, its locals hold
		// live state, so the next Execute on the same bytecode must
		// rebuild (bNeedsBuild) rather than reuse. A Run(false) prepare
		// pass never reaches here, so it leaves the flag clean and the
		// following Run(true) reuses the prepared frame.
		m_bExecuted = true;
		m_cCurContext.m_currentFunction = nullptr;
		Execute(&m_cCurContext, pvarRetValue, bDelta);
	}
}

//Search for a function in a module by name
//bExportOnly=0-search for any functions in the current module + exported ones in parent modules
//bExportOnly=1-search for exported functions in the current and parent modules
//bExportOnly=2-search for exported functions in the current module only
long ibProcUnit::FindMethod(const ibString& strMethodName, bool bError, int bExportOnly) const
{
	if (m_pByteCode == nullptr ||
		!m_pByteCode->m_bCompile) {
		ibBackendException::Error(_("Module not compiled!"));
	}

	long lCodeLine = bExportOnly ?
		m_pByteCode->FindExportMethod(strMethodName) :
		m_pByteCode->FindMethod(strMethodName);

	if (bError && lCodeLine < 0)
		ibBackendException::Error(_("Procedure or function \"%s\" not found!"), strMethodName);

	if (lCodeLine >= 0) {
		return lCodeLine;
	}
	if (GetParent() &&
		bExportOnly <= 1) {
		unsigned int nCodeSize = m_pByteCode->m_listCode.size();
		lCodeLine = GetParent()->FindMethod(strMethodName, false, 1);
		if (lCodeLine >= 0) {
			return nCodeSize + lCodeLine;
		}
	}
	return ibNOT_FOUND;
}

long ibProcUnit::FindFunction(const ibString& strMethodName, bool bError, int bExportOnly) const
{
	if (m_pByteCode == nullptr ||
		!m_pByteCode->m_bCompile) {
		ibBackendException::Error(_("Module not compiled!"));
	}

	long lCodeLine = bExportOnly ?
		m_pByteCode->FindExportFunction(strMethodName) :
		m_pByteCode->FindFunction(strMethodName);

	if (bError && lCodeLine < 0)
		ibBackendException::Error(_("Function \"%s\" not found!"), strMethodName);

	if (lCodeLine >= 0)
		return lCodeLine;

	if (GetParent() &&
		bExportOnly <= 1) {
		unsigned int nCodeSize = m_pByteCode->m_listCode.size();
		lCodeLine = GetParent()->FindFunction(strMethodName, false, 1);
		if (lCodeLine >= 0) {
			return nCodeSize + lCodeLine;
		}
	}
	return ibNOT_FOUND;
}

long ibProcUnit::FindProcedure(const ibString& strMethodName, bool bError, int bExportOnly) const
{
	if (m_pByteCode == nullptr ||
		!m_pByteCode->m_bCompile) {
		ibBackendException::Error(_("Module not compiled!"));
	}

	long lCodeLine = bExportOnly ?
		m_pByteCode->FindExportProcedure(strMethodName) :
		m_pByteCode->FindProcedure(strMethodName);

	if (bError && lCodeLine < 0)
		ibBackendException::Error(_("Procedure \"%s\" not found!"), strMethodName);

	if (lCodeLine >= 0) {
		return lCodeLine;
	}
	if (GetParent() &&
		bExportOnly <= 1) {
		unsigned int nCodeSize = m_pByteCode->m_listCode.size();
		lCodeLine = GetParent()->FindProcedure(strMethodName, false, 1);
		if (lCodeLine >= 0) {
			return nCodeSize + lCodeLine;
		}
	}
	return ibNOT_FOUND;
}

//Calling a procedure by name
//The call is made only in the current module
bool ibProcUnit::CallAsProc(const ibString& funcName, ibValue** ppParams, const long lSizeArray)
{
	if (m_pByteCode != nullptr) {
		const long lCodeLine = m_pByteCode->FindMethod(funcName);
		if (lCodeLine != ibNOT_FOUND) {
			CallAsProc(lCodeLine, ppParams, lSizeArray);
			return true;
		}
	}
	return false;
}

//Calling a function by name
//The call is made only in the current module
bool ibProcUnit::CallAsFunc(const ibString& funcName, ibValue& pvarRetValue, ibValue** ppParams, const long lSizeArray)
{
	if (m_pByteCode != nullptr) {
		const long lCodeLine = m_pByteCode->FindMethod(funcName);
		if (lCodeLine != ibNOT_FOUND) {
			CallAsFunc(lCodeLine, pvarRetValue, ppParams, lSizeArray);
			return true;
		}
	}
	return false;
}

//Calling a procedure by its address in the byte code array
//The call is made incl. and in the parent module
void ibProcUnit::CallAsProc(const long lCodeLine, ibValue** ppParams, const long lSizeArray)
{
	if (m_pByteCode == nullptr || !m_pByteCode->m_bCompile)
		ibBackendException::Error(_("Module not compiled!"));

	const long lCodeSize = m_pByteCode->m_listCode.size();
	if (lCodeLine >= lCodeSize) {
		if (!GetParent())
			ibBackendException::Error(_("Error calling module procedure!"));
		// Delegate to the parent module's PU and RETURN — without the
		// early return we fall through to `m_listCode[lCodeLine]` below
		// with an out-of-range index and crash on debug-bounds-check.
		GetParent()->CallAsProc(lCodeLine - lCodeSize, ppParams, lSizeArray);
		return;
	}

	// Leases its locals from the session's slot stack like any other call frame —
	// this one lives exactly as long as the Execute below it. No session (a sandbox
	// run with none bound) means no stack to lease from, and the frame falls back to
	// the heap on its own.
	const ibByteUnit* const codeBase = m_pByteCode->m_listCode.data();   // what `curCode` reads (index3 / array3)

	// ⭐⭐ THE FRAME THE SCRIPT'S OWN CALL BUILDS (OPER_CALL), and its module outside it. This road built a frame with
	// nothing outside, so a lambda made in a handler — `OnOpen` putting one on a control's event, a pipeline in a
	// posting — lost two rungs of the chain the compiler counted: a module variable read as some other slot, a global
	// function was not found at all (2026-10-28).
	ibRunContext cRunContext(index3, ibRunLifetime::PerCall);// number of local variables

	cRunContext.m_lParamCount = array3;//number of formal parameters
	cRunContext.m_lStart = lCodeLine;
	cRunContext.m_parentRunContext = &m_cCurContext;
	cRunContext.m_ppArrayContext = m_ppArrayContext;
	// m_currentFunction set by OPER_FUNC handler in Execute (tape-driven).

	//load parameters
	std::copy_n(ppParams, std::min(lSizeArray, cRunContext.m_lParamCount), cRunContext.m_pRefLocVars);   // (a call with no parameters hands null)
	// The tail the caller had nothing for — the entry opcode fills it (ibRunContext::Enter).
	for (long i = lSizeArray; i < cRunContext.m_lParamCount; i++)
		cRunContext.m_pRefLocVars[i] = nullptr;

	//execute arbitrary code
	Execute(&cRunContext, nullptr, false);
}

//Calling a function by its address in the byte code array
//The call is made incl. and in the parent module
void ibProcUnit::CallAsFunc(const long lCodeLine, ibValue& pvarRetValue, ibValue** ppParams, const long lSizeArray)
{
	if (m_pByteCode == nullptr || !m_pByteCode->m_bCompile)
		ibBackendException::Error(_("Module not compiled!"));

	const long lCodeSize = m_pByteCode->m_listCode.size();
	if (lCodeLine >= lCodeSize) {
		if (!GetParent())
			ibBackendException::Error(_("Error calling module function!"));
		// Same missing-return bug as CallAsProc — delegate to parent
		// and bail out before indexing m_listCode with an out-of-range
		// lCodeLine.
		GetParent()->CallAsFunc(lCodeLine - lCodeSize, pvarRetValue, ppParams, lSizeArray);
		return;
	}

	const ibByteUnit* const codeBase = m_pByteCode->m_listCode.data();   // what `curCode` reads (index3 / array3)

	// The frame the script's own call builds — see CallAsProc.
	ibRunContext cRunContext(index3, ibRunLifetime::PerCall);// number of local variables

	cRunContext.m_lParamCount = array3;//number of formal parameters
	cRunContext.m_lStart = lCodeLine;
	cRunContext.m_parentRunContext = &m_cCurContext;
	cRunContext.m_ppArrayContext = m_ppArrayContext;
	// m_currentFunction set by OPER_FUNC handler in Execute (tape-driven).

	//load parameters
	std::copy_n(ppParams, std::min(lSizeArray, cRunContext.m_lParamCount), cRunContext.m_pRefLocVars);   // (a call with no parameters hands null)
	// The tail the caller had nothing for — the entry opcode fills it (ibRunContext::Enter).
	for (long i = lSizeArray; i < cRunContext.m_lParamCount; i++)
		cRunContext.m_pRefLocVars[i] = nullptr;

	// `Cached` needs nothing here: the modifier is applied at the function's
	// ENTRY OPCODE, which this call reaches like every other road into a body.
	//execute arbitrary code
	Execute(&cRunContext, &pvarRetValue, false);
}

long ibProcUnit::FindProp(const ibString& strPropName) const
{
	// Module-level exports are user-declared frame vars with kind=Export.
	// Skip Local (private), External / Context (ambient bindings — not
	// props of the owning module's value) and ContextProp (their
	// m_slotIndex is a prop-idx, not a frame slot).
	auto iterator = std::find_if(m_pByteCode->m_listVar.begin(), m_pByteCode->m_listVar.end(),
		[&strPropName](const auto& v) {
			if (!v.IsExport()) return false;
			return strPropName.IsSameAs(v.m_strRealName, false);   // wx names against the engine's own, buffer to buffer
		});
	if (iterator != m_pByteCode->m_listVar.end())
		return (long)*iterator;
	return ibNOT_FOUND;
}

bool ibProcUnit::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	*m_cCurContext.m_pRefLocVars[lPropNum] = varPropVal;
	return true;
}

bool ibProcUnit::SetPropVal(const ibString& strPropName, const ibValue& varPropVal)
{
	long lPropNum = FindProp(strPropName);
	if (lPropNum != ibNOT_FOUND) {
		*m_cCurContext.m_pRefLocVars[lPropNum] = varPropVal;
	}
	else {
		const long lPropPos = m_cCurContext.GetLocalCount();
		m_cCurContext.SetLocalCount(lPropPos + 1);
		// (was: m_cLocVars[lPropPos] = ibValue(strPropName) — a no-op. The next line
		// overwrites the very same slot, and past the old inline capacity it wrote
		// into the buffer while m_pRefLocVars pointed at the heap.)
		*m_cCurContext.m_pRefLocVars[lPropPos] = varPropVal;
	}
	return true;
}

bool ibProcUnit::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	// Dereference: copy the VALUE of the local-var slot. Assigning the bare
	// ibValue* (operator=(ibValue*)) would make pvarPropVal a TYPE_REFFER to
	// &m_pLocVars[lPropNum] — an element of the by-value local array, refcount
	// 0. The caller's REFFER then DecrRefs it to 0 on destruction and runs
	// `delete this` on a non-heap array element → heap corruption. All runtime
	// access dereferences (locVariable macros); this must too.
	pvarPropVal = *m_cCurContext.m_pRefLocVars[lPropNum];
	return true;
}

bool ibProcUnit::GetPropVal(const ibString& strPropName, ibValue& pvarPropVal)
{
	const long lPropNum = FindProp(strPropName);
	if (lPropNum != ibNOT_FOUND) {
		pvarPropVal = *m_cCurContext.m_pRefLocVars[lPropNum]; // value copy, not a REFFER to the array slot (see lPropNum overload)
		return true;
	}
	return false;
}

// Specialized compile module for eval / watch expressions. Captures
// the host bc + the host function frame at construction so resolve-
// side code (compileContext.cpp's bc walk) can expose host's locals
// to the expression. Mirrors expression-only mode onto bc-side
// (m_cByteCode->m_bExpressionOnly) so runtime's OPER_GET_A scoped-prop
// check fires for chain access through eval
// (`Catalogs.X.CreateItem().ThisObject`).
//
// Lives in procUnit.cpp (the runtime module) because it's the only
// place that constructs eval modules. Base ibCompileCode exposes
// the virtual IsExpressionOnly, false by default; only ibCompileEval
// overrides — keeps the header clean.
class ibCompileEval : public ibCompileCode {
public:
	// `parent` — the bytecode of the frame the expression is evaluated in; `host` — the frame of the module code it runs
	// inside; `nested` — how many expressions' frames stand between the two (an expression evaluated inside an
	// expression), as Evaluate counts them.
	ibCompileEval(const ibByteCodeConstPtr& parent, const ibRunContext* host, const int nested)
		: ibCompileCode()
	{
		m_cByteCode->m_bExpressionOnly = true;
		m_cByteCode->m_parent = parent;
		m_rootContext->m_numFindLocalInParent = nested + 2;

		// ⭐ THE EXPRESSION RUNS INSIDE ITS HOST, as a line of it (2026-12-15): the frames it runs over are its parent
		// contexts, made from what the bytecode keeps of them, one a frame as CompileExpression lays them out — the
		// expressions' own (1 … nested, no names), the host's current frame (nested + 1: the procedure it stopped in,
		// or the module's body) and the host's module (nested + 2). A name is found there by the walk that finds it
		// for a line of the host — its variables that are not public, a form's attribute or a constant's Value bound
		// into it included; the root's budget lets every one of them be seen whole, and the bytecode walk starts above
		// the host. The host's frames were entered before the expression: what a lambda of the expression takes there
		// becomes a cell when taken (ibRunContext::Capture), and nothing is marked on them — their function is a
		// holder no frame reads.
		const ibByteCodeConstPtr hostBc = host != nullptr ? host->GetByteCode() : nullptr;
		if (hostBc == nullptr)
			return;
		static const std::vector<ibByteCode::ibByteCodeVarInfo> none;
		ibCompileContext* above = MakeHostContext(nullptr, hostBc->m_listVar);
		above = MakeHostContext(above, host->m_currentFunction != nullptr ? host->m_currentFunction->m_listLocals : hostBc->m_listVar);
		for (int i = 0; i < nested; i++)
			above = MakeHostContext(above, none);
		m_rootContext->m_parentContext = above;
	}

	bool IsExpressionOnly() const override { return true; }

private:
	ibCompileContext* MakeHostContext(ibCompileContext* parent, const std::vector<ibByteCode::ibByteCodeVarInfo>& listVar)
	{
		auto context = parent != nullptr ? std::make_unique<ibCompileContext>(parent) : std::make_unique<ibCompileContext>(this);
		context->m_compileModule = this;
		context->m_functionContext = &m_hostFrame;
		for (const ibByteCode::ibByteCodeVarInfo& info : listVar)
			context->m_listVariable.push_back(std::make_shared<ibCompileContext::ibVariable>(info.m_strRealName, info));
		m_hostContexts.push_back(std::move(context));
		return m_hostContexts.back().get();
	}

	ibCompileContext::ibFunction m_hostFrame{ ibString() };
	std::vector<std::unique_ptr<ibCompileContext>> m_hostContexts;
};

bool ibProcUnit::Evaluate(const ibString& strExpression, ibRunContext* pRunContext, ibValue& pvarRetValue,
	bool compileBlock, ibEvalMode evalMode)
{
	if (pRunContext == nullptr) {
		if (auto* st = ibSession::GetPUState())
			pRunContext = st->GetCurrentRunContext();
	}

	if (strExpression.IsEmpty() || pRunContext == nullptr)
		return false;


	// The kind the caller named — a watch reads and changes nothing, the sandbox writes and is
	// rolled back. Nothing is decided here; the scope simply is what it was told (backend_core.h).
	ibBackendException::ibEvalModeScope evalScope(evalMode);

	// Helper — the reason into the result slot, as it is, so the debugger panel can show *what* went wrong instead of
	// an empty row + silent `false` return. The watch row marks it an error in its type column (debugServer.cpp); a
	// caller that raises with it (Evaluate, Execute) says it as it was said — a `<error: …>` wrapped round it here went
	// into the script's ErrorDescription() as well.
	//
	// ⭐ THE FAILURE IS ANSWERED HERE, AND ONLY HERE: taken off the thread's error chain as it goes into the value,
	// so the value is the one place a caller reads it. The compile road always took it off (GetLastError below);
	// the run road left it on, and the debugger's watch read the chain — which the compile road had emptied, so a
	// watch that did not compile showed `<error>` and no reason (Max, 2026-11-19: `2 and 3` in a CES application).
	auto reportFailure = [&pvarRetValue](const ibString& msg) {
		ibBackendException::DrainLastErrors();
		pvarRetValue = ibValue(msg);
	};

	// A SANDBOX IS NOT AN EXPRESSION, so it is neither looked up here nor kept below: the text is a
	// script somebody typed for this one run, while the cache exists for a WATCH — the same handful
	// of expressions re-read at every step, where compiling once is the whole point. Keeping sandbox
	// bytecode bought nothing. It runs, and it is gone with runEvaluate at the end of this call. So is
	// code run as ordinary work (the language's Evaluate and Execute), for the same reason.
	//
	// ⚠ KEPT BY THE TEXT AS IT IS WRITTEN. The key was case-folded, and `Goods("a")` answered with what `Goods("A")` had
	// been compiled to.
	const bool reusable = evalMode == eval_watch;

	auto iterator = reusable
		? std::find_if(pRunContext->m_listEval.begin(), pRunContext->m_listEval.end(),
			[&strExpression](const auto& pair) { return pair.first == strExpression; })
		: pRunContext->m_listEval.end();

	std::shared_ptr<ibProcUnitEvaluate> runEvaluate = nullptr;
	if (iterator == pRunContext->m_listEval.end()) { //this text has not yet been compiled
		try {
			// The module code the expression runs inside: evaluated in an expression's frame, it is that expression's
			// host — one step further up the frame array CompileExpression lays out for each of them.
			int nested = 0;
			for (ibByteCodeConstPtr bc = pRunContext->GetByteCode(); bc != nullptr && bc->m_bExpressionOnly; bc = bc->m_parent)
				nested++;
			const ibRunContext* const host = nested == 0 ? pRunContext
				: (pRunContext->m_ppArrayContext != nullptr ? pRunContext->m_ppArrayContext[nested] : nullptr);
			auto compileExpression = std::make_unique<ibCompileEval>(pRunContext->GetByteCode(), host, nested);
			compileExpression->Load(strExpression);

			auto evalUnit = std::make_shared<ibProcUnitEvaluate>();
			// Transfer ownership BEFORE CompileExpression so the unique_ptr
			// cleans up on any throw / failure path. No back-pointer wiring
			// on bytecode side; eval finds its compileCode via GetCompileCode().
			ibCompileCode& cModuleRef = *compileExpression;
			evalUnit->TakeCompileCode(std::move(compileExpression));
			if (!evalUnit->CompileExpression(pRunContext, pvarRetValue, cModuleRef, compileBlock)) {
				// CompileExpression's own diagnostics path already wrote the
				// reason into pvarRetValue when it can; if it's still empty
				// (compile aborted without producing a value), fill in a
				// generic note so the watch row isn't blank.
				if (pvarRetValue.GetType() == ibValueTypes::TYPE_EMPTY) {
					const ibString said = ibBackendException::GetLastError();
					reportFailure(said.IsEmpty() ? ibString(_("compile failed")) : said);
				}
				return false;
			}

			runEvaluate = evalUnit;

			//everything is OK
			// push_back, not insert_or_assign: this branch is reached only when the
			// scan above found nothing, so there is no entry to assign over.
			if (reusable)
				pRunContext->m_listEval.emplace_back(strExpression, runEvaluate);
		}
		catch (const ibCoreException& e) {
			reportFailure(e.GetErrorDescription());
			return false;
		}
		catch (const std::exception& e) {
			reportFailure(ibString::FromUTF8(e.what()));
			return false;
		}
	}
	else {
		runEvaluate = iterator->second;
	}

	// Eval bytecode is a single expression — never has OPER_FUNC, so the
	// "skip module body" semantics of bDelta don't apply. Frame offset
	// is fixed by layout: own = pppArrayList[0]; host = pppArrayList[1]
	// (set by CompileExpression override to pRunContext->m_pRefLocVars);
	// host's parent module = pppArrayList[2] (set by outer Execute via
	// SetParent → GetParent loop). bDelta=false aligns the emitted
	// depth chain (own=0, parent=1, parent²=2, …) with this layout
	// directly — no +1 shift in pppArrayList[depth + (bDelta?1:0)].
	// ⭐⭐ AN EVAL BLOCK RUNS IN A FRAME OF ITS OWN — the call's, not the member — so a lambda made inside it
	// finds it as a rung of its chain and takes from it the variables it references.
	//
	// The member frame (`m_cCurContext`) is the module's kind (ibRunLifetime::Retained), and the capture walk
	// reads that kind as "the module": a lambda materialised in an eval block therefore took NOTHING from it,
	// and the depths the compiler had emitted no longer pointed where it meant: depth 1 was supposed to reach
	// the block's own frame and instead landed on the host's, one layer further out.
	//
	// 🛑 That is a WRONG VALUE, not an error: `wanted = "Bolt"; f = Function(x) { Return x = wanted; }`
	// compared against somebody else's slot — `f("Bolt")` answered False, `Where(f)` answered 0, and
	// on the pipeline road the slot held no ibValue at all and the process went down (dump 2026-09-04:
	// N = 0 captured frames, then CompareValueEQ on 0x0077002e). Everything worked in an ordinary
	// module frame, so it read as "LINQ is broken in the sandbox" for an hour.
	//
	// The block's variables a lambda references are cells from the start (ibByteCode::m_listCaptured), so they
	// outlive this call for as long as some lambda holds them — and the block's others go with it: an Excel
	// object beside a lambda that does not reference it is released here (2026-11-03). Watch expressions
	// (bCompileBlock == false) are a single expression with no place to declare anything, so they keep the
	// member frame and pay nothing.
	//
	// ⚠ `m_ppArrayContext[0]` still points at the member frame and that is correct: depth 0 is read
	// straight from `m_pRefLocVars` (procUnitLambda.h), so slot 0 of the list is unused in normal
	// execution — the note there says so, and this relies on it rather than restating it.
	const ibByteCodeConstPtr& evalBc = runEvaluate->GetByteCode();
	ibRunContext blockFrame(compileBlock
		? (evalBc != nullptr ? (int)evalBc->m_lVarCount : (int)runEvaluate->m_cCurContext.GetLocalCount())
		: ibNOT_FOUND, ibRunLifetime::PerCall);
	ibRunContext* pEvalFrame = &runEvaluate->m_cCurContext;
	if (compileBlock) {
		blockFrame.m_procUnit         = runEvaluate.get();
		blockFrame.m_parentRunContext = pRunContext;   // the host frame, for the capture walk
		blockFrame.m_ppArrayContext   = runEvaluate->m_ppArrayContext;   // the expression's list (CompileExpression)
		blockFrame.m_lStart           = runEvaluate->m_cCurContext.m_lStart;
		if (evalBc != nullptr)
			blockFrame.Capture(evalBc->m_listCaptured);
		pEvalFrame = &blockFrame;
	}

	try {
		runEvaluate->Execute(pEvalFrame, &pvarRetValue, /*bDelta=*/false);
	}
	catch (const ibCoreException& e) {
		// Carry the message into the watch result. Previous behaviour
		// (bare `return false`) made the panel show a blank row for
		// any runtime failure — user couldn't tell apart a deliberately-
		// undefined identifier from a deadlock during the eval.
		reportFailure(e.GetErrorDescription());
		return false;
	}
	catch (const std::exception& e) {
		reportFailure(ibString::FromUTF8(e.what()));
		return false;
	}

	return true;
}

bool ibProcUnit::CompileExpression(ibRunContext* pRunContext, ibValue& pvarRetValue, ibCompileCode& cModule, bool bCompileBlock)
{
	// Eval state (m_bExpressionOnly, m_cByteCode->m_parent, host fn,
	// m_numFindLocalInParent) is pre-set by ibCompileEval's ctor —
	// CompileExpression's caller passes a fully-prepared eval module.

	try {
		if (!cModule.Translate()) {
			return false;
		}
	}
	catch (...) {
		return false;
	}

	//process the bytecode array to return the expression result
	ibByteUnit code;
	code.m_numOper = OPER_RET;

	try {
		if (bCompileBlock)
			cModule.CompileBlock(cModule.GetContext());
		else
			code.m_param1 = cModule.GetExpression(cModule.GetContext());
	}
	catch (...)
	{
		return false;
	}

	if (!bCompileBlock) {
		cModule.m_cByteCode->m_listCode.push_back(code);
	}

	ibByteUnit code2;
	code2.m_numOper = OPER_END;

	cModule.m_cByteCode->m_listCode.push_back(code2);
	cModule.m_cByteCode->m_lVarCount = cModule.m_rootContext->m_listVariable.size();

	// Constants read-only — finalize sweep, mirrors ibCompileCode's normal
	// finalize (compileCode.cpp). Must run here (after the eval pool is fully
	// built), NOT at insertion: ibValue's move ctor drops m_bReadOnly
	// (value.cpp:73), so a vector realloc would wipe an insert-time flag.
	// Eval used to skip this entirely → a const arg read as writable and
	// ResolveWrite hit DEF_VAR_CONST ("Attempt to write to a constant value").
	for (auto& c : cModule.m_cByteCode->m_listConst)
		c.m_bReadOnly = true;

	//flag of compilation completion
	cModule.m_cByteCode->m_bCompile = true;

	//Project in memory
	SetParent(pRunContext->m_procUnit);

	try {
		Execute(cModule.m_cByteCode, pvarRetValue, false);
		// Frame-array setup — bytecode-driven walk. If host frame is
		// already expression-only (eval-inside-eval), count nested
		// expression-only ancestors; pick m_ppArrayContext from N levels
		// up the host's array. Else fall back to host's local frame.
		if (pRunContext->IsExpressionOnly()) {
			int nParentNumber = 1;
			for (ibByteCodeConstPtr bc = pRunContext->GetByteCode();
				 bc != nullptr && bc->m_bExpressionOnly;
				 bc = bc->m_parent) {
				nParentNumber++;
			}
			m_ppArrayContext[nParentNumber] = pRunContext->m_ppArrayContext[nParentNumber - 1];
		}
		else {
			// Layout (eval bDelta=false):
			//   [0] = eval own
			//   [1] = host's current frame (function-frame if inside
			//         a function — pRunContext->m_pRefLocVars; module-
			//         body frame if not; same memory either way)
			//   [2] = host's module-body frame (GetParent(0); == [1]
			//         iff host is not inside a function — that's a
			//         semantic coincidence, not a duplicate slot)
			//   [3+] = host's parent modules (GetParent(1+))
			m_ppArrayContext[1] = pRunContext;

			// [2..] = what the HOST FRAME reads from its [1..] — one layer down, the expression's own frame above
			// it. A running frame carries its list (ibRunContext::m_ppArrayContext): a function's or the module
			// body's is its unit's, a lambda body's is the lambda's, its taken frames before the module — so an
			// expression stopped inside a lambda reads what the lambda reads, with no case of its own. A frame
			// that is not running (the composition's, composeEvaluate.cpp) reads nothing yet: the unit's
			// frames Execute laid above are what its code would read.
			if (ibRunContext** const hostList = pRunContext->m_ppArrayContext) {
				const unsigned int evalSize = GetParentCount() + 2;
				for (unsigned int k = 2; k < evalSize && hostList[k - 1] != nullptr; ++k)
					m_ppArrayContext[k] = hostList[k - 1];
			}
		}
	}
	catch (...) {
		return false;
	}

	return true;
}

//////////////////////////////////////////////////////////////////////
//						Construction/Destruction                    //
//////////////////////////////////////////////////////////////////////

// ~ibProcUnitEvaluate is now `= default` in the header — m_compileCode
// (unique_ptr) handles cleanup automatically. The old manual delete
// through m_pByteCode->m_compileModule back-pointer is gone, and so is
// the back-pointer field on ibByteCode itself.

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueIterator, "Iterator", g_valueIterator);
SYSTEM_TYPE_REGISTER(ibValueFunction, "Function", g_valueFunction);
// ibValueQuery + g_valueQuery moved to procUnitLINQ.cpp along with the
// rest of the LINQ runtime; SYSTEM_TYPE_REGISTER for it lives there.
