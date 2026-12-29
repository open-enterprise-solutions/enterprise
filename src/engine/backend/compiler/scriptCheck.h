#ifndef _IB_SCRIPT_CHECK_H_
#define _IB_SCRIPT_CHECK_H_

////////////////////////////////////////////////////////////////////////////
//	Description : ibCheckScript — compile a module text, report, never run
////////////////////////////////////////////////////////////////////////////
//
// COMPILE ONLY. The text goes through the same compiler the studio uses and
// is thrown away: nothing is registered, no module is replaced, the open
// application never learns it happened. An empty answer means it compiles.
//
// WHY IT LIVES HERE. The body used to sit in an anonymous namespace inside
// plugin/pluginHost.cpp, which made the plugin boundary the OWNER of a
// mechanism rather than a window onto one. It has two consumers now — the
// plugin capability (ibPluginScript::Check) and the MCP server in the core —
// and a mechanism with two consumers belongs to its own subsystem, next to the
// compiler whose door it is. The plugin host delegates here and holds nothing.
//
// The answer is ibDiagnostic (backend_diagnostic.h): the failure as DATA —
// module, line, position, code, message — so a caller can navigate to it
// instead of parsing a sentence.
//
////////////////////////////////////////////////////////////////////////////

#include "backend/backend_diagnostic.h"

#include <vector>

// TEXT ON ITS OWN. `moduleName` is what the messages are written against — pass
// the name of the module being edited so a report reads the way the studio's
// would.
//
// ⭐⭐ GIVE IT AN APPLICATION AND IT IS JUDGED IN ONE. Without `metaData` the text
// is compiled with no parent context, so nothing outside the snippet resolves —
// including the platform's own 98 global functions, which made every call to one
// an error: `Message("x")` came back as *"Procedure or function not detected
// (Message)"* while the same text inside a module compiled clean (2026-09-01).
// A checker that flags the built-ins is worse than none.
//
// With it, the compile is parented to the module manager that application
// compiles against — Manager, the metatype collections and the globals — which
// is the same context a real module sees (Max: *"you have to take the session's
// root module; from the session you get the root descriptor"*).
//
// ⚠ IT IS PASSED, NOT REACHED FOR. Several applications can be open at once
// and the active one is not necessarily the caller's.
BACKEND_API std::vector<ibDiagnostic> ibCheckScript(const ibString& text,
	const ibString& moduleName = ibT("module"),
	const class ibMetaData* metaData = nullptr);

// …AN EXPRESSION — a composer parameter's: judged as the value it is meant to be, against the same module manager. It is
// compiled as the body of a function, so a stray assignment does not pass for a statement. A name nobody declares is
// refused too: the language compiles one to a local slot, right for a script that goes on to assign it, wrong for an
// expression, which then reads as an empty value (Max, 2026-08-28: "the expression is not checked here"). Empty means
// it holds; no expression is no error.
//
// It may name the other parameters, written as the query writes them: `GoodsForReport(&From, &To)`.
BACKEND_API std::vector<ibDiagnostic> ibCheckExpression(const ibString& expression,
	const class ibMetaData* metaData);

// SUCH AN EXPRESSION AS A FUNCTION OF THE PARAMETERS IT NAMES, in the order ibQueryLexer::ParamNames gives them and in the
// syntax the session writes: what the check compiles and what a run calls (composition/composeEvaluate.h) are one text.
// `name` empty — the function is a value.
BACKEND_API ibString ibExpressionToFunction(const ibString& expression, const ibString& name = ibEmptyString);

// WHY A SECOND DOOR. The studio's *Syntax control* button does NOT compile a
// bare text: it resolves the module through the application's compile cache
// and compiles it against the metaobject that owns it, so the object's own
// attributes, its parent's context and every cross-module export resolve. A
// check that skips that reports failures the studio would not — and misses
// the ones it would. For a caller writing code into an application (an
// assistant, a build step) the weaker answer is the harmful one: plausible and
// wrong. This door is the button's own road.
enum class ibScriptCheckOutcome {
	Checked,      // the module was compiled; m_diagnostics is the verdict
	Unreachable,  // no compile module for this metaobject — nothing was checked
};

struct ibScriptCheckAnswer {
	ibScriptCheckOutcome      m_outcome = ibScriptCheckOutcome::Unreachable;
	std::vector<ibDiagnostic> m_diagnostics;

	// Clean means CHECKED and clean. "Nothing was checked" is not a pass, and
	// saying so is the whole reason the outcome is carried separately: the
	// studio's own button returns true when it finds no compile module, which
	// is fine for a person watching and wrong for anything acting on the answer.
	bool IsClean() const {
		return m_outcome == ibScriptCheckOutcome::Checked && m_diagnostics.empty();
	}
};

BACKEND_API ibScriptCheckAnswer ibCheckModule(const class ibValueMetaObject* metaObject);

// ⚠ THE THIRD QUESTION — what the compiler UNDERSTOOD about a query rather than what it refused —
// is `ibOutlineScriptQueries`, and it lives in scriptComplete.h. It belongs beside the walk over
// the instructions, because the half worth having is what each bound name OFFERS, and that walk is
// already written there.

#endif // _IB_SCRIPT_CHECK_H_
