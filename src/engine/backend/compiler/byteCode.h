#ifndef __BYTE_CODE_H__
#define __BYTE_CODE_H__

#include "backend/compiler/value.h"     // ibValue::GetIdObjectFromString — the type registry

// A TYPE NAME AS WRITTEN → its class id; nothing declared → no id.
//
// One vocabulary: `Array`, `AnyRef` and `CatalogRef` resolve the same way,
// because a barrier IS a registered type. The registry RAISES on a name nobody
// has, and that raise is the point — a declared type that does not exist must
// fail at compile time rather than become an empty value at run time.
inline ibClassId ib_type_clsid(const ibString& typeName)
{
	return typeName.IsEmpty() ? 0 : ibValue::GetIdObjectFromString(typeName);
}

//*******************************************************************************

// Per-entry kind tag for the unified bc symbol table (m_listVar /
// m_listFunc). Discriminator that replaces the m_bContext +
// m_strContext + m_bExport combo: one find_if + switch-on-kind, no
// post-fact "found but ctx empty → drop" hack at the emitter site.
//
//   - Local        — user-declared private frame var. Visible only
//                    inside the owning bc; not visible cross-bc.
//                    m_slotIndex = frame slot.
//   - Export       — user-declared export. Same frame-slot semantics
//                    as Local; visibility extends cross-bc through
//                    FindVariable. PrepareNames of business objects
//                    picks up Export entries as props.
//   - External     — runtime-bound by the binder, no prop introspection.
//                    m_slotIndex = extern-slot (binder fills it).
//   - Context      — top-level binding (`Manager`, `ThisForm`). Same
//                    extern-slot semantics as External; the distinction
//                    is that Context exposes a self-ref helper whose
//                    props/methods become bare-callable (Catalogs,
//                    GetForm), and whose scope-local ones answer
//                    IsPropScoped on the VALUE.
//   - ContextProp  — prop of a Context binding (`Catalogs` of Manager).
//                    m_slotIndex = prop-index in the parent's helper;
//                    m_parentRef points at the Context entry. Emit goes
//                    OPER_GET_A on parent + prop name from the const
//                    pool. No frame slot of its own.
enum class ibVarKind : uint8_t {
	Local,
	Export,
	External,
	Context,
	ContextProp,
	Protected,   // appended (AOT-stable) — visible to children, not application-wide
};

// Function-side discriminator. Three categories — matches the
// user-visible function classification (export / context / local),
// no redundant m_bExport flag:
//   - Local         — user-defined module function, private (visible
//                     only to its own bc). m_lCodeLine is the entry IP.
//   - Export        — user-defined function with explicit `export`,
//                     visible cross-bc. m_lCodeLine is the entry IP.
//   - ContextMethod — Pass-3 method of a Context binding (e.g. GetForm
//                     on Manager). No own IP — calls dispatch via
//                     OPER_CALL_METHOD on the parent binding + method name.
//                     m_strContext holds the parent name; m_parentRef
//                     points at the Context entry in m_listVar.
enum class ibFnKind : uint8_t {
	Local,
	Export,
	ContextMethod,
	// Anonymous lambda — pushed to m_listFunc with synthetic name
	// "<lambda@<lo>>" so debugger / eval / FindFunctionByEntry pick
	// up the same metadata path as named functions. Filtered out of
	// name-keyed lookups via IsLambda() — `<` prefix keeps callers
	// safe even if the filter is missed (no valid identifier starts
	// with it). Cross-bc invisible by definition (anonymous).
	Lambda,
	Protected,   // appended (AOT-stable) — visible to children, not application-wide
};

// Forward decl — full definition lives after ibByteCode so the
// binder can reference ibByteCode::ibByteCodeVarInfo as the
// required-bindings table.
class BACKEND_API ibByteBinder;

// Forward decls for the AOT (Ahead-Of-Time) bytecode persistence
// layer. SerializeAOT writes a compiled ibByteCode to a memory
// stream (intended for sys_bytecode_cache.blob); DeserializeAOT
// reads it back. Keeping these out-of-line in byteCodeAOT.cpp so
// byteCode.h stays free of core/memory/memoryStream.h.
class ibWriterMemory; // core/memory/memoryStream.h
class ibReaderMemory; // core/memory/memoryStream.h

// ⭐ AN OPERAND IS TWO int — a slot and its frame, a constant's number, a jump, a count, a DEF_VAR_* mark. They were
// two long long from the days an operand held a reference, and nothing 64-bit is left in one: a class id (OPER_NEW,
// OPER_SET_TYPE) is a CONSTANT, and the operand is its number in the pool (Max, 2026-11-14).
struct ibParamRunUnit {
	int m_numArray = 0;
	int m_numIndex = 0;
};

struct ibParamUnit : ibParamRunUnit {
	// THE DECLARED TYPE, as a class id — 0 when nothing was declared.
	//
	// It used to be the type's NAME. A name is a second currency: it has to be
	// compared case-insensitively, it has to be resolved before it can be used
	// for anything, and two spellings of the same type are two different strings.
	// The id is what every consumer actually wants — the gate, the typed-opcode
	// choice, the bytecode mirrors — and the name is spelled back from it
	// (ibValue::GetNameObjectFromId) only when a human has to read it.
	ibClassId    m_clsid = 0;
};

// ⭐⭐ THE LINQ SECTION OF THE COMPILER'S BYTECODE — included HERE because it is built out of
// ibParamUnit above and is a member of ibByteExtCode below. What it holds, and why it lives in
// the bytecode rather than in a compile scope, is written at the top of the file itself.
#include "backend/compiler/byteCodeLINQ.h"

// WHERE THE TEXT OF AN INSTRUCTION STANDS — one for every module a code was compiled of (a global module's text is
// compiled with this module's own), and an instruction names it by its number (ibByteCode::m_listSource).
struct ibByteSource {
	ibString	 m_strModuleName;	 // module name (since it is possible to include connections from different modules)
	ibString	 m_strDocPath; 	 	 // unique path to the document
	ibString	 m_strFileName; 	 // path to the file (an external data tool's or report's)

	bool operator==(const ibByteSource&) const = default;
};

//storing one program step — 44 bytes, less than a cache line: there are tens of thousands of them in an application, and
//the interpreter reads them one after another
struct ibByteUnit {

	short		 m_numOper = 0;			//instruction code
	unsigned short m_numSource = 0;		//whose text it is (ibByteCode::GetSource), counted from 1; 0 - the compiler's own, of no text
	unsigned int m_numString = 0;		//source text number (for error output)
	unsigned int m_numLine = 0;			//source line number (for breakpoints)

	//parameters for instructions:
	ibParamRunUnit	 m_param1;
	ibParamRunUnit	 m_param2;
	ibParamRunUnit	 m_param3;
	ibParamRunUnit	 m_param4;			 // - used for optimization
};

// ⭐ THE CODE THAT RUNS, BY ITS NAME — and every link to it is one: what a unit runs (ibProcUnit::m_pByteCode), what a
// failure keeps until it is said (ibErrorPlace, #850), a child's parent and its dependencies (m_parent, m_dependencies),
// a lambda's module (ibValueFunction::m_parentBc). A share, never an address: the object a module belongs to dies
// with the frame that held it, and the code must outlive it for as long as anything still reads it.
// The name says what the holder may do: ...Ptr writes — whoever makes it, until it is given out (and the compiler,
// ibByteExtCodePtr); ...ConstPtr only reads — everything that runs it or links to it. ⭐ GIVEN OUT, IT IS WRITTEN NO MORE:
// one code stands for every session of an application (ibByteCodeStorage), and several threads read it at once.
using ibByteCodePtr = std::shared_ptr<struct ibByteCode>;
using ibByteCodeConstPtr = std::shared_ptr<const struct ibByteCode>;

struct ibByteCode {

	// Per-parameter info inside ibByteFunction. Mirrors the runtime
	// shape of compile-context's ibParamVariable so cross-module call
	// emit (PushCallFunction → OPER_SET / OPER_SETCONST) can read
	// directly from bytecode without a live ibCompileContext.
	//
	// m_defaultValue.m_numArray == DEF_VAR_SKIP marks "no default"
	// — caller must supply an arg or fail. Other values feed
	// OPER_SETCONST when caller omits the arg.
	struct ibByteParam {
		// Declared `Val` — the argument is COPIED into the callee's slot.
		// Parameters are by reference by default, so this bit is set only by the
		// keyword. It was called `m_bByRef` and meant the exact opposite of its
		// name: the compiler wrote it at `Val` and the runtime copied on 1.
		// Wire format is unchanged (one std::uint8_t), so no AOT version moves.
		bool        m_bByValue     = false;
		ibClassId   m_clsid        = 0;        // 0 = dynamic; for CHECK_TYPE
		// The default-value DESCRIPTOR — slot coordinates only. It used to be an
		// ibParamUnit, which drags a TYPE NAME along; the bytecode already has the
		// type as m_clsid above, and the runtime reads nothing but m_numArray /
		// m_numIndex here. A name is for a message to a human, and that one is
		// spelled from the id (ibValue::GetNameObjectFromId) at the moment it is
		// needed — not carried in every parameter of every compiled function.
		ibParamRunUnit m_defaultValue;          // m_numArray = DEF_VAR_SKIP if none
		// Original-cased parameter name. Folded in from the former
		// parallel ibByteFunction::m_listParamRealName vector — the name
		// now travels with the param's own data (debugger SendStack +
		// lambda missing-arg diagnostics read it).
		ibString    m_strName;
	};

	// Symbol entry in m_listVar / ibByteFunction::m_listLocals (both
	// vectors after the unification). Carries the name (m_strRealName),
	// the runtime frame slot (m_slotIndex), and the kind discriminator
	// (m_kind). Implicit `operator long()` returns m_slotIndex so
	// short-form callers (`(long)entry`) read the slot directly.
	struct ibByteCodeVarInfo {
		long      m_slotIndex = 0;
		ibClassId m_clsid     = 0;       // 0 = dynamic, no CHECK_TYPE needed
		// Discriminator — see ibVarKind header comment. Sole "what is
		// this entry" tag; legacy m_bContext / m_bExport mirrors are
		// gone — readers that need them derive via IsContext() /
		// IsExport() helpers.
		ibVarKind m_kind       = ibVarKind::Local;

		// Convenience predicates — preferred over inline `m_kind == X`
		// at callsites. Symmetric set with ibByteFunction's IsLocal /
		// IsExport / IsContextMethod.
		bool IsLocal()       const { return m_kind == ibVarKind::Local; }
		bool IsExport()      const { return m_kind == ibVarKind::Export; }
		bool IsExternal()    const { return m_kind == ibVarKind::External; }
		bool IsContext()     const { return m_kind == ibVarKind::Context; }
		bool IsContextProp() const { return m_kind == ibVarKind::ContextProp; }
		bool IsProtected()   const { return m_kind == ibVarKind::Protected; }
		bool IsPublic()      const { return IsExport(); }  // access-named alias
		bool IsPrivate()     const { return IsLocal(); }   // access-named alias
		// "Required to bind" — runtime binder fills these slots.
		bool IsBindRequired() const { return m_kind == ibVarKind::External || m_kind == ibVarKind::Context; }
		// "Bindable" — the binder MAY seed this slot. Adds plain Local (a bound
		// local like a constant's Value): not must-bind, no pre-flight checks,
		// filled only when the binder actually carries a value for it.
		bool IsBindable() const { return IsBindRequired() || m_kind == ibVarKind::Local; }
		// "User frame var" — visible to debugger's locals view.
		bool IsUserLocal()    const { return m_kind == ibVarKind::Local || m_kind == ibVarKind::Export; }

		// ContextProp only: index of the parent Context entry in the
		// owning vector. -1 until step 2 — the unification step — when
		// the per-kind maps merge into a single std::vector and the
		// parent reference becomes meaningful as an integer index. Until
		// then, parent is identified by m_strContext (the parent's name).
		long      m_parentRef  = -1;

		// Original-cased name. Canonical identifier for the entry —
		// both m_listVar and m_listLocals are vectors keyed by this
		// field via case-insensitive find_if. Debugger renders this so
		// the variable list matches the user's source.
		ibString  m_strRealName;

		// Compile-time scope nesting depth at the var's declaration
		// site. 0 = fn-frame / module-body level (always visible).
		// 1+ = nested inside that many open `{ }` blocks. Runtime
		// tracks current depth via OPER_CTX_BEGIN (++) / CTX_END (--);
		// SendLocalVariables filters entries by m_scopeDepth <=
		// ctx.m_currentScopeDepth so a debugger paused outside the
		// block (current depth less than entry's stamp) doesn't see
		// rows for vars declared inside it.
		int       m_scopeDepth = 0;

		// Parent-context name for context-prop entries (e.g. "Catalogs"
		// is a prop of "MANAGER"). Empty for regular vars. When set,
		// this entry is NOT a flat extern slot — `m_slotIndex` is a
		// prop index in the parent context value, and access compiles
		// to OPER_GET_A on the parent var. Mirrored from compile-side
		// ibVariable::m_strContext.
		ibString  m_strContext;

		ibByteCodeVarInfo() = default;
		ibByteCodeVarInfo(long slot) : m_slotIndex(slot) {}
		operator long() const { return m_slotIndex; }

		// Construct from compile-side ibVariable. Templated to keep
		// byteCode.h free of compileContext.h — instantiated at the
		// mirror site (compileCode.cpp, which includes both headers).
		// CompileVar must expose: m_numVariable, m_clsid, m_kind,
		// m_strRealName, m_strContext, m_scopeDepth, m_clsid.
		// Temps are filtered out at the mirror site — they never reach
		// bc-level structs.
		template<typename CompileVar>
		explicit ibByteCodeVarInfo(const CompileVar& v)
			: m_slotIndex(v.m_numVariable),
			  m_clsid(v.m_clsid),
			  m_strRealName(v.m_strRealName),
			  m_scopeDepth(v.m_scopeDepth),
			  m_strContext(v.m_strContext)
		{
			// Compile-side ibVariable now carries the authoritative kind in
			// the SAME ibVarKind enum (set at PushVariable + the extern /
			// access stamps), so the mirror is a straight copy — no more
			// boolean-cascade derivation here.
			m_kind = v.m_kind;
		}

	};

	struct ibByteFunction {

		operator long() const { return m_lCodeLine; }

		long m_lCodeLine = -1;       // entry IP into m_listCode
		bool m_bCodeRet = false;     // true → function (returns); false → procedure

		// Extended fields — populated at compile finalize. Allow a
		// cross-module call to be fully assembled from bytecode
		// without reaching into a live ibCompileContext::ibFunction.
		// Older bytecodes (pre-extension) leave these zero / empty;
		// PushCallFunction's null/size checks still cover that case.
		long      m_lVarCount    = 0;          // # of locals; for frame allocation
		ibClassId m_returnClsid  = 0;          // 0 = dynamic; for return-value CHECK_TYPE
		std::vector<ibByteParam> m_listParam;   // params (count = size(); name on each ibByteParam)

		// Discriminator — sole "what is this entry" tag. m_bContext /
		// m_bExport legacy mirrors are gone; readers derive via the
		// helpers (IsContextMethod / IsExport).
		ibFnKind  m_kind         = ibFnKind::Local;

		// ⭐⭐ THE VARIABLES A LAMBDA TAKES — (depth, slot) as the body addresses them, sorted by depth,
		// each once:
		//   - depth 0 — this function's own variables a lambda inside it references: the frame makes
		//     them cells on entry (ibRunContext::Enter);
		//   - depth 1 and further — for a lambda, the outer variables it takes: the ones it references,
		//     and the ones a lambda inside it does, which is made while this one runs and takes them out
		//     of what this one took (OPER_LFUNC, ibRunCaptureContext).
		// Filled by the compiler's GetVariable. Until 2026-11-03 this was `m_needsHeapFrame`: the frame
		// was built on the heap and a lambda took it whole, with every variable in it.
		std::vector<ibParamRunUnit> m_listCaptured;

		// `Cached` — the result is kept per argument tuple, on the ProcUnit
		// that owns this function. THE LIFETIME IS OWNERSHIP, not a clock:
		// the store dies with its ProcUnit, so an object module's cache
		// lasts as long as that object and a shared module's lasts as long
		// as the root it hangs from. That is why there is no invalidation
		// call anywhere — nothing can go stale that outlives its holder.
		bool      m_valueCached = false;

		// "TAKES WHAT IT IS GIVEN" — a built-in registered with a NEGATIVE declared
		// arity (`AppendFunc(wxT("Max"), -1, …)`). Its parameter list is empty by
		// construction, so a caller's first argument reads as one too many unless
		// this says otherwise (compileCode.cpp's two arity checks read it).
		//
		// ⚠ THE THIRD FLAG ON THIS RECORD TO BE FORGOTTEN BY THE RECONSTRUCTION PATH,
		// after m_needsHeapFrame (now m_listCaptured) and m_valueCached above — and the symptom is the
		// same shape every time: the compile-context registration set it, the
		// bytecode did not carry it, and everything worked until a build resolved
		// the name through bytecode instead. Here that made `Max(3, 9)` answer
		// "Too many parameters passed to 'Max'" — for ANY number of arguments,
		// including one — while `Max` sat in the help with the signature it has
		// always published.
		bool      m_valueVariadic = false;

		// Convenience predicates — preferred over inline `m_kind == X`
		// at callsites. Symmetric with ibByteCodeVarInfo's helpers.
		bool IsLocal()         const { return m_kind == ibFnKind::Local; }
		bool IsExport()        const { return m_kind == ibFnKind::Export; }
		bool IsContextMethod() const { return m_kind == ibFnKind::ContextMethod; }
		bool IsLambda()        const { return m_kind == ibFnKind::Lambda; }
		bool IsProtected()     const { return m_kind == ibFnKind::Protected; }
		bool IsPublic()        const { return IsExport(); }  // access-named alias
		bool IsPrivate()       const { return IsLocal(); }   // access-named alias
		// Visible cross-bc — Export and ContextMethod (privates + lambdas filtered).
		bool IsCrossBcVisible() const { return m_kind == ibFnKind::Export || m_kind == ibFnKind::ContextMethod; }

		// ContextMethod only: index of the parent Context entry in
		// ibByteCode::m_listVar (cross-table reference — parent is a
		// variable, not a function). -1 until populated at compile
		// finalize via second-pass scan over m_listVar (analogous to
		// ibByteCodeVarInfo::m_parentRef for ContextProp).
		long      m_parentRef    = -1;

		// Original-cased name as written by the user. Canonical
		// identifier on m_listFunc — vector lookup goes through
		// case-insensitive find_if on this field.
		ibString  m_strRealName;
		// Parent-context name for context-method entries (e.g. method
		// of "MANAGER"). Empty for regular module functions. When set,
		// caller emits OPER_CALL_METHOD on the parent context — analogous
		// to ibByteCodeVarInfo::m_strContext for context-props.
		ibString  m_strContext;

		// Function-scope symbol table — all named variables visible
		// inside this function's frame (params + locals + temps).
		// Slot indices in m_listLocals are relative to THIS function's
		// frame (m_pRefLocVars sized by m_lVarCount), NOT to the module
		// body's frame. Mirrors what the compile-side
		// functionContext->m_listVariable held — debugger reads this
		// when paused inside the function (m_currentFunction != null);
		// for module-body frames it reads the bytecode-level m_listVar.
		// This split is mandatory: module-level slot indices and
		// function-level slot indices live in different ranges (the
		// function's frame is sized by its own var count), so a single
		// flat list would index past the wrong frame.
		//
		// Storage is a vector — symmetric with bc-level m_listVar.
		// Entry name lives on m_strRealName; lookup via find_if +
		// IsSameAs. Eval host-function path (compileContext.cpp's
		// GetVariable bc walk) reads this to resolve the host's locals
		// at depth=1 from an eval expression.
		std::vector<ibByteCodeVarInfo> m_listLocals;

		// ⭐⭐ THE QUERY TREE IS NOT KEPT HERE, and that is the point. It was: a second representation
		// of a body the instructions already hold in full, written at compile time, carried through
		// the AOT cache, gated by a whitelist that silently dropped kinds it did not know, and
		// versioned whenever its shape moved.
		//
		// It is DERIVED where it is wanted instead — off these very instructions
		// (compiler/lambdaQueryAST.h) — which is what lets the runtime hold the SLICED bytecode:
		// instructions and nothing else.

		ibByteFunction() = default;

		// Construct from compile-side ibFunction. Templated to keep
		// byteCode.h free of compileContext.h — instantiated at the
		// CompileFunction finalize site (compileCode.cpp). CompileFn
		// must expose: m_listParam (each with .m_bByValue, .m_clsid,
		// .m_puValue, .m_strName), m_lVarCount, m_kind,
		// m_bCodeRet, m_clsid, m_strRealName, m_strContext.
		template<typename CompileFn>
		ibByteFunction(long lAddress, const CompileFn& src)
			: m_lCodeLine(lAddress),
			  m_bCodeRet(src.m_bCodeRet),
			  m_lVarCount(src.m_lVarCount),
			  m_returnClsid(src.m_clsid),
			  m_kind(src.m_kind),
			  m_listCaptured(src.m_listCaptured),
			  m_valueCached(src.m_valueCached),
			  m_valueVariadic(src.m_valueVariadic),
			  m_strRealName(src.m_strRealName),
			  m_strContext(src.m_strContext)
		{
			m_listParam.reserve(src.m_listParam.size());
			for (const auto& p : src.m_listParam) {
				ibByteParam bp;
				bp.m_bByValue       = p.m_bByValue;
				bp.m_clsid        = p.m_clsid;
				// Slot coordinates only — the type came across as m_clsid above.
				bp.m_defaultValue.m_numArray = p.m_puValue.m_numArray;
				bp.m_defaultValue.m_numIndex = p.m_puValue.m_numIndex;
				bp.m_strName      = p.m_strName;
				m_listParam.push_back(bp);
			}
		}
	};

public:

	BACKEND_API long FindMethod(const ibString& strMethodName) const;
	BACKEND_API long FindExportMethod(const ibString& strMethodName) const;

	BACKEND_API long FindFunction(const ibString& funcName) const;
	BACKEND_API long FindExportFunction(const ibString& funcName) const;

	BACKEND_API long FindProcedure(const ibString& procName) const;
	BACKEND_API long FindExportProcedure(const ibString& procName) const;

	// Bytecode-driven cross-module symbol resolution.
	//
	// Resolve* recursively walks own tables, m_dependencies, and the
	// m_parent chain looking for the named symbol. Returns both the
	// found entry and the depth where it was found — depth feeds
	// m_numArray on the caller's emitted opcode (frames up to root
	// descriptor at runtime).
	//
	// Visibility rule, applied at each recursion level:
	//   - Depth ≤ fullVisDepth: full visibility (private + export).
	//   - Depth >  fullVisDepth: export-only. Privates never leak
	//     beyond the budget.
	//
	// `fullVisDepth` mirrors compile-context's `numCanUseLocalInParent`
	// budget: "how deep can we still see private locals of the
	// callee's parent module?". Default 0 = only own bytecode sees
	// privates; transitively visible = export-only (the conservative
	// cross-module semantic). Eval setup that historically wanted
	// to see N levels of parent locals would pass fullVisDepth=N.
	//
	// All eval / cross-module name lookup goes through this path —
	// no back-pointer to live ibCompileCode remains, which is the
	// foundation for AOT cache + bytecode-only deployment / IP
	// protection (production DB without source columns).
	struct ResolvedFunc {
		const ibByteFunction* fn    = nullptr;
		int                    depth = 0;
		explicit operator bool() const { return fn != nullptr; }
	};
	ResolvedFunc ResolveFunction(const ibString& funcName, int fullVisDepth = 0) const;

	// Convenience overload returning a synthesized compile-context
	// variable for callers that walk bc.m_parent chain in their own
	// loop (e.g. ibCompileContext::GetVariable bytecode-walk
	// fallback). Filters to entries visible cross-bc — Export /
	// External / Context / ContextProp pass; plain Locals stay
	// invisible. Templated so byteCode.h stays free of compileContext.h;
	// CompileVar must have a (wxString, ibByteCodeVarInfo) ctor.
	//
	// No scoped filter here: bc.m_parent chain is constructed
	// genealogically (form → object → manager → root for catalogs
	// etc.; eval inherits its host's chain). Foreign bcs never appear
	// in a parent walk, so scoped bindings (ThisForm / ThisObject) are
	// reachable iff they live on a real ancestor — exactly the legit
	// case. Cross-entity isolation through value chain access
	// (`Catalogs.X.CreateItem().ThisObject`) is enforced at the
	// runtime OPER_GET_A handler / autocomplete / debugger, each of which asks
	// the VALUE through IsPropScoped - NOT here, and not from a copy on the
	// variable: that copy existed, rode into the AOT blob, and was read by no one.
	template<typename CompileVar>
	bool FindVariable(const ibString& strVarName, std::shared_ptr<CompileVar>& foundedVar) const {
		auto it = std::find_if(m_listVar.begin(), m_listVar.end(),
			[&](const auto& v) {
				// A CHILD SEES ITS PARENT ENTIRE EXCEPT THE PARENT'S OWN PRIVATE
				// LOCALS — and here a private local IS kind=Local, because on this
				// side access is carried by the kind (Public is Export, Protected is
				// its own kind; see the aliases above).
				//
				// The compile-context walk asks the same thing, the same way
				// (ibCompileContext::ibVariable::IsLocal, compileContext.cpp's
				// tryEmit). It used to ask a LIST there — Public, Protected,
				// External — which left Context / ContextProp out, so one name got
				// two answers depending on which road found it, and widening either
				// road alone moved names between depths on that road only.
				if (v.IsLocal()) return false;
				return stringUtils::IsSameAs(strVarName, v.m_strRealName);
			});
		if (it == m_listVar.end()) {
			foundedVar = nullptr;
			return false;
		}
		foundedVar = std::make_shared<CompileVar>(strVarName, *it);
		return true;
	}

	// Symmetric overload for functions. Single-tier resolve over the
	// unified m_listFunc with kind filter:
	//   - Export / ContextMethod: visible cross-bc.
	//   - Local: private; not visible cross-bc.
	template<typename CompileFn>
	bool FindFunction(const ibString& strFuncName, std::shared_ptr<CompileFn>& foundedFunc) const {
		auto it = std::find_if(m_listFunc.begin(), m_listFunc.end(),
			[&](const auto& fn) {
				if (fn.IsLocal()) return false;
				return stringUtils::IsSameAs(strFuncName, fn.m_strRealName);
			});
		if (it == m_listFunc.end()) {
			foundedFunc = nullptr;
			return false;
		}
		foundedFunc = std::make_shared<CompileFn>(strFuncName, *it);
		return true;
	}

	// MakeFunction static factory removed — use the templated
	// `ibByteFunction(long lAddress, const CompileFn& src)` ctor.

	// Factory for the per-execution binding session. Wraps this
	// bytecode's m_listVar (filtered to External/Context entries) in
	// an empty binder; caller fills via SetVar(name, value) and passes
	// (bc, binder) to procUnit::Execute(). Body inline at the bottom
	// of this header — needs ibByteBinder's full definition.
	ibByteBinder CreateBinder(bool delta = true);

	long GetNParams(const long lCodeLine) const {
		auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
			[lCodeLine](const auto& fn) { return lCodeLine == (long)fn; });
		if (iterator != m_listFunc.end())
			return (long)iterator->m_listParam.size();
		return 0;
	}

	bool HasRetVal(const long lCodeLine) const {
		auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
			[lCodeLine](const auto& fn) { return fn.m_bCodeRet && lCodeLine == (long)fn; });
		return iterator != m_listFunc.end();
	}

	// The declared default of a parameter, from this module's constant pool. False for a
	// parameter declared without one — the caller has to supply it. Exported, with FindMethod: a value that
	// carries a module asks them where its template is made (ibValueModuleDataObject, moduleInfo.h).
	BACKEND_API bool GetParamDefValue(const long lCodeLine, const long lParamNum, ibValue& pvarParamDefValue) const;

	// Reverse lookup: find the function whose entry-line equals
	// lCodeLine. Used by Execute on function entry to populate
	// ibRunContext::m_currentFunction so the runtime carries
	// bytecode-side metadata and never reads compile-context.
	// Linear scan — typical module has < 100 funcs, no hot-path
	// concern. nullptr if no function starts here (i.e. lCodeLine
	// is module-body or arbitrary jump target).
	const ibByteFunction* FindFunctionByEntry(long lCodeLine) const {
		auto iterator = std::find_if(m_listFunc.begin(), m_listFunc.end(),
			[lCodeLine](const auto& fn) { return lCodeLine == (long)fn; });
		return iterator != m_listFunc.end() ? &(*iterator) : nullptr;
	}

	// ⭐⭐ A CARET, AS DATA — one place a text position and everything it implies travel together.
	//
	// The editor's question is always the same shape ("I am HERE — what is true here?"), and the
	// answers to it are not independent: the frame decides which locals are visible, the instruction
	// decides what was being written. Passing them as loose arguments is how two callers end up
	// asking with a position and a frame that do not belong to each other.
	//
	// ⚠ IT ADDS NOTHING TO THE BYTECODE. The struct is a query, not a field: every answer is READ
	// from what the compile already emitted, so the base object stays exactly what the runtime
	// executes and what the AOT writer stores. `m_numString` is on every instruction (StampSource)
	// and is an absolute text offset — the same unit the editor measures a caret in.
	struct ibCaretPoint {

		unsigned int m_position = 0;   // IN — the caret, as an offset into the compiled text

		// ⚠ WHICH DECLARATION THE CARET STANDS IN IS NOT ASKED HERE, and the attempt is instructive:
		// it was answered by walking the tape and comparing the caret against the source position on
		// each FUNC / ENDFUNC. That position was never a boundary — StampSource stamps the token the
		// parser was standing on, which after a body is the token AFTER it, and for the last
		// declaration in a module that is the end of the text. The body then claimed to close where
		// the text ends and a caret on the last line read as inside it. The compile knows the answer
		// while it still holds both ends of the span; it says so there (compileCode.h, SetCaret).

		// OUT — the last instruction emitted at or before the caret, as an index into m_listCode.
		// -1 = the caret precedes everything this text emitted (an empty module, a comment header).
		long m_instruction = -1;
	};

	// Fill in what the compile knows about a caret. False = the bytecode is empty, so there is
	// nothing to be said; the point is left as it was.
	BACKEND_API bool FindCaret(ibCaretPoint& point) const;

	// ⭐⭐ THE INSTRUCTION THE COMPILER WROTE FOR THE CARET ITSELF, when it wrote one. -1 = nobody
	// claimed it and the position scan in FindCaret decides.
	//
	// A caret standing on a dot is the one case where the answer is not a matter of looking: the
	// tolerant compile EMITS a step for it (compileCode.cpp, the dangling-dot gate) and knows, at
	// that instant, that this instruction and no other is what was asked about. Everything after it
	// on the tape is the compiler finishing a construct the typist has not finished — the closing
	// `OPER_CTX_END` of an unclosed block, a query's `OPER_LINQ_RESULT`, the loop's
	// `OPER_NEXT_ITER` — and all of them carry the SAME source position, because the parser never
	// moved past the last token it read. Measured 2026-09-08: `foreach (o in Catalogs.Goods) { o.`
	// emitted the dangling step at index 5 and four more instructions at the same offset after it,
	// so a scan for "the last instruction at or before the caret" answered with `OPER_NEXT_ITER`
	// and the caret resolved to nothing. No tie-break over positions can separate those — they are
	// genuinely equal — which is why this is recorded rather than searched for.
	//
	// ⚠ NOT PERSISTED, and it must not be: it belongs to one tolerant compile of one text with one
	// caret in it. A runtime compile never sets it, and Reset() clears it.
	long m_numCaretInstruction = -1;

	// AOT persistence — see byteCodeAOT.cpp. Writes / reads the
	// fields needed to reconstruct a compiled bytecode in a fresh
	// session: identity (m_id, m_version, m_descriptorClsid),
	// header (m_strModuleName, m_lStartModule, m_lVarCount,
	// m_bExpressionOnly), bytecode body (m_listCode), const pool
	// (m_listConst — primitives only), symbol tables (m_listVar,
	// m_listFunc with embedded m_listLocals), and dependency
	// id/version pairs. Live pointers (m_parent, m_dependencies,
	// m_compileModule) are NOT persisted; the cache loader
	// resolves them via a session-level registry.
	//
	// Returns false on I/O error or on format mismatch (magic /
	// format-version). Caller treats false as cache miss and
	// recompiles from source.
	//
	// The format number is kAOTFormatVersion in byteCodeFormat.h. Bump
	// it when the layout or the meaning changes — readers reject
	// another number and fall back to recompile. The cache key
	// carries the same number, so the row is not found either.
	// Exported individually (the struct itself isn't BACKEND_API): the AOT
	// cache API is the public seam tools / tests call across the DLL boundary.
	BACKEND_API bool SerializeAOT(ibWriterMemory& writer) const;
	BACKEND_API bool DeserializeAOT(const ibReaderMemory& reader);

	// ----------------------------------------------------------------
	// Process-wide bytecode registry — keyed by descriptor GUID
	// (m_id). Populated as a code is made or read (ibByteCodeStorage,
	// ibRuntimeModuleDataObject::Compile). Lookup is shared-locked,
	// mutation is unique-locked.
	//
	// ⚠ IT KEEPS NO CODE ALIVE — a weak link: what holds a code is what runs it or reads it. A code that
	// died is not found, and neither is one Reset since (its m_id is no longer the one asked for).
	//
	// Used by ResolveAndVerifyDependencies (below) to walk
	// m_dependencyIds and reach the live target ibByteCode for each
	// dep, then verify the snapshotted m_dependencyVersions still
	// matches the dep's current m_version.
	// ----------------------------------------------------------------
	BACKEND_API static void Register(const ibByteCodeConstPtr& bc);
	BACKEND_API static ibByteCodeConstPtr Find(const ibGuid& descId);

	// Walk m_dependencyIds, look each up via Find, populate
	// m_dependencies with live pointers, and verify
	// m_dependencyVersions[i] == dep->m_version. Returns false on
	// any missing dep or version drift — caller treats this as a
	// stale bytecode (case (c) — cache hit but transitive bytecode
	// graph moved underneath) and recompiles from source.
	bool ResolveAndVerifyDependencies();

	BACKEND_API void Reset();

	// Whose text an instruction of this code is of; an empty one for an instruction of no text.
	BACKEND_API const ibByteSource& GetSource(const ibByteUnit& code) const;
	// …and its number, for the compiler: a source already here answers its own.
	BACKEND_API unsigned short AddSource(const ibByteSource& source);

	//Attributes:

	// Stable identifier for this bytecode. Equals the GUID of the
	// owning module descriptor (catalog/document module, shared
	// module, form module, …). One bytecode per descriptor at any
	// moment in time — recompile replaces the bytecode body but
	// reuses the same `m_id`, so dependents pointing at this ID via
	// their m_dependencyIds keep resolving to the same target. ID
	// is therefore "where to look" — never identifies a particular
	// version.
	//
	// Versioning lives elsewhere: a cache row in sys_bytecode_cache
	// is keyed by `m_id` and carries source_hash + metadata_version
	// + compiler_version + kind_bindings_hash. Mismatch on any of
	// those triggers cache miss → recompile → write a new row
	// under the same key.
	//
	// Why GUID, not name: user renames in Studio (e.g. "Utilities"
	// → "Tools") don't touch the descriptor's GUID, so dependent
	// bytecodes' references stay valid. Same way `metadataReader`
	// already references metadata objects through their own
	// `ibGuid` and survives renames.
	ibGuid m_id;

	// Kind of descriptor this bytecode was compiled for (SharedModule
	// / CatalogObjectModule / FormModule / etc. — one of the
	// `g_meta*CLSID` family). Informational + sanity check rather
	// than a strict invariant:
	//
	//  - On load from cache: verify that a bytecode wired into a
	//    "Form" slot was actually compiled for FormModule kind. If
	//    not, the cache row was deployed against a different shape
	//    of host application — reject and recompile.
	//  - On AOT upgrade: when OES introduces / changes / splits a
	//    descriptor CLSID, old cache rows are detectable here and
	//    can be migrated or rebuilt explicitly.
	//  - For audit / diag: `gfix-bytecode --list` can group
	//    bytecodes by kind. Useful when chasing "why is this
	//    shared-module bytecode 50× larger than typical?".
	//
	// 0 (uninitialised) means "compiled before the field existed" —
	// treated as "any kind" by validators; only opt-in checks fire.
	ibClassId m_descriptorClsid = 0;

	// Per-compile fingerprint. Different from m_id (which is the
	// stable descriptor identity) — m_version changes every time the
	// bytecode is rebuilt (source edit, metadata change, compiler
	// upgrade). Used by dependents to detect "the module I depend
	// on has been recompiled since I was built; my references to its
	// entry points may be stale".
	//
	// Derivation (planned, not yet implemented): SHA-128 of
	//   source_hash || metadata_version || compiler_version ||
	//   kind_bindings_hash. Gives a deterministic fingerprint —
	//   equal source + equal compile environment = equal version.
	//   For now allocated as a fresh random GUID per compile pass;
	//   replacement with the deterministic form is straightforward.
	//
	// Future refinement: split into m_contentVersion (changes on
	// any recompile) and m_exportVersion (changes only on public
	// surface change). Then a dependent only needs to re-resolve
	// when m_exportVersion of a dep moved — internal-only changes
	// don't invalidate dependents. Out of scope for the first cut;
	// single fingerprint is the simpler step, and conservative
	// (more cache misses than strictly needed, but never lets a
	// stale reference through).
	ibGuid m_version;

	ibByteCodeConstPtr m_parent; //Parent bytecode (for checking) — read-only at runtime; a child holds it, never the reverse

	// Dependency list — bytecodes whose EXPORT symbols are visible from
	// this bytecode at compile / eval time. Today populated only by the
	// runtime tree wiring (parent module of current eval/object/form).
	// Tomorrow: a shared module that imports several others contributes
	// each as a separate entry, so a single name lookup can hit
	// multiple module's exports.
	//
	// Semantics:
	//  - Search order: own tables (full visibility) → m_dependencies in
	//    declaration order (export-only) → m_parent chain (legacy
	//    single-chain fallback, also export-only).
	//  - First match wins. Conflicts (same name in two deps) surfaces as
	//    "first listed". Future enhancement: explicit qualification
	//    (`ModuleA.Name`) when ambiguity matters.
	//  - Held: a dependency lives as long as a code that names it (ibByteCodeConstPtr).
	//
	// Persistence note: when bytecode is saved (sys_bytecode_cache /
	// AOT deploy), the dependency edge is stored by the dependency's
	// `m_id`, NOT by name. So a Studio rename of a dependency
	// module is invisible to callers — their cache rows stay valid,
	// resolution at load time finds the renamed dependency by ID.
	// Live in-memory layout below holds resolved pointers for fast
	// lookup; resolution from m_id list happens once, on bytecode
	// load.
	std::vector<ibByteCodeConstPtr> m_dependencies;

	// Persistence-only twin of m_dependencies. Carries the GUIDs of
	// each dependency for serialization / cache storage. Populated
	// in two flows:
	//   - On compile: as each dependency is wired into m_dependencies,
	//     its `m_id` is appended to m_dependencyIds in the same
	//     index. The two vectors stay parallel.
	//   - On load from cache: m_dependencies starts empty; m_dependencyIds
	//     comes from the deserialised blob; a session-level registry
	//     resolves each id → ibByteCode* and populates m_dependencies.
	//     Until resolution, lookup methods see only m_parent.
	//
	// Why a separate vector and not on-demand
	// `std::transform(m_dependencies, &ibByteCode::m_id)`:
	//   1. After load-from-cache, m_dependencies is empty until
	//      resolved; m_dependencyIds is the only source.
	//   2. A dropped / not-yet-loaded dependency is detectable by
	//      "m_dependencyIds[i] non-null but m_dependencies[i] ==
	//      nullptr" — caller can decide to defer / fail / fallback.
	//   3. Stable serialization: writer just serialises the id
	//      vector verbatim, no pointer chasing.
	std::vector<ibGuid> m_dependencyIds;

	// Snapshot of each dependency's m_version at the moment THIS
	// bytecode was compiled. Parallel to m_dependencyIds (same
	// index). At load time, the resolution layer compares the
	// recorded version against the dependency's CURRENT m_version:
	//   match  → A's references to dep are still valid; cache hit.
	//   differ → dep was recompiled since A; A's references may be
	//            stale → A is invalidated and recompiled (cache
	//            miss on A even if A's own source_hash didn't
	//            change).
	// This gives proper transitive cache invalidation through the
	// dependency graph — without it, a recompile of shared-module B
	// wouldn't invalidate any of its caller's bytecodes.
	std::vector<ibGuid> m_dependencyVersions;

	// Wire one dependency atomically — bumps all three parallel
	// vectors in lock step:
	//   m_dependencies     ← dep            (live pointer, fast lookup)
	//   m_dependencyIds    ← dep->m_id      (persisted; rename-stable)
	//   m_dependencyVersions ← dep->m_version (snapshot for drift check)
	// Caller passes a fully-built dep (id + version already set).
	// Does not check for duplicates — caller's responsibility if
	// uniqueness matters in their use case.
	void AddDependency(const ibByteCodeConstPtr& dep) {
		if (dep == nullptr) return;
		m_dependencies.push_back(dep);
		m_dependencyIds.push_back(dep->m_id);
		m_dependencyVersions.push_back(dep->m_version);
	}

	bool m_bCompile = false; //indication of successful compilation

	// Bytecode body is an eval / expression-block, not a real module
	// or function body. Mirror of compile-side ibCompileCode::m_bExpressionOnly,
	// stamped at CompileExpression time so runtime can answer
	// "is this frame eval?" without reaching to compile-context.
	// Used by eval frame-array walk and bDelta detection in
	// procUnit.cpp.
	bool m_bExpressionOnly = false;

	long m_lVarCount = 0; // number of local variables in the module
	long m_lStartModule = 0; // beginning of the module start position
	ibString m_strModuleName;//name of the executable module to which the bytecode belongs

	std::vector <ibByteUnit> m_listCode;//executable code of the module
	std::vector <ibByteSource> m_listSource;//the texts it was compiled of (ibByteUnit::m_numSource)
	std::vector <ibValue> m_listConst;//list of module constants

	// Unified module symbol table — m_kind discriminates {Local,
	// External, Context, ContextProp}. Replaces the historical trio
	// m_listVar / m_listExportVar / m_listContextProp; export filter
	// and context-prop filter happen at read time via m_kind +
	// m_bExport. Storage is a vector — entry name lives on
	// m_strRealName (single source of truth, was the map key
	// historically); iteration order is stable for AOT serialization.
	// ContextProp entries reference their parent Context entry via
	// m_parentRef (index into this vector, populated at compile
	// finalize).
	std::vector<ibByteCodeVarInfo> m_listVar;
	// An eval block's variables a lambda in it references — depth-0 entries, as
	// ibByteFunction::m_listCaptured has them: the block's frame has no function to
	// carry them, and makes them cells when it is built (ibProcUnit::Evaluate). A
	// module leaves it empty: its frame outlives every lambda made in it.
	std::vector<ibParamRunUnit>    m_listCaptured;
	// Unified function table — m_kind discriminates {Local, Export,
	// ContextMethod}. Replaces the historical trio
	// m_listFunc / m_listExportFunc / m_listContextFunc. Storage is a
	// vector — entry name lives on m_strRealName (single source of
	// truth, was the map key historically); iteration order is stable
	// for AOT serialization. Lookup via find_if + kind filter:
	// PrepareNames callsites read kind == Export (user-declared
	// exports) and skip Local (private) and ContextMethod (those
	// belong to the parent binding's value, not the owning module's
	// helper). ContextMethod entries reference their parent Context
	// binding (a variable in m_listVar) via m_parentRef.
	std::vector<ibByteFunction>    m_listFunc;
};

// ⭐⭐ THE SAME BYTECODE, WITH MORE INFORMATION ON IT — not a second kind of bytecode.
//
// Max, 2026-09-08: *"ibByteCode — for the runtime. The extended one — for the compiler, for
// IntelliSense, for LINQ; it inherits from ibByteCode, and it is the extended one the compiler
// drives, while the runtime drives the ordinary bytecode, the one the AOT cache holds."* And: *"it
// must be clear that it is THE SAME one that gets generated — it simply carries extended
// information, and when it goes into the cache it is sliced."*
//
// This is the tape the compiler generates, entire: every instruction, constant and symbol here is
// the one that will run. What the extension adds is what only the COMPILER needs while it reads
// that tape as a tree.
//
// The slice is then not an operation at all — it is the BASE. The runtime, the AOT cache and the
// binder are typed on ibByteCode, so the tree is not merely unused there, it is unreachable; and
// the compiler, the only one who builds it, is the only one who can name it. Nothing has to
// remember to cut anything away, which is the difference between a rule and a habit.
//
// It stays a plain struct with no virtuals: nobody deletes a bytecode through a base pointer (the
// compiler makes its own as what it is, ibCompileCode::m_cByteCode, and a share of it deletes it as
// that), and a copy INTO the base type is exactly the slicing this arrangement is for.
struct ibByteExtCode : ibByteCode {

	// One entry per LINQ query, added when compilation reaches it — a std::deque because the compile
	// scope inside a query holds a POINTER to its entry, and a nested query must not move the one
	// that contains it. It is NOT cleared when compilation ends: the compiler keeps its tree, and
	// IntelliSense — which runs on this side, on this very object — is the reader that still wants
	// it. What the runtime and the cache hold is the BASE, where it does not exist.
	std::deque<ibLinqQuery> m_listLinq;
};

// The same code as the COMPILER holds it — writable, which is what a run is not given (ibByteCodeConstPtr).
using ibByteExtCodePtr = std::shared_ptr<ibByteExtCode>;

// Runtime binding session — slot table for a bytecode's required
// bindings. References the bc's m_listVar (the canonical "must-bind"
// declarations: kind ∈ {External, Context}). Holds a parallel
// std::vector<ibValue*> indexed by m_slotIndex of those entries — the
// same slot the runtime frame reads via OPER_GET. Bytecode is the
// canonical owner; the binder is just per-execution slot fill.
//
// AOT path: manager loads bc from disk (m_listVar already populated
// with kind tags + clsid), constructs a binder against m_listVar,
// fills SetVar()s by name, hands to Execute.
class BACKEND_API ibByteBinder {
public:
	ibByteBinder(const std::vector<ibByteCode::ibByteCodeVarInfo>& vars, bool delta = true);

	// Bind a live value to the named slot. Lookup walks `m_vars`,
	// matches kind ∈ {External, Context} entries by name. Silently
	// no-ops if the name isn't declared (extra bindings allowed; the
	// runtime only reads what bytecode declared).
	void SetVar(const ibString& name, ibValue* value);

	bool                          IsDelta()  const { return m_delta; }
	void                          SetDelta(bool delta) { m_delta = delta; }
	const std::vector<ibValue*>&  GetSlots() const { return m_slots; }

private:
	const std::vector<ibByteCode::ibByteCodeVarInfo>& m_vars;
	bool                                              m_delta;
	// Indexed by ibByteCodeVarInfo::m_slotIndex (= runtime frame slot).
	// Sized to max(m_slotIndex among External/Context entries) + 1, so
	// non-extern positions are unused null entries — pre-flight only
	// reads slots that correspond to External/Context vars.
	std::vector<ibValue*>                             m_slots;
};

inline ibByteBinder ibByteCode::CreateBinder(bool delta) {
	return ibByteBinder(m_listVar, delta);
}

#endif // !_BYTE_CODE_H__
