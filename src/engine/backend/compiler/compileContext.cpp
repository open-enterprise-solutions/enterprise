#include "compileContext.h"
#include "compileCode.h"

#include "backend/backend_exception.h"   // ibBackendCompileException

////////////////////////////////////////////////////////////////////////
// ibCompileContext ibCompileContext ibCompileContext ibCompileContext//
////////////////////////////////////////////////////////////////////////

/**
* Create a new variable identifier
*/

ibParamUnit ibCompileContext::CreateVariable(long long numArray)
{
	return CreateVariable(ibT("@temp_"), numArray);
}

ibParamUnit ibCompileContext::CreateVariable(const ibString& strPrefix, long long numArray)
{
	if (m_numReturn == RETURN_BLOCK) {
		return m_parentContext->CreateVariable(strPrefix, numArray);
	}

	const ibString& strTempName =
		ibString::Format(strPrefix + ibT("%d"), ++m_numTempVar); //@temp_ - to ensure the uniqueness of the name

	ibParamUnit variable =
		GetVariable(strTempName, false, false, false, true); //we look for a temporary variable only in the local context
	variable.m_numArray = numArray; //DEF_VAR_TEMP_MOVE or DEF_VAR_TEMP_COPY — which of the two temporaries it is

	return variable;
}

/**
* Adds a new variable to the list
* Returns the added variable as a ibParamUnit
*/

ibParamUnit ibCompileContext::AddVariable(const ibString& strVarName,
	const ibClassID& typeVar, bool exportVar, bool contextVar, bool tempVar)
{

	// Dup-check is OWN-scope only — direct find_if on m_listVariable.
	// Going through FindVariable would also hit bytecode-fallback
	// (parent module entries), which is wrong: declaring `Var X` here
	// is allowed even if a parent module exports an X.
	auto existing = std::find_if(m_listVariable.begin(), m_listVariable.end(),
		[&strVarName](const auto& v) { return v && stringUtils::IsSameAs(strVarName, v->m_strRealName); });
	if (existing != m_listVariable.end() && !(*existing)->IsContextProp()) {
		m_compileModule->Refuse(ibScriptError_IdentifierDuplicate, strVarName);
		return ibParamUnit();
	}

	if (m_numReturn == RETURN_BLOCK) {
		// Symmetric to CreateVariable's RETURN_BLOCK branch: delegate to
		// the enclosing fn/module ctx. Block-scope and parent share the
		// runtime frame at execute time anyway (CTX_BEGIN/END are NOPs
		// — slots stay in host frame), so semantically there's nothing
		// to keep separate at compile time either. Both explicit
		// `var x` and implicit `x = expr` end up as plain function /
		// module locals, visible to debugger Locals + eval at any IP.
		// Loses C-style block-scope shadowing — same simplification as
		// VES (no block scope at all). The previous side-channel
		// (m_blockScopeLocals + per-IP m_scopeId / m_blockScopes filter)
		// becomes degenerate / dead but stays in tree for AOT v6
		// stability; subsequent cleanup pass can strip it.
		return m_parentContext->AddVariable(strVarName, typeVar, exportVar, contextVar, tempVar);
	}

	// ⭐ AN ENTRY A CONTEXT BROUGHT (a member of ThisObject) IS TAKEN OVER by the declaration, in its place —
	// PushVariable replaces it there. A slot is numbered by its position, and a context entry's own number is
	// its member index, so its slot is held by nobody; appended instead, the entry would keep the name.
	const unsigned int numVariable = existing != m_listVariable.end()
		? static_cast<unsigned int>(std::distance(m_listVariable.begin(), existing))
		: static_cast<unsigned int>(m_listVariable.size());
	PushVariable(strVarName, ibT(""), numVariable,
		typeVar, exportVar, contextVar, tempVar);

	ibParamUnit variable;

	//determine the number and type of the variable
	variable.m_numArray = 0;
	variable.m_clsid = typeVar;
	variable.m_numIndex = numVariable;


	return variable;
}

/**
* The function returns the variable number by the string name
* Search for the variable definition, starting from the current context to all parent
* If the required variable does not exist, then a new variable definition is created
*/

ibParamUnit ibCompileContext::GetVariable(const ibString& strVarName, bool bFindInParent, bool bCheckError, bool contextVar, bool tempVar)
{
	int numCanUseLocalInParent = m_numFindLocalInParent;

	std::shared_ptr <ibVariable> currentVariable = nullptr;
	if (!FindVariable(strVarName, currentVariable)) {

		int numParent = 0, numContext = 0;
		if (m_numReturn == RETURN_BLOCK)
			numContext++;

		// Bail out on pathological depth — same threshold for every
		// hop (compile-context walk and bc walk).
		auto guardRecursion = [&]() {
			if (numParent > 2 * MAX_OBJECTS_LEVEL)
				ibBackendCompileException::Error(_("Recursive call of modules!"));
		};

		// Closure capture state declared before tryEmit so the lambda
		// can capture by reference. crossedLambda flips to true inside
		// the parent-walk loop once a lambda boundary is crossed (or
		// up front if `this` is itself a lambda body). isLambdaFunction
		// gates the bc walk's topmost-only restriction and the rootCtx
		// fallback for Context bindings.
		bool isLambdaFunction = IsReturnLambda(m_numReturn);
		bool crossedLambda    = isLambdaFunction;

		// ⭐⭐ WHAT EACH LAMBDA TAKES (ibByteFunction::m_listCaptured). The lambdas the walk has crossed, each
		// with the depth of its own frame counted from here: a variable found further out is that much nearer to
		// each of them, and each takes it — the inner one because it reads it, the outer ones because the inner
		// one is made while they run and takes it out of what they took.
		std::vector<std::pair<ibFunction*, long long>> crossedLambdas;
		if (isLambdaFunction && m_functionContext != nullptr)
			crossedLambdas.emplace_back(m_functionContext, 0);

		// Sorted by (depth, slot), each entry once — the frame's own entries come first (ibRunContext::Capture).
		const auto capture = [](std::vector<ibParamRunUnit>& captured, const int depth, const int slot) {
			auto at = captured.begin();
			while (at != captured.end() && (at->m_numArray < depth || (at->m_numArray == depth && at->m_numIndex < slot)))
				++at;
			if (at == captured.end() || at->m_numArray != depth || at->m_numIndex != slot)
				captured.insert(at, ibParamRunUnit{ depth, slot });
		};

		// Visibility check + emit. Depth is the runtime frame index
		// (m_pppArrayList layer); blockReturn switches it to
		// DEF_VAR_TEMP_COPY for through-block reach. Returns true (with
		// `out` filled) only if visibility budget allows.
		//
		// Closure capture bypass: once the walk has crossed at least
		// one lambda boundary (crossedLambda), the
		// numCanUseLocalInParent budget is shunted — a lambda must
		// reach any enclosing function's locals regardless of the
		// "one level up" default. Triple-nested lambdas (inner →
		// outer through middle) decrement past 0 otherwise.
		auto tryEmit = [&](const std::shared_ptr<ibVariable>& cur, int depth, bool blockReturn, ibParamUnit& out) {
			// Public and Protected are both visible up the parent chain (children
			// see them). The difference is the cross-module export registry:
			// Public is in it (application-wide); Protected is NOT.
			// ⭐⭐ AN EXTERNAL NAME IS VISIBLE FROM ANYWHERE — that is what makes it external. Shared
			// modules are bound onto the application root with BindExportVariable (kind=External),
			// and `StockManagement.CheckFreeBalance(…)` inside a document's object module is the
			// ordinary way to call one.
			//
			// 🛑 IT ONLY SURFACED WHEN THE AOT CACHE STARTED WORKING (2026-09-04). With a live
			// compile context on the application root, the name resolved on the FIRST walk — the
			// compile-context chain — which does not ask this question. A cache HIT skips Compile()
			// entirely, so there is no live context and the search falls through to the BYTECODE
			// chain, where the visibility budget is asked about instead. `numCanUseLocalInParent`
			// is a rule about reaching somebody's LOCALS one level up; it was never meant to gate a
			// name that is global by construction, and until the cache worked nothing ever asked it
			// to. Probes: the name was in the parent bytecode ("externs: … StockManagement") and
			// still reported "Var is not found".
			// ⭐ THE LADDER (Max, 2026-09-04): root (code, global vars, contexts) → shared modules,
			// which see the root ENTIRE and register themselves back on it as exports → an object
			// module, which sees the root and everything registered on it and adds its own exports
			// and contexts → a form, adding its own on top. Each step sees its parent WHOLE and
			// builds a lean-to over it.
			//
			// ⭐ THE RULE, SAID AS A RULE: a child sees its parent entire EXCEPT the parent's own
			// locals and privates. Enumerating what MAY pass (Public / Protected / External / …)
			// leaves the list short by whatever nobody thought of that day — which is how
			// `StockManagement` became invisible from a document's object module.
			//
			// ⭐ AND IT IS SAID THAT WAY NOW, 2026-09-05 — what made it sayable was finding the
			// SECOND ROAD. The list was this walk's answer; the bytecode walk
			// (ibByteCode::FindVariable) had its own, `if (v.IsLocal()) return false`, which IS
			// the rule — on that side access is carried by the kind. So one name got two
			// answers depending on which road found it: the list left Context / ContextProp
			// out, so `Catalogs` / `Documents` / `Manager` passed here only on the
			// one-level-up budget while sailing through there. Widening either road alone then
			// moved names between depths on that road only — which is what "fixed one road and
			// broke another" was. Both now ask `IsLocal()`, which is the same question in the
			// same words, and needs no third name to say it.
			if (!(m_numReturn == RETURN_BLOCK || numCanUseLocalInParent > 0 || crossedLambda
			      || !cur->IsLocal()))
				return false;
			out.m_numArray = blockReturn ? static_cast<int>(DEF_VAR_TEMP_COPY) : depth;
			out.m_numIndex = cur->m_numVariable;
			out.m_clsid = cur->m_clsid;
			return true;
		};

		//search in parent contexts (modules)
		if (bFindInParent) {

			// (isLambdaFunction / crossedLambda declared above so that
			// the tryEmit lambda's reference-capture sees a defined
			// variable. Re-stated here for context: lambda boundary
			// detection — `this` is the lambda's own functionContext
			// for top-level lambda body code. Block scopes inside the
			// lambda hit the boundary by walking up to the containing
			// functionContext (RETURN_LAMBDA_*). Closure capture is
			// recorded lazily, when crossedLambda is true at the time of
			// a FindVariable hit.)

			// 1. Compile-context chain (block → function → root of own
			//    ibCompileCode, then up through parent compile-contexts
			//    where they are still live).
			for (ibCompileContext* pCurContext = m_parentContext; pCurContext != nullptr; pCurContext = pCurContext->m_parentContext) {
				numParent++;
				if (pCurContext->m_numReturn == RETURN_BLOCK)
					numContext++;

				// Indented as if it belonged to the `if` above, but it never did — the guard
				// runs on every iteration, which is what a recursion guard has to do.
				guardRecursion();

				if (pCurContext->FindVariable(strVarName, currentVariable)) {
					ibParamUnit variable;
					if (tryEmit(currentVariable, numParent - numContext,
					            pCurContext->m_numReturn == RETURN_BLOCK, variable)) {
						// Closure capture — the variable is taken by every lambda crossed, and the frame it
						// lives in makes it a cell on entry (depth 0): a function's frame, or an eval block's.
						// A module's own variables are not taken: the module's frame outlives every lambda made
						// in it, and a lambda reads them there (ibValueFunction::m_moduleFrame).
						if (crossedLambda && variable.m_numArray >= 0) {
							std::vector<ibParamRunUnit>* const own = pCurContext->m_functionContext != nullptr
								? &pCurContext->m_functionContext->m_listCaptured
								: (m_compileModule->IsExpressionOnly() ? &m_compileModule->m_cByteCode.m_listCaptured : nullptr);
							if (own != nullptr) {
								capture(*own, 0, variable.m_numIndex);
								for (const auto& [lambda, at] : crossedLambdas)
									capture(lambda->m_listCaptured, variable.m_numArray - at, variable.m_numIndex);
							}
						}
						return variable;
					}
				}
				numCanUseLocalInParent--;

				if (IsReturnLambda(pCurContext->m_numReturn)) {
					isLambdaFunction = true;
					crossedLambda    = true;
					if (pCurContext->m_functionContext != nullptr)
						crossedLambdas.emplace_back(pCurContext->m_functionContext, numParent - numContext);
				}
			}

			// 2. Eval host function frame (only when this compile is an
			//    eval expression opened inside a function). Function
			//    frame is its own runtime layer between eval and host's
			//    module body; account for it in numParent so the bc walk
			//    below emits depths shifted by +1.
			//    Source: ibCompileCode::GetEvalHostFunction() — virtual,
			//    returns nullptr for non-eval modules; ibCompileEval
			//    overrides with the host fn captured at ctor time.
			if (auto* hostFn = m_compileModule->GetEvalHostFunction()) {
				const auto& fn = *hostFn;
				auto fIt = std::find_if(fn.m_listLocals.begin(), fn.m_listLocals.end(),
					[&strVarName](const auto& v) { return stringUtils::IsSameAs(strVarName, v.m_strRealName); });
				if (fIt != fn.m_listLocals.end()) {
					ibParamUnit variable;
					variable.m_numArray = (numParent - numContext) + 1;
					variable.m_numIndex = fIt->m_slotIndex;
					// A lambda made in the eval takes it from the host's frame, which was entered long before
					// and makes it a cell when taken (ibRunContext::Capture) — there is nothing to mark there.
					for (const auto& [lambda, at] : crossedLambdas)
						capture(lambda->m_listCaptured, variable.m_numArray - at, variable.m_numIndex);
					return variable;
				}
				numParent++;  // function frame layer occupied even on miss
			}

			// 3. Bytecode parent chain (cross-bc — AOT-loaded ancestors
			//    with no live compile-context, e.g. host module body
			//    while compiling an eval expression). Emitter decides
			//    direct OPER_GET vs OPER_GET_A by foundedVar->m_strContext.
			//    bc.m_parent is constructed genealogically (form →
			//    object → manager → root for catalogs etc.; eval
			//    inherits its host's chain) — foreign bcs never appear,
			//    so scoped bindings (ThisForm / ThisObject) are
			//    reachable iff they live on a real ancestor.
			// Walk start: lambda case includes OWN bc (coderunner-style
			// flat compile where own bc IS the root with no parent
			// chain to walk). Non-lambda case starts at m_parent — own
			// scope was already covered by FindVariable on `this` at
			// the top of GetVariable.
			const ibByteCode* startBc = isLambdaFunction
				? &m_compileModule->m_cByteCode
				: m_compileModule->m_cByteCode.m_parent;
			for (const ibByteCode* pCurByteCode = startBc;
			     pCurByteCode != nullptr; pCurByteCode = pCurByteCode->m_parent) {

				// Lambda discipline: only consult the topmost bc
				// (m_parent == nullptr — root application). Skip
				// every intermediate ancestor — lambda body sees only
				// root-level Context bindings, not its definition site's
				// module-level vars.
				if (isLambdaFunction && pCurByteCode->m_parent != nullptr)
					continue;

				numParent++;
				guardRecursion();

				if (pCurByteCode->FindVariable(strVarName, currentVariable)) {
					ibParamUnit variable;
					if (tryEmit(currentVariable, numParent - numContext, /*blockReturn=*/false, variable))
						return variable;
				}

				numCanUseLocalInParent--;
			}
			// Lambda final fallback: m_rootContext for Context bindings
			// (Catalogs / Documents / Manager / system functions / host-
			// injected like coderunner's ValueOutput). They land in
			// m_rootContext->m_listVariable via AddContextVariable —
			// CompileContext layer, not bc layer — so the bc walk above
			// can't see them. Filter to m_bContext == true so user
			// module-level vars in rootCtx (coderunner sandbox case
			// where module-level declarations land directly in root)
			// stay invisible. Depth 1 matches the runtime shim's
			// m_pppArrayList[1] — root frame.
			if (isLambdaFunction && bFindInParent) {
				ibCompileContext* rootCtx = m_compileModule
					? m_compileModule->GetContext() : nullptr;
				if (rootCtx != nullptr && rootCtx != this) {
					std::shared_ptr<ibVariable> rootVar = nullptr;
					if (rootCtx->FindVariable(strVarName, rootVar)
						&& rootVar && rootVar->IsContextRelated())
					{
						ibParamUnit variable;
						variable.m_numArray = 1;
						variable.m_numIndex = rootVar->m_numVariable;
						variable.m_clsid  = rootVar->m_clsid;
						currentVariable = rootVar;
						return variable;
					}
				}
			}
		}

		if (bCheckError) {
			m_compileModule->Refuse(ibScriptError_VarNotFound, strVarName); //display an error message
			return ibParamUnit();
		}

		// there was no variable declaration yet - add. AddVariable
		// itself delegates RETURN_BLOCK -> parent (mirroring CreateVariable),
		// so implicit `name = expr` inside `{ }` lands in the enclosing
		// fn/module ctx automatically — no walk-target gymnastics here.
		return AddVariable(strVarName, 0, contextVar, contextVar, tempVar);
	}

	ibASSERT(currentVariable);

	ibParamUnit variable;

	// FindVariable here is own-scope only (no bytecode fallback) —
	// reaching this branch means the variable lives in this very
	// compile-context's m_listVariable, so m_numArray=0 is correct.
	// Cross-frame resolution (host function param / parent module
	// binding) goes through GetVariable's bytecode fallback below
	// where found.depth is preserved on ibParamUnit::m_numArray.
	if (m_numReturn == RETURN_BLOCK)
		variable.m_numArray = DEF_VAR_TEMP_COPY;
	else
		variable.m_numArray = 0;

	variable.m_numIndex = currentVariable->m_numVariable;
	variable.m_clsid = currentVariable->m_clsid;

	return variable;
}

void ibCompileContext::PushVariable(const ibString& strVarName, const ibString& strContextVar, unsigned int numVariable,
	const ibClassID& typeVar, bool exportVar, bool contextVar, bool tempVar)
{
	// Entries are keyed by m_strRealName via case-insensitive find_if (no
	// upper-normalization). Renderers (debugger / PrepareNames) show the
	// user's source casing.
	std::shared_ptr<ibVariable> currentVariable(new ibVariable(strVarName));

	currentVariable->m_strRealName = strVarName;
	// Kind from the declaration shape: a prop of a binding (strContextVar set)
	// is ContextProp; a self-ref binding is Context; an exported name is Export;
	// otherwise a plain Local. PrepareModuleData Pass 1 overrides Export→External
	// for externs; CompileDeclaration's access stamp overrides →Protected.
	currentVariable->m_kind =
		  !strContextVar.IsEmpty() ? ibVarKind::ContextProp
		: contextVar               ? ibVarKind::Context
		: exportVar                ? ibVarKind::Export
		                           : ibVarKind::Local;
	// m_access stays in lock-step with the export flag for the parent-chain
	// visibility gate: every exported var — user Public AND system extern /
	// context bindings — reads as Public. Protected is stamped separately by
	// CompileDeclaration after the variable is created.
	currentVariable->m_access = exportVar ? ACCESS_PUBLIC : ACCESS_PRIVATE;

	currentVariable->m_strContext = strContextVar;  //variable for which the attribute is called

	currentVariable->m_bTempVar = tempVar;
	currentVariable->m_clsid = typeVar;
	currentVariable->m_numVariable = numVariable;
	// Stamp the scope-nesting depth at the call site. Runtime
	// debugger Locals filter compares this against an ibRunContext-side
	// counter pushed by OPER_CTX_BEGIN / popped by OPER_CTX_END.
	// 0 = fn-frame / module-body (no enclosing `{ }` open at decl time).
	currentVariable->m_scopeDepth = m_compileModule
		? m_compileModule->m_compileScopeDepth
		: 0;

	// Vector storage with map-like upsert semantics: replace an existing
	// same-named entry (was insert_or_assign's last-wins), else append.
	auto itVar = std::find_if(m_listVariable.begin(), m_listVariable.end(),
		[&](const auto& v) { return v && stringUtils::IsSameAs(currentVariable->m_strRealName, v->m_strRealName); });
	if (itVar != m_listVariable.end())
		*itVar = std::move(currentVariable);
	else
		m_listVariable.push_back(std::move(currentVariable));
}

void ibCompileContext::PushFunction(const ibString& strFuncName, const ibString& strContextVar, const ibString& strShortDescription, unsigned int numFunction, bool hasRetVal, int argCount)
{
	// No compile-context here. A context method has no body to compile, so the only thing the
	// (name, context) ctor would do is wire the back-pointer on a context nobody then keeps:
	// ibFunction stopped owning contexts (see its ctor comment), this call site never stored
	// the pointer, and CreateContext hands out a raw one. The result was one 116-byte context
	// leaked per registered context method, per compile — and PrepareModuleData registers the
	// whole system API, so closing an editor (SyntaxControl recompiles) leaked another set.
	std::shared_ptr<ibCompileContext::ibFunction> contextFunction(new ibFunction(strFuncName));

	contextFunction->m_nStart = numFunction;
	contextFunction->m_kind = ibFnKind::ContextMethod;
	// m_bCodeRet defaults false and context methods have no compile finalize to run
	// IsReturnFunction(m_numReturn) — set it straight from hasRetVal, otherwise every built-in
	// function (TrimAll, Left, Right, ...) resolves as a procedure and using its result throws
	// ibScriptError_UseProcedureAsFunction.
	contextFunction->m_bCodeRet = hasRetVal;

	contextFunction->m_strContext = strContextVar; //variable for which the attribute is called

	// A negative declared arity means "as many as it is given" — the registration
	// convention the runtime already honours (procUnit.cpp sizes such a frame by
	// MAX_STATIC_VAR, "arity unknown"). Carry it across; without this the loop
	// below simply builds an empty list and the caller's first argument reads as
	// one too many.
	contextFunction->m_valueVariadic = (argCount < 0);

	if (argCount > 0) contextFunction->m_listParam.reserve(argCount);

	for (long arg = 0; arg < argCount; arg++) {
		ibFunction::ibParamVariable contextVariable;
		contextVariable.m_puValue.m_numArray = DEF_VAR_DEFAULT;
		contextVariable.m_puValue.m_numIndex = DEF_VAR_DEFAULT;
		contextFunction->m_listParam.emplace_back(std::move(contextVariable));
	}

	contextFunction->m_strRealName = strFuncName;
	contextFunction->m_strShortDescription = strShortDescription;

	// Vector storage with map-like upsert semantics (see PushVariable).
	auto itFunc = std::find_if(m_listFunction.begin(), m_listFunction.end(),
		[&](const auto& f) { return f && stringUtils::IsSameAs(contextFunction->m_strRealName, f->m_strRealName); });
	if (itFunc != m_listFunction.end())
		*itFunc = std::move(contextFunction);
	else
		m_listFunction.push_back(std::move(contextFunction));
}

/**
 * Search for a variable in a hash array
 * Returns true - if the variable is found
 */

bool ibCompileContext::FindVariable(const ibString& strVarName, std::shared_ptr<ibVariable>& foundedVar, bool contextVar)
{
	auto it = std::find_if(m_listVariable.begin(), m_listVariable.end(),
		[strVarName](const auto& v) {return v && stringUtils::IsSameAs(strVarName, v->m_strRealName); });

	if (contextVar) {

		if (it != m_listVariable.end()) {
			foundedVar = *it;
			return (*it)->IsContextRelated();
		}

		if (m_parentContext && m_parentContext->FindVariable(strVarName, foundedVar, contextVar))
			return true;

		// Reached the top compile-context. Drop down to the parent
		// BYTECODE chain and walk it looking for a context-related
		// entry. Single-hop wouldn't be enough — there may be an
		// intermediate bc (form bc, object bc) between the eval and
		// the root shared module that holds the bindings. First match
		// in any ancestor wins; emitter (compileCode.cpp) checks
		// foundedVar->m_strContext to decide direct vs OPER_GET_A.
		if (m_parentContext == nullptr) {
			for (const ibByteCode* bc = m_compileModule->m_cByteCode.m_parent; bc != nullptr; bc = bc->m_parent) {
				if (bc->FindVariable(strVarName, foundedVar)) {
					return foundedVar->IsContextRelated();
				}
			}
		}

		foundedVar = nullptr;
		return false;
	}
	else if (it != m_listVariable.end()) {
		foundedVar = *it;
		return true;
	}

	if (m_parentContext != nullptr) {
	} else {
	}

	foundedVar = nullptr;
	return false;
}

/**
 * Search for a variable in a hash array
 * Returns true - if the variable is found
 */

bool ibCompileContext::FindFunction(const ibString& strFuncName, std::shared_ptr<ibFunction>& foundedFunc, bool contextVar)
{
	auto it = std::find_if(m_listFunction.begin(), m_listFunction.end(),
		[strFuncName](const auto& f) { return f && stringUtils::IsSameAs(strFuncName, f->m_strRealName); });

	if (contextVar) {
		if (it != m_listFunction.end() && *it) {
			foundedFunc = *it;
			return (*it)->IsContextMethod();
		}

		if (m_parentContext && m_parentContext->FindFunction(strFuncName, foundedFunc, contextVar))
			return true;

		// Reached the top compile-context. Drop down to the parent
		// BYTECODE chain — symmetric with FindVariable's fallback.
		// Emitter (compileCode.cpp) decides direct OPER_CALL vs
		// OPER_CALL_METHOD based on foundedFunc->m_strContext.
		if (m_parentContext == nullptr) {
			for (const ibByteCode* bc = m_compileModule->m_cByteCode.m_parent; bc != nullptr; bc = bc->m_parent) {
				if (bc->FindFunction(strFuncName, foundedFunc)) {
					return foundedFunc->IsContextRelated();
				}
			}
		}

		foundedFunc = nullptr;
		return false;
	}
	else if (it != m_listFunction.end() && *it) {
		foundedFunc = *it;
		return true;
	}

	foundedFunc = nullptr;
	return false;
}

long ibCompileContext::GetFrameDepth() const
{
	long depth = 0;
	for (const ibCompileContext* at = this; at != nullptr && at != m_compileModule->GetContext(); at = at->m_parentContext)
		if (at->m_numReturn != RETURN_BLOCK)
			depth++;
	return depth;
}

/**
 * Linking GOTO statements to labels
 */
void ibCompileContext::CreateLabels()
{
	ibASSERT(m_compileModule != nullptr);
	for (unsigned int i = 0; i < m_listLabel.size(); i++) {

		const ibString& strName = m_listLabel[i]->m_strName;
		const int oldLine = m_listLabel[i]->m_numLine;

		// PRESENCE, NOT VALUE. Zero was doing two jobs here: it is a legitimate
		// address (a label as the FIRST statement of a body registers
		// `m_listCode.size() - 1`, which is 0 right after the frame opcode) and it
		// was also the "not declared" answer, because operator[] default-builds a
		// zero for a key nobody put there. So a label at the top of a procedure
		// was never found — `Goto ~again` reported "Label not defined" about a
		// label defined two lines above it, and the report blamed the jump.
		//
		// find() also stops the lookup from INSERTING the missing key, which is
		// what operator[] did on every unresolved use.
		const auto itLabel = m_listLabelDef.find(strName);
		if (itLabel == m_listLabelDef.end()) {
			m_compileModule->m_numCurrentCompile = m_listLabel[i]->m_numError;
			m_compileModule->Refuse(ibScriptError_LabelDefine, strName); // the label was never declared
			continue;
		}

		const unsigned int currLine = itLabel->second;

		// write the address of the label:
		m_compileModule->m_cByteCode.m_listCode[oldLine].m_param1.m_numIndex = currLine + 1;
	}
};