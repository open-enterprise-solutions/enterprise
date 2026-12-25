#ifndef _COMPILE_CONTEXT__H_
#define _COMPILE_CONTEXT__H_

#include <memory>

#include "backend/compiler/byteCode.h"   // and with it byteCodeLINQ.h — ibLinqQuery lives in the bytecode now

class BACKEND_API ibCompileCode;

//function properties — RETURN_* tags the kind of compile-context, used
//both for `Return` statement validation and for closure-capture /
//parent-walk discipline (anonymous bodies stop the parent search).
//Function/Procedure axis is encoded directly in the enum so callers can
//derive m_bCodeRet from m_numReturn without a side flag — no separate
//"keyword returns value" local needed at signature parse time.
enum {
	RETURN_NONE = 0,           //no return — module-level (NOP for `Return`)
	RETURN_PROCEDURE,          //named procedure body (returns nothing)
	RETURN_FUNCTION,           //named function body (returns a value)
	RETURN_LAMBDA_PROCEDURE,   //anonymous Procedure(...) body
	RETURN_LAMBDA_FUNCTION,    //anonymous Function(...) body
	RETURN_BLOCK,              //block-scope (`{ }` in CES, control-structure body)
};

// Access modifier for functions / procedures / module variables. Exactly one
// per declaration; default Private. Replaces the old boolean "export" flag —
// Public is the export level, Protected is the new child-visible middle tier.
enum {
	ACCESS_PRIVATE = 0,   // default — module-local, not visible outside
	ACCESS_PUBLIC,        // exported — visible application-wide (was `Export`)
	ACCESS_PROTECTED,     // visible to children (object -> its forms)
};

// True when a context is any lambda boundary — Phase B compile
// discipline stops parent-context walks here so lambda bodies can't
// see outer-function locals.
inline bool IsReturnLambda(short numReturn) {
	return numReturn == RETURN_LAMBDA_FUNCTION
	    || numReturn == RETURN_LAMBDA_PROCEDURE;
}

// True when a context body is expected to produce a return value
// (Function form, named or anonymous). Used to gate `Return` syntax
// and to stamp ibFunction::m_bCodeRet at compile finalize.
inline bool IsReturnFunction(short numReturn) {
	return numReturn == RETURN_FUNCTION
	    || numReturn == RETURN_LAMBDA_FUNCTION;
}

//variable flags (specified with a negative value in the nArray attribute of the bytecode)
enum {
	DEF_VAR_SKIP = -1,// missing parameter
	DEF_VAR_DEFAULT = -2,//default parameter
	DEF_VAR_TEMP_COPY = -3,//a cell the compiler keeps for itself (a pipeline's row, counter, bucket) — copied
	// ⭐ AN EXPRESSION'S TEMPORARY — an assignment MOVES it (OPER_LET, procUnit.cpp): it only carries a value between
	// real ones. A copy left it holding the value until the frame ended, so after `Excel = Undefined` an application
	// stayed alive in it (2026-11-03). Cheaper as well: nothing is counted up to be counted down.
	DEF_VAR_TEMP_MOVE = -4,
	DEF_VAR_NORET = -7,//function (procedure) does not return values
	DEF_VAR_CONST = 1000,//loading constants
};

// ⭐⭐ WHERE A `return` GOES WHEN THERE IS NO FRAME TO LEAVE.
//
// A lambda folded into somebody else's loop has no frame of its own — that IS the fold — so its
// `return <expr>` cannot become an OPER_RET: the frame that instruction would leave belongs to the
// procedure the loop is written in, and returning from THAT is a different program. What the body
// means is "this is the value, and the body is over", and that is two ordinary instructions: write
// the value into the cell the fold is waiting on, and jump past the rest of the body.
//
// The jump is the pattern this compiler uses wherever it has to name an address it does not know
// yet — record the position, keep going, write the answer into that position when the body closes.
// So a folded body may be as wide as any block: an `if`, a nested block, several returns. Before
// this, the fold demanded a body of exactly one `return <expr>` and everything else fell to the
// road that builds state objects — which was never a statement about the loop, only about where a
// value could be put.
// 🛑 …AND IT HAS TO CLOSE WHAT IT JUMPS OUT OF. A block scope is a PAIR of instructions, and a jump
// that leaves a block without running the exit leaves the runtime's scope depth one higher forever.
// Inside a per-call frame that is invisible — the frame dies with the call. Folded into the caller's
// loop there is no such frame: the depth would climb once a row and never come down, which is the
// same defect that killed a 300k-row run this morning from the other side (procUnitLINQ.cpp). So the
// capture remembers how deep the body started, and each `return` closes exactly what it is inside of
// before it jumps.
struct ibReturnCapture {
	ibParamUnit      m_valueCell;   // what `return <expr>` writes into
	std::vector<int> m_jumps;       // the OPER_GOTO positions, patched when the body closes
	int              m_scopeDepth = 0;  // the compiler's block depth OUTSIDE the body
};

struct ibCompileContext {

#pragma region __context_unit_h__

	//variable definition
	struct ibVariable
	{
		ibVariable() : m_kind(ibVarKind::Local), m_bTempVar(false), m_numVariable(0), m_clsid(0) {}
		ibVariable(const ibString& strVariableName) : m_kind(ibVarKind::Local), m_bTempVar(false), m_numVariable(0), m_clsid(0), m_strRealName(strVariableName) {}

		// Construct from bytecode-side info — used by FindVariable's
		// bytecode fallback, and for an expression's host contexts
		// (ibCompileEval), so a name the bytecode keeps produces an
		// ibVariable for the caller's emission path.
		ibVariable(const ibString& strVariableName, const ibByteCode::ibByteCodeVarInfo& info)
			// Kind copied straight from the bc entry (same ibVarKind enum).
			// A plain kind=Local entry comes here only for an expression's
			// host (FindVariable filters them). m_access stays Private (default):
			// the synth var's visibility was already decided by the bc-walk
			// that found it, and tryEmit historically read m_access (default
			// Private) on these — preserve that.
			: m_kind(info.m_kind),
			  // Temps are filtered out at bc-mirror sites — synth from
			  // bc-info is never a temp.
			  m_bTempVar(false),
			  m_scopeDepth(info.m_scopeDepth),
			  m_numVariable(info.m_slotIndex),
			  m_clsid(info.m_clsid),
			  m_strRealName(info.m_strRealName.IsEmpty() ? strVariableName : info.m_strRealName),
			  m_strContext(info.m_strContext)
		{
		}

		// Kind discriminator (reuses the bc-side ibVarKind). Sole "what is
		// this entry" tag — replaces the m_bExport / m_bContext / m_bExternal
		// booleans. Set at PushVariable from (m_strContext / context / export);
		// PrepareModuleData Pass 1 flips an extern's kind to External, the
		// access stamp flips a Protected decl to Protected. The bc mirror
		// copies it verbatim.
		ibVarKind m_kind = ibVarKind::Local;
		// Access modifier (ibAccessModifier): Private(0) / Public / Protected,
		// default Private. Drives the parent-chain visibility gate. Kept as a
		// SEPARATE axis from m_kind: a system binding (External / Context /
		// ContextProp) is Public-visible yet is NOT kind=Export.
		int  m_access = 0;
		bool m_bTempVar;
		// Nesting depth of the OPER_CTX_BEGIN stack at declaration site.
		// 0 = fn-frame / module-body. Stamped at PushVariable time from
		// m_compileModule->m_activeScopes.size(). Copied into bc-side
		// ibByteCodeVarInfo::m_scopeDepth at compile finalize; runtime
		// compares against ibRunContext::m_currentScopeDepth to gate
		// debugger Locals visibility.
		int m_scopeDepth = 0;
		unsigned int m_numVariable;
		// THE TYPE, as a class id — 0 when there is none.
		//
		// Two things that used to be told apart now share it, because they are
		// the same fact: the type DECLARED in the source (`Number x`), and the
		// type of the value an External / Context entry is bound to (stamped in
		// PrepareModuleData from the live value's GetClassType(), read by the
		// runtime pre-flight). Both answer "what is this slot".
		ibClassId m_clsid = 0;
		ibString m_strRealName; // Real variable name (canonical identifier)
		ibString m_strContext; //name of the context variable

		// Kind predicates — mirror the bc-side ibByteCodeVarInfo helpers.
		// A declared private local — the family's missing member, and the one the
		// parent-chain gate asks for: a child sees its parent entire EXCEPT these.
		// (`var X Public` is stamped kind=Export at creation and `Protected` flips to
		// its own kind, so an access modifier never leaves an entry Local.)
		bool IsLocal()       const { return m_kind == ibVarKind::Local; }
		bool IsExport()      const { return m_kind == ibVarKind::Export; }
		bool IsContext()     const { return m_kind == ibVarKind::Context; }
		bool IsExternal()    const { return m_kind == ibVarKind::External; }
		bool IsContextProp() const { return m_kind == ibVarKind::ContextProp; }

		// "Is this a context-related entry?" — bare context binding
		// (Manager / ThisForm) or a Pass-3 prop of a binding (Catalogs of
		// Manager). Used by the identifier-path emitter to decide between
		// OPER_GET (bare binding → frame slot) and OPER_GET_A (prop on
		// parent var) — see compileCode.cpp's isContextProp gate.
		bool IsContextRelated() const {
			return IsContext() || IsContextProp();
		}

		// Access predicates over m_access (Private default). Mirror the
		// bc-side ibByteCodeVarInfo names; IsPrivate == bc-side IsLocal.
		bool IsProtected() const { return m_access == ACCESS_PROTECTED; }
		bool IsPublic()    const { return m_access == ACCESS_PUBLIC; }
		bool IsPrivate()   const { return m_access == ACCESS_PRIVATE; }
	};

	//function definition
	struct ibFunction
	{
		struct ibParamVariable
		{
			ibParamVariable() : m_bByValue(false) {
				m_puValue.m_numArray = -1;
				m_puValue.m_numIndex = -1;
			}

			// Construct from bytecode-side ibByteParam + the param's
			// real-cased name (now carried on ibByteParam::m_strName,
			// passed in by the caller).
			ibParamVariable(const ibString& strParamName, const ibByteCode::ibByteParam& bp)
				: m_bByValue(bp.m_bByValue),
				  m_strName(strParamName)
			{
				// The bytecode carries the descriptor, not the type name (byteCode.h):
				// the compile side keeps its own m_clsid, which is a compile-time
				// concern and never travelled in the bytecode to begin with.
				m_puValue.m_numArray = bp.m_defaultValue.m_numArray;
				m_puValue.m_numIndex = bp.m_defaultValue.m_numIndex;
			}

			bool m_bByValue;
			ibString m_strName; // Variable name
			ibClassId m_clsid = 0;   // declared type; 0 = untyped
			ibParamUnit m_puValue; // Default value
		};

		ibFunction(const ibString& strFuncName, ibCompileContext* compileContext = nullptr) :
			m_kind(ibFnKind::Local),
			m_strRealName(strFuncName),
			m_lVarCount(0), m_nStart(0), m_nFinish(0), m_numLine(0)
		{
			// Wire the back-pointer (functionContext->m_functionContext = this)
			// so compile-time scope walks know the active function.
			// Lifetime of the compile-context is owned by the caller
			// (CompileFunction's local unique_ptr) — ibFunction no
			// longer holds or deletes it.
			if (compileContext != nullptr)
				compileContext->m_functionContext = this;
		}

		// Construct from bytecode-side ibByteFunction — used by
		// FindFunction's bytecode fallback. No compile-context to
		// wire (eval / synthesized path); back-pointer stays null.
		ibFunction(const ibString& strFuncName, const ibByteCode::ibByteFunction& fn)
			// Listed in declaration order — that is the order they are actually
			// constructed in, whatever this list says.
			: m_kind(fn.m_kind),
			  m_bCodeRet(fn.m_bCodeRet),
			  // Same class of bug as the context-method m_bCodeRet gap: a
			  // default-false flag the reconstruction path must restore — here
			  // a silent loss of the modifier: a cross-module call to a cached
			  // function would emit a plain OPER_CALL and quietly stop
			  // memoising, with nothing to see but the time.
			  m_valueCached(fn.m_valueCached),
			  // And the third of the same kind — without it a built-in of negative
			  // arity resolved through bytecode refuses every call it is given.
			  m_valueVariadic(fn.m_valueVariadic),
			  m_strRealName(fn.m_strRealName.IsEmpty() ? strFuncName : fn.m_strRealName),
			  m_strContext(fn.m_strContext),
			  m_lVarCount(fn.m_lVarCount),
			  m_nStart(fn.m_lCodeLine), m_nFinish(0), m_numLine(0)
		{
			m_listParam.reserve(fn.m_listParam.size());
			for (size_t i = 0; i < fn.m_listParam.size(); i++) {
				m_listParam.emplace_back(fn.m_listParam[i].m_strName, fn.m_listParam[i]);
			}
		}

		~ibFunction() = default;

		// Access predicates over m_access (Private default). Mirror the
		// bc-side ibByteFunction names; IsPrivate == bc-side IsLocal.
		bool IsProtected() const { return m_access == ACCESS_PROTECTED; }
		bool IsPublic()    const { return m_access == ACCESS_PUBLIC; }
		bool IsPrivate()   const { return m_access == ACCESS_PRIVATE; }

		// Kind discriminator (reuses the bc-side ibFnKind). Replaces the
		// m_bExport / m_bContext booleans. ContextMethod = a binding's method
		// (m_strContext set); Export / Protected = user-declared with that
		// access; Local = private. The bc mirror copies it directly (Lambda
		// kind is stamped bc-side only, after the mirror).
		ibFnKind m_kind = ibFnKind::Local;
		// Access modifier (ibAccessModifier): Private(0) / Public / Protected,
		// default Private. Separate axis from m_kind (a ContextMethod is
		// cross-bc visible yet not kind=Export).
		int  m_access = 0;

		// Mirror of bytecode-side m_bCodeRet — true for FUNCTION (returns
		// a value), false for PROCEDURE. Settled at CompileFunction
		// finalize. Used by PushCallFunction to gate "called as function
		// without LHS" (only PROCEDURE allowed). Replaces the legacy
		// m_compileContext->m_numReturn == RETURN_FUNCTION check, so the
		// synth path in GetFunction (cross-module bytecode-resolved
		// function) no longer needs a stub ibCompileContext just to
		// carry the return-kind.
		bool m_bCodeRet = false;

		// Closure capture — filled by GetVariable when an identifier resolves
		// past a crossed lambda boundary; mirrored to ibByteFunction::
		// m_listCaptured (see there) at EmitFunctionBody finalize via the
		// templated ctor. Kept sorted by (depth, slot), each entry once.
		std::vector<ibParamRunUnit> m_listCaptured;

		// `Cached` — memoise the result per argument tuple. A SECOND axis
		// beside m_access (Private Cached / Public Cached both parse), and
		// legal only where there is a result to keep: a PROCEDURE with the
		// modifier is refused at ParseFunctionSignature. Mirrored to
		// ibByteFunction::m_valueCached, which is where the RUNTIME reads it —
		// at the function's entry opcode. The call site emits an ordinary call:
		// the modifier belongs to the callee, not to whoever names it.
		bool m_valueCached = false;

		// A built-in that takes AS MANY ARGUMENTS AS IT IS GIVEN — declared by
		// registering it with a negative arity (`AppendFunc("Max", -1, …)`).
		// The fact was written at registration and never read: PushFunction's
		// `for (arg = 0; arg < argCount; ...)` builds nothing for a negative
		// count, so m_listParam stayed empty and the "too many parameters" check
		// below rejected the FIRST argument. `Max` and `Min` are the only two,
		// and neither could be called at all — which is also why the infinite
		// loop inside Max survived (systemManagerFunc.cpp).
		bool m_valueVariadic = false;

		ibString m_strRealName; //Function name (canonical)
		ibClassId m_clsid = 0;   // declared return type; 0 = untyped
		ibString m_strContext; //name of the context variable

		unsigned int m_lVarCount;// number of local variables
		unsigned int m_nStart;// starting position in bytecode array
		unsigned int m_nFinish;//final position in bytecode array

		//for IntelliSense
		unsigned int m_numLine; //source line number (for breakpoints)

		ibString m_strShortDescription;//includes the entire line after the Function (Procedure) keyword
		ibString m_strLongDescription;//includes the entire merged (i.e. without empty lines) comment block before the function (procedure) definition

		std::vector<ibParamVariable> m_listParam;

		// Kind predicates — mirror the bc-side ibByteFunction helpers.
		bool IsExport()         const { return m_kind == ibFnKind::Export; }
		bool IsContextMethod()  const { return m_kind == ibFnKind::ContextMethod; }
		// Cross-bc visible: Export or ContextMethod (privates / protected /
		// lambdas are not). Replaces the old "m_bExport" sense at the dedup
		// and call sites.
		bool IsCrossBcVisible() const { return m_kind == ibFnKind::Export || m_kind == ibFnKind::ContextMethod; }

		// "Is this a context-related entry?" — a context-method (bound to a
		// binding's helper, m_strContext set). Used by the call-path emitter
		// to decide OPER_CALL vs OPER_CALL_METHOD; mirrors ibVariable's.
		bool IsContextRelated() const {
			return IsContextMethod();
		}
	};

	//label definition
	struct ibLabel
	{
		int		 m_numLine = 0;
		int		 m_numError = 0;
		ibString m_strName;
	};

#pragma endregion

	ibCompileContext(ibCompileCode* compileCode) :
		m_compileModule(compileCode), m_parentContext(nullptr), m_functionContext(nullptr),
		m_numTempVar(0), m_numFindLocalInParent(1), m_numReturn(0), m_numDoNumber(0) {
	}

	ibCompileContext(ibCompileContext* compileContext) :
		m_compileModule(nullptr), m_parentContext(compileContext), m_functionContext(nullptr),
		m_numTempVar(0), m_numFindLocalInParent(1), m_numReturn(0), m_numDoNumber(0) {
	}

	~ibCompileContext() {}

	//Create new context 
	ibCompileContext* CreateContext(short numReturn)
	{
		ibCompileContext* compileContext = new ibCompileContext(this);

		compileContext->m_numReturn = numReturn;
		compileContext->m_compileModule = m_compileModule;

		return compileContext;
	}

	//Setting jump addresses for Continue and Break commands
	void StartLoopList() {

		//create lists for Continue and Break commands (they will store the addresses of byte codes where the corresponding commands were encountered)
		m_numDoNumber++;
		m_listContinue[m_numDoNumber] = std::make_unique<std::vector<int>>();
		m_listBreak[m_numDoNumber] = std::make_unique<std::vector<int>>();
	}

	//Setting jump addresses for Continue and Break commands
	void FinishLoopList(ibByteCode& cByteCode, int gotoContinue, int gotoBreak) {
		const std::unique_ptr<std::vector<int>>& pListC = m_listContinue[m_numDoNumber];
		const std::unique_ptr<std::vector<int>>& pListB = m_listBreak[m_numDoNumber];
		if (!pListC || !pListB) {
#ifdef DEBUG 
			ibJournalInfo(ibT("compiler"), ibT("Error (FinishLoopList) gotoContinue=%d, gotoBreak=%d\n"), gotoContinue, gotoBreak);
			ibJournalInfo(ibT("compiler"), ibT("m_numDoNumber=%d\n"), m_numDoNumber);
#endif 
			m_numDoNumber--;
			return;
		}
		// (*pList)[i] — NOT `*pList[i].data()`, which is pointer arithmetic on the
		// VECTOR pointer: right for i == 0 by coincidence, a nonexistent vector
		// object for every element after it. A loop with two Continues (or two
		// Breaks) patched its second jump address into a garbage bytecode index.
		for (unsigned int i = 0; i < pListC->size(); i++) {
			cByteCode.m_listCode[(*pListC)[i]].m_param1.m_numIndex = gotoContinue;
		}
		for (unsigned int i = 0; i < pListB->size(); i++) {
			cByteCode.m_listCode[(*pListB)[i]].m_param1.m_numIndex = gotoBreak;
		}
		m_listContinue.erase(m_numDoNumber);   // the erase IS the release now — pListC / pListB are gone with it
		m_listBreak.erase(m_numDoNumber);      // was a second erase of m_listContinue — m_listBreak kept a dangling entry
		m_numDoNumber--;
	}

	// ⭐ THE CONTEXT THAT OPENED THE INNERMOST LOOP — this one, or the nearest parent that has one.
	//
	// 🛑 WHY IT HAS TO CLIMB: in C-style a loop's BODY compiles in a child context
	// (CompileFor / CompileForeach / CompileWhile hand CompileBlock a CreateLocalContext), while
	// StartLoopList opened the loop on the context above it. Asking the context in hand therefore
	// found no jump list at all, and `continue` / `break` were refused as "outside a loop" in EVERY
	// loop of the braces dialect — the VES dialect compiles the body into the same context and never
	// showed it. Return already climbs, for exactly this reason.
	//
	// ⚠ `find`, not `operator[]`: the subscript INSERTS a null entry for a level that was never
	// opened, so merely asking the question would grow the map and make the next lookup find a hole
	// that looks like a loop.
	ibCompileContext* FindLoopContext() {
		for (ibCompileContext* ctx = this; ctx != nullptr; ctx = ctx->m_parentContext) {
			const auto found = ctx->m_listContinue.find(ctx->m_numDoNumber);
			if (found != ctx->m_listContinue.end() && found->second != nullptr)
				return ctx;
		}
		return nullptr;
	}

	void CreateLabels();

	ibParamUnit CreateVariable(long long numArray);
	ibParamUnit CreateVariable(const ibString& strPrefix = ibT("@temp_"), long long numArray = DEF_VAR_TEMP_COPY);
	ibParamUnit AddVariable(const ibString& strVarName, const ibClassId& typeClsid = 0, bool bExport = false, bool bContext = false, bool bTempVar = false);
	ibParamUnit GetVariable(const ibString& strVarName, bool bFindInParent = true, bool bCheckError = false, bool bContext = false, bool bTempVar = false);

	void PushVariable(const ibString& strVarName, const ibString& strContextVar, unsigned int numVariable,
		const ibClassId& typeClsid = 0, bool exportVar = true, bool contextVar = true, bool tempVar = false);
	void PushFunction(const ibString& strFuncName, const ibString& strContextVar, const ibString& strShortDescription, unsigned int numFunction,
		bool hasRetVal = true, int argCount = 0);

	bool FindVariable(const ibString& strVarName, std::shared_ptr<ibVariable>& foundedVar, bool context = false);
	bool FindFunction(const ibString& strFuncName, std::shared_ptr<ibFunction>& foundedFunc, bool context = false);

	// How many frames this context stands below its module: 0 the module's own, 1 a procedure's body, one more for
	// each lambda around it — every context up to the module's root but a block, as GetVariable counts an operand's.
	long GetFrameDepth() const;

	// A function whose body is still being compiled around this context: its own, or the one a lambda here is
	// written in, at any depth. Its frame size is known only once that body closes.
	bool IsInBodyOf(const ibFunction* function) const {
		for (const ibCompileContext* ctx = this; ctx != nullptr; ctx = ctx->m_parentContext)
			if (ctx->m_functionContext == function)
				return true;
		return false;
	}

	//Reset compile context
	void Reset() {

		m_numDoNumber = 0;
		m_numReturn = 0;
		m_numTempVar = 0;
		m_returnCapture = nullptr;

		m_numFindLocalInParent = 1;

		m_listContinue.clear();
		m_listBreak.clear();

		m_listLabel.clear();
		m_listLabelDef.clear();

		// clear functions & variables 
		m_listVariable.clear();
		m_listFunction.clear();
	}

	ibCompileCode* m_compileModule;
	ibCompileContext* m_parentContext; //parent context

	//current context 
	ibFunction* m_functionContext;

	//VARIABLES
	// Storage is a vector keyed by m_strRealName via case-insensitive
	// find_if (symmetric with the bc-side m_listVar flip). Declaration
	// order is preserved; lookups are linear scans (small N per context).
	std::vector<std::shared_ptr<ibVariable>> m_listVariable;

	int m_numTempVar;//current temporary variable number
	int m_numFindLocalInParent;//flag for searching variables in the parent (one level up), in other cases only export variables are searched in parents)

	//FUNCTIONS AND PROCEDURES
	// Vector keyed by m_strRealName via case-insensitive find_if (see m_listVariable).
	std::vector<std::shared_ptr<ibFunction>> m_listFunction; //list of encountered function definitions

	short m_numReturn;//RETURN operator processing mode: RETURN_NONE,RETURN_PROCEDURE,RETURN_FUNCTION

	// Non-null only while a FOLDED LAMBDA BODY is being compiled — see ibReturnCapture above.
	// Non-owning: the record is a local of the fold that installed it and dies with it.
	ibReturnCapture* m_returnCapture = nullptr;

	// ⚠ CLIMBS ONLY THROUGH BLOCKS, exactly as `return` itself does. A nested function or lambda
	// definition inside a folded body opens a context that is not RETURN_BLOCK, and its own
	// `return` is its own business — the walk stops there and the ordinary OPER_RET is emitted.
	ibReturnCapture* FindReturnCapture() {
		for (ibCompileContext* ctx = this; ctx != nullptr; ctx = ctx->m_parentContext) {
			if (ctx->m_returnCapture != nullptr)
				return ctx->m_returnCapture;
			if (ctx->m_numReturn != RETURN_BLOCK)
				break;
		}
		return nullptr;
	}

	// LINQ — WHICH QUERY THIS SCOPE IS INSIDE, and nothing more. The query itself lives in the
	// bytecode's full form (ibByteExtCode::m_listLinq, byteCodeLINQ.h): the tape is the tree, so
	// what a query is made of belongs to the tape and not to a scope that happens to be open while
	// it is read. Non-null only on the RETURN_BLOCK-kind context CompileLinqExpression opens for the
	// LINQ scope; a deque entry does not move, so the pointer stays good for the whole compilation.
	ibLinqQuery* m_linqQuery = nullptr;

	// LINQ-scope predicate helpers. IsLinq() — this context IS the
	// LINQ scope (it names the query). IsInLinq() — this
	// context or any ancestor is a LINQ scope; used by IntelliSense /
	// validation hooks that need to know "are we inside a LINQ block?"
	// without caring which level introduced the scope.
	bool IsLinq() const { return m_linqQuery != nullptr; }
	bool IsInLinq() const {
		for (const ibCompileContext* c = this; c; c = c->m_parentContext)
			if (c->m_linqQuery != nullptr) return true;
		return false;
	}

	//LOOPS
	//Service attributes
	unsigned short m_numDoNumber;//nested loop number

	// ⚠ THE LIST OWNS ITSELF, because the only way out is not the one that was coded for.
	// FinishLoopList deleted both vectors and was the sole place that did; a compilation that
	// FAILS between StartLoopList and FinishLoopList — a refused LINQ clause, a script the corpus
	// cannot compile — never reaches it, and the destructor of this context is empty. So a unique_ptr
	// per entry: erase releases, Reset releases, and the context taking its leave releases.
	// (A null entry still means "no loop opened at this level" — FindLoopContext reads it that way,
	//  and operator[] on a level nobody opened still inserts exactly that.)
	std::map<unsigned short, std::unique_ptr<std::vector<int>>> m_listContinue;//addresses of Continue operators
	std::map<unsigned short, std::unique_ptr<std::vector<int>>> m_listBreak;//addresses of Break operators

	//LABELS
	std::map<ibString, unsigned int> m_listLabelDef; //declarations
	std::vector<std::shared_ptr<ibLabel>> m_listLabel; //list of encountered transitions to labels
};

#endif