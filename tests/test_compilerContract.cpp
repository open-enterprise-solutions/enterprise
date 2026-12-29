// =============================================================================
// OES Enterprise — the bytecode emission CONTRACT
//
// Step 0 of the compiler AST arc (docs/private/compiler-ast-arc.md §3e). This suite
// does not test that the compiler is CORRECT; test_compiler.cpp does that. It
// tests that emission does not CHANGE.
//
// The arc splits `Compile*` into `Parse*` (build a node) and `Emit*` (walk it),
// one construct at a time. The whole plan rests on a single falsifiable claim:
// both paths must produce the SAME ibByteCode. This file is what makes that
// claim checkable — a corpus of sources across the language surface, each
// rendered to a canonical text form and digested. A refactor that alters one
// opcode, one operand, one table entry or one line stamp fails here, naming the
// construct that moved.
//
// The rendering is deliberately WIDER than the interpreter reads: it includes
// m_numLine, because the debugger's breakpoints ride on it and a tree-driven
// emitter is exactly the kind of change that silently drops line stamps
// (docs/private/compiler-ast-arc.md §5).
//
// UPDATING A DIGEST. When a change is intended, the failure prints the full
// disassembly and the ready-to-paste literal. Paste it — but only after reading
// the diff and being able to say why emission moved. A digest updated without
// that reading turns this suite into a rubber stamp.
//
// RE-BASELINED 2026-08-10, and here is the reading that justifies it. The arc
// was reverted; these digests had been recorded against ITS emitter. All
// sixteen differed at once, which is the signature of a change in the module
// HEADER rather than in any construct: the rendering carries `start=`
// (m_lStartModule), and the two emitters disagree about it by design — the tree
// emitter pointed the start past the callables, while this one leaves it at 0
// and skips each OPER_FUNC…OPER_ENDFUNC block during the module-init walk
// (procUnit.cpp, the OPER_FUNC case). One global difference, sixteen failures.
//
// From here the suite guards THIS emitter: the next digest that moves is a real
// change in codegen, and the first candidate to suspect is the assignment fold
// in CompileBlock, which was given a destination check the same day.
//
// AND ONCE IT CAUGHT A DESIGN, not a bug (2026-09-04). The `Cached` modifier
// first landed as a call opcode, which renumbered every opcode after it and
// moved all sixteen digests at once. They were re-baselined — and then the
// design changed: the modifier belongs at the callee's ENTRY, where every road
// into a body arrives, not at a caller the emitter happens to see. The opcode
// went away, the numbering came back, and these values are the originals again.
// The suite had faithfully reported a global change; the right answer was to
// stop making it.
//
// RE-BASELINED AGAIN 2026-09-09, and this time the global change had to happen.
// All sixteen moved at once — the same signature as both episodes above — and
// the cause is the same shape with a different verdict: eight LINQ opcodes were
// added to the instruction set (OPER_LINQ_NARROW … OPER_LINQ_FIELD), and they
// went in BEFORE `OPER_END`, so `OPER_END` shifted from 74 to 82. It ends every
// module, so every digest here carries it.
//
// ⭐⭐ AND IT COULD NOT HAVE GONE ANYWHERE ELSE. `OPER_END` is not merely the last
// opcode, it is the COUNT the typed-opcode space is measured from —
// `#define TYPE_DELTA1 (1 * (OPER_END + 1))` (codeDef.h) — so an opcode added
// after it would be indistinguishable from a typed variant of an existing one.
// Unlike the `Cached` episode, there is nothing to move and nothing to undo.
//
// The AOT format version carries the consequence for stored blobs, and this is
// the third time it has: byteCodeAOT.cpp records the same shift at v9 (+1) and
// v13 (+6), and now v28. A v27 blob holds raw m_numOper values that mean
// different opcodes today, which is exactly what a format version is for.
//
// AND TWO OF THEM MOVED AGAIN 2026-09-09 — `ForeachLoop` and `MethodCallChain`,
// the two sources here that contain a `New`. `OPER_NEW` now carries the CLASS ID
// in `m_param3.m_numIndex`, decided at compile time, instead of leaving the
// runtime to resolve the class name out of the const pool on every execution.
// EXACTLY TWO, and that is the reading that justifies pasting: an operand that
// changed for one construct moves the digests of the sources using it and no
// others. Sixteen at once would have meant something global again. (AOT v29.)
//
// AND FOUR MOVED 2026-09-28 — `FunctionsAndForwardReference`, `LambdaWithCapture`,
// `LambdaWithoutCapture`, `MethodStyleLinqPipeline`. `OPER_FUNC` now carries its
// function's index into `m_listFunc` in `m_param4.m_numIndex`, so a call reaches the
// function by index instead of walking the list for the entry line. The reading: the
// four are exactly the sources with a named function at an index other than 0 — the
// rest render `p4(0,0)` as before — and each new digest, taken again with every
// OPER_FUNC's p4 set back to zero, is the old one: nothing else moved. No AOT version
// for it: an older blob has 0 there, which the runtime checks against the entry line
// and walks past when it is not this function.
//
// AND ALL SIXTEEN MOVED 2026-10-09. `OPER_ITER` left the opcode list. It sat between
// `OPER_INVERT` and `OPER_GT`, so every opcode from `OPER_GT` through `OPER_END` — and
// `TYPE_DELTA`, which is measured from `OPER_END` — shifted by one. The rendering
// prints those numbers, and `OPER_END` closes every module here, so every digest
// moved and none of the instruction sequences did. Opcodes at or before `OPER_INVERT`
// kept their numbers (the `op=1` / `op=8` / `op=9` / `op=14` rows in the failures).
// The AOT format version moved with them (byteCodeAOT.cpp, 35 → 36): a stored blob
// holds the old numbers and would dispatch the wrong handler.
//
// AND ALL SIXTEEN MOVED 2026-11-03 (#644). An expression's temporary is an operand
// kind of its own now — `DEF_VAR_TEMP_MOVE` (-4), which an assignment takes by move,
// beside `DEF_VAR_TEMP_COPY` (-3), the cells the compiler keeps for itself
// (compileContext.h) — so an operand that named one renders `(-4,n)` where it rendered
// `(-3,n)`. Every source here has an expression, so every digest moved; the failures
// were read on macOS, the first job to run them. A function's line also says
// `captured=` (the variables a lambda names) where it said `heap=`.
//
// AND ALL SIXTEEN MOVED 2026-11-19 — the 2026-10-09 shape the other way round. `OPER_LINQ_WINDOW`
// (skip / take written after orderby) went in after `OPER_LINQ_KEEP`, before `OPER_END`, so every
// opcode from it through `OPER_END` — which closes every module here — and `TYPE_DELTA` shifted by
// one. Nothing in the sources emits it; the instruction sequences are the same. The AOT format
// moved with it (byteCodeAOT.cpp, 38 → 39). The new digests were read off the Linux Debug job.
//
// AND ALL SIXTEEN MOVED 2026-11-27 — the same shape again. `OPER_LINQ_LOCK` (a block's `lock`) went in
// before `OPER_END`, so `OPER_END` and `TYPE_DELTA` shifted by one; nothing here emits it, and the
// instruction sequences are the same. The AOT format moved with it (byteCodeFormat.h, 39 → 40). The
// new digests were read off the Linux Debug job and agree with macOS and Linux ASan.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <cstdint>
#include <vector>

#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/compileContext.h"   // CODE_VES / CODE_CES
#include "core/compiler/codeDef.h"
#include "backend/compiler/byteCode.h"
#include "backend/compiler/value.h"

// The code style is process-global and defaults to CODE_CES; every source here
// is VES, same as the rest of this binary. test_compiler.cpp installs a global
// environment that forces CODE_VES for the whole process — this suite relies on
// it, and asserts the style below so a change there fails loudly rather than by
// mysteriously not parsing.

namespace {

// --- canonical rendering ----------------------------------------------------
//
// Deterministic text, no pointers and no addresses. Anything that could vary
// between two runs of the same binary would make the digest useless, so the
// only inputs are the compiler's own integers, enums and names.

void RenderParam(ibString& out, const wxChar* tag, const ibParamRunUnit& p)
{
	out << tag << wxT("(") << p.m_numArray << wxT(",") << p.m_numIndex << wxT(")");
}

ibString RenderConst(const ibValue& v)
{
	// Type tag first, so a constant that changes TYPE is caught even when its
	// printed form happens to match (the empty string and an empty value both
	// render as nothing).
	ibString out;
	out << wxT("t") << (int)v.GetType();
	switch (v.GetType()) {
	case ibValueTypes::TYPE_BOOLEAN:
		out << wxT(":") << (v.GetBoolean() ? wxT("true") : wxT("false"));
		break;
	case ibValueTypes::TYPE_NUMBER:
		// The number's own digits, not how it is shown: since 2026-11-25 a number shows in digit groups, and a
		// class id in the pool (`New Array`, a typed declaration) is long enough to get them — four digests moved
		// with no opcode moving, so the rendering went back to the digits and the digests stayed.
		out << wxT(":") << v.GetNumber().ToString();
		break;
	case ibValueTypes::TYPE_STRING:
	case ibValueTypes::TYPE_DATE:
		out << wxT(":") << v.GetString();
		break;
	default:
		break;   // objects / references have no stable printed form; the tag is enough
	}
	return out;
}

ibString RenderByteCode(const ibByteCode& bc)
{
	ibString out;

	out << wxT("module=")   << bc.m_strModuleName
	    << wxT(" vars=")    << bc.m_lVarCount
	    << wxT(" start=")   << bc.m_lStartModule
	    << wxT(" compiled=")<< (bc.m_bCompile ? 1 : 0) << wxT("\n");

	out << wxT("code ") << (long)bc.m_listCode.size() << wxT("\n");
	for (size_t i = 0; i < bc.m_listCode.size(); i++) {
		const ibByteUnit& u = bc.m_listCode[i];
		out << wxT("  ") << (long)i
		    << wxT(" op=")   << u.m_numOper
		    << wxT(" line=") << u.m_numLine;      // breakpoints ride on this
		RenderParam(out, wxT(" p1"), u.m_param1);
		RenderParam(out, wxT(" p2"), u.m_param2);
		RenderParam(out, wxT(" p3"), u.m_param3);
		RenderParam(out, wxT(" p4"), u.m_param4);
		if (const ibString& module = bc.GetSource(u).m_strModuleName; !module.IsEmpty()) out << wxT(" mod=") << module;
		out << wxT("\n");
	}

	out << wxT("const ") << (long)bc.m_listConst.size() << wxT("\n");
	for (size_t i = 0; i < bc.m_listConst.size(); i++)
		out << wxT("  ") << (long)i << wxT(" ") << RenderConst(bc.m_listConst[i]) << wxT("\n");

	out << wxT("vars ") << (long)bc.m_listVar.size() << wxT("\n");
	for (size_t i = 0; i < bc.m_listVar.size(); i++) {
		const auto& v = bc.m_listVar[i];
		out << wxT("  ") << (long)i
		    << wxT(" kind=")   << (int)v.m_kind
		    << wxT(" name=")   << v.m_strRealName
		    << wxT(" slot=")   << v.m_slotIndex   // frame slot — step 1 moves the allocation
		    << wxT(" clsid=")  << (wxLongLong_t)v.m_clsid
		    << wxT(" parent=") << v.m_parentRef
		    << wxT(" depth=")  << v.m_scopeDepth
		    << wxT("\n");
	}

	out << wxT("func ") << (long)bc.m_listFunc.size() << wxT("\n");
	for (size_t i = 0; i < bc.m_listFunc.size(); i++) {
		const auto& f = bc.m_listFunc[i];
		out << wxT("  ") << (long)i
		    << wxT(" kind=")   << (int)f.m_kind
		    << wxT(" entry=")  << f.m_lCodeLine
		    << wxT(" ret=")    << (f.m_bCodeRet ? 1 : 0)
		    << wxT(" vars=")   << f.m_lVarCount
		    << wxT(" captured=") << (long)f.m_listCaptured.size()
		    << wxT(" params=") << (long)f.m_listParam.size()
		    << wxT(" locals=") << (long)f.m_listLocals.size()
		    << wxT("\n");
	}

	return out;
}

// FNV-1a over the UTF-8 bytes of the rendering. Not cryptography — a compact
// name for a text, so the expected value fits on one line.
uint64_t Digest(const ibString& text)
{
	const std::string utf8 = text.utf8_str();
	uint64_t h = 1469598103934665603ULL;
	for (size_t i = 0; i < utf8.length(); i++) {
		h ^= (uint64_t)(unsigned char)utf8.data()[i];
		h *= 1099511628211ULL;
	}
	return h;
}

// --- the gate ---------------------------------------------------------------

// A digest of 0 means "not recorded yet": the check fails and prints the
// literal to paste. Same path serves a new corpus entry and an intended change,
// so there is one workflow instead of two.
constexpr uint64_t kUnrecorded = 0;

void ExpectEmission(const wxChar* name, const ibString& src, uint64_t expected)
{
	ASSERT_EQ(ibCompileCode::GetCodeStyle(), CODE_VES)
		<< "this suite's sources are VES; the global style environment did not run";

	ibCompileCode cc(wxT("contract"), wxT("memory"), false);

	// The compiler knows WHY it refused; throwing that away costs a manual re-run
	// per red line. Keep the message and put it in the report.
	bool     compiled = false;
	ibString strWhy;
	try {
		compiled = cc.Compile(src);
		if (!compiled)
			strWhy = wxT("Compile() returned false without raising");
	} catch (const ibBackendException& err) {
		strWhy = err.GetErrorDescription();
	} catch (...) {
		strWhy = wxT("unknown exception");
	}
	ASSERT_TRUE(compiled) << name << ": source failed to compile — fix the corpus entry, "
	                                 "it is meant to be valid. " << strWhy.ToStdString();

	const ibString rendered = RenderByteCode(*cc.m_cByteCode);
	const uint64_t actual   = Digest(rendered);

	if (actual == expected)
		return;

	// One failure message carrying everything needed to decide: what moved, and
	// the line to paste once the move is understood and wanted.
	ADD_FAILURE()
		<< (expected == kUnrecorded
		        ? "emission not recorded yet for "
		        : "EMISSION CHANGED for ")
		<< name << "\n"
		<< "  expected digest: " << expected << "\n"
		<< "  actual   digest: " << actual   << "ULL\n"
		<< "  paste:           " << actual   << "ULL\n"
		<< "--- actual emission ---\n"
		<< rendered.ToStdString();
}

// --- the corpus -------------------------------------------------------------
//
// ✅ RE-READ AND RE-PASTED 2026-08-09, after the tree. Two signatures account for
// every row, and both were checked in the disassembly before any literal moved:
//
//   * the FUSION — `i = i + 1` is `ADD p1(0,1) p2(0,1) p3(const)`, one opcode
//     writing the variable itself, no temp and no LET after it. `s = s + "b"`
//     lands with p1 == p2, which is what lets the runtime append in place.
//   * the REAL ARGUMENT COUNT — a call carries what the caller WROTE in m_param4
//     beside what the callee declares in m_param3: `arr.Add(1)` reads
//     `p3(1,2) p4(0,1)`, `arr.Count()` reads `p3(0,2) p4(0,0)`.
//
// A row that fails from here on is a genuine move again. Do not paste one
// without reading its disassembly — sixteen unread red digests taught the suite
// to be ignored for a whole arc, which is the failure mode this file has.
//
// (Historical note: they predated the tree and were expected to fail on the
// first run against it. That is what this suite is FOR: emission moved from
// a reader-and-emitter fused in one pass to a walk of the tree, and the shapes
// that moved with it are exactly the ones worth looking at one by one —
//
//   * temporaries are allocated in a different order, so slot indices shift;
//   * a write goes to its target (OPER_SET_A / SET_ARRAY where a GET + LET pair
//     used to stand);
//   * a query block is pipeline calls, not an inline foreach with an array;
//   * the `shortLet` fusion survives the move but stops being a peephole: the
//     destination travels DOWN into the emitter, so `x = a + b` is one ADD into
//     `x` because it was emitted that way, not because a pass looked back and
//     rewrote it.
//
// The rule for updating a line is unchanged and is the whole point: read the
// printed emission, decide the move is INTENDED, then paste the new digest. A
// digest updated without reading what changed buys nothing.
//
// Chosen from what the arc will actually touch, not from what reads nicely.
// Expressions first (step 1 rewrites exactly these), then the constructs whose
// emission has hidden structure: the compound-assignment peephole, loops with
// several exits, forward references, lambdas and LINQ.)

struct Case {
	const wxChar* name;
	const wxChar* src;
	uint64_t      digest;
};

} // namespace

// ===========================================================================
// Expressions — step 1 rewrites every one of these
// ===========================================================================

TEST(CompilerContract, ArithmeticPrecedence) {
	ExpectEmission(wxT("ArithmeticPrecedence"),
		wxT("var a; var b; var c;\n")
		wxT("a = 1 + 2 * 3 - 4 / 2;\n")
		wxT("b = (1 + 2) * (3 - 4);\n")
		wxT("c = 10 % 3 + a * b;\n"),
		9644914111335416182ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, UnaryAndNot) {
	ExpectEmission(wxT("UnaryAndNot"),
		wxT("var a; var b;\n")
		wxT("a = -5;\n")
		wxT("b = 2 * -a;\n")
		wxT("b = Not (a > b);\n"),
		11069126343723141470ULL);   // 2026-11-14: a class id is a constant, SET_TYPE names it by its index (format 38)
}

TEST(CompilerContract, ComparisonAndLogical) {
	ExpectEmission(wxT("ComparisonAndLogical"),
		wxT("var a; var b; var r;\n")
		wxT("a = 1; b = 2;\n")
		wxT("r = a < b And b > 0 Or a = b;\n")
		wxT("r = a <> b;\n")
		wxT("r = a <= b And a >= b;\n"),
		13633338252473282962ULL);   // 2026-10-10: and/or short-circuit. `a < b And b > 0 Or a = b`
		                           // is (a<b) and (b>0), then or (a=b). Each logical op still ends in one
		                           // OPER_AND/OPER_OR. A false AND jumps over `b > 0` (that IF carries
		                           // p4(-1,1), so a SQL NULL left does not skip). A true OR jumps over `a = b`.
}

// `x = a op b` emits ONE opcode writing `x`, not an opcode into a temp and a LET
// copying it out (compiler-pipeline.md §3.1). It has died silently twice — once
// to a macro-precedence bug, once to the reader rewrite — because a peephole
// that matches nothing looks exactly like a peephole that has nothing to match.
// This pins the fused shape, which is the only thing that catches either death.
TEST(CompilerContract, CompoundAssignmentFusion) {
	ExpectEmission(wxT("CompoundAssignmentFusion"),
		wxT("var s; var i;\n")
		wxT("i = 0;\n")
		wxT("i = i + 1;\n")
		wxT("i = i * 2;\n")
		wxT("s = \"a\";\n")
		wxT("s = s + \"b\";\n"),
		5542316553048433144ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, NestedExpressionTemporaries) {
	ExpectEmission(wxT("NestedExpressionTemporaries"),
		wxT("var a; var b; var c; var d; var r;\n")
		wxT("a = 1; b = 2; c = 3; d = 4;\n")
		wxT("r = (a + b) * (c - d) + (a * c) / (b + 1);\n"),
		10860593354592001747ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

// ===========================================================================
// Control flow — the loop-exit tables live here (compileContext.h
// FinishLoopList), and TWO exits of a kind is the case that was broken.
// ===========================================================================

TEST(CompilerContract, IfElseIfElse) {
	ExpectEmission(wxT("IfElseIfElse"),
		wxT("var a; var r;\n")
		wxT("a = 1;\n")
		wxT("If a > 2 Then\n")
		wxT("  r = 1;\n")
		wxT("ElseIf a > 1 Then\n")
		wxT("  r = 2;\n")
		wxT("Else\n")
		wxT("  r = 3;\n")
		wxT("EndIf;\n"),
		// 🛑 MOVED 2026-09-05, AND THE OLD NUMBER WAS PINNING A DEFECT. CompileIf tracked the last
		// IF line in a counter initialised to 0 — and zero is a VALID instruction address, not a
		// sentinel — so the write after an `else` patched INSTRUCTION 0's operand with the length
		// of the bytecode. Instruction 0 here is `var a`, and it carried that length in every
		// compile with an else in it.
		//
		// ⭐ WHICH IS WHAT A GOLDEN DIGEST IS FOR AND ALSO ITS LIMIT: it knows changed from
		// unchanged and nothing about right from wrong, so it held the broken shape steady for as
		// long as the break was steady. The emission was read before this number was replaced —
		// the two conditionals now jump to 7 and 11, both arms jump to 12, and instruction 0
		// carries a clean operand.
		11844544128591789060ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, WhileWithTwoBreaksAndTwoContinues) {
	ExpectEmission(wxT("WhileWithTwoBreaksAndTwoContinues"),
		wxT("var i;\n")
		wxT("i = 0;\n")
		wxT("While i < 100 Do\n")
		wxT("  i = i + 1;\n")
		wxT("  If i = 10 Then Continue; EndIf;\n")
		wxT("  If i = 20 Then Continue; EndIf;\n")
		wxT("  If i = 30 Then Break; EndIf;\n")
		wxT("  If i = 40 Then Break; EndIf;\n")
		wxT("EndDo;\n"),
		11293316000462136047ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, ForLoop) {
	ExpectEmission(wxT("ForLoop"),
		wxT("var i; var s;\n")
		wxT("s = 0;\n")
		wxT("For i = 1 To 10 Do\n")
		wxT("  s = s + i;\n")
		wxT("EndDo;\n"),
		11337054563668390943ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, ForeachLoop) {
	ExpectEmission(wxT("ForeachLoop"),
		wxT("var arr; var it; var s;\n")
		wxT("arr = New Array;\n")
		wxT("s = 0;\n")
		wxT("Foreach it In arr Do\n")
		wxT("  s = s + 1;\n")
		wxT("EndDo;\n"),
		13828176418107385508ULL);   // 2026-11-14: a class id is a constant, NEW names it by its index (format 38)
}

TEST(CompilerContract, TryExcept) {
	ExpectEmission(wxT("TryExcept"),
		wxT("var r;\n")
		wxT("Try\n")
		wxT("  r = 1 / 0;\n")
		wxT("Except\n")
		wxT("  r = 0;\n")
		wxT("EndTry;\n"),
		17028557811890573968ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

// ===========================================================================
// Declarations and calls — the deferred-resolution backlog (ibCallFunction)
// is what the tree removes, so a forward reference is pinned here first.
// ===========================================================================

TEST(CompilerContract, FunctionsAndForwardReference) {
	ExpectEmission(wxT("FunctionsAndForwardReference"),
		wxT("Function Caller(x)\n")
		wxT("  Return Callee(x) + 1;\n")     // forward — resolved in the second pass
		wxT("EndFunction\n")
		wxT("Function Callee(y)\n")
		wxT("  Return y * 2;\n")
		wxT("EndFunction\n")
		wxT("Procedure Entry()\n")
		wxT("  var r; r = Caller(3);\n")
		wxT("EndProcedure\n"),
		4310769825727207498ULL); // the outbound forward-call goto marks p2, so a try around it stays
}

TEST(CompilerContract, TypedParametersAndLocals) {
	ExpectEmission(wxT("TypedParametersAndLocals"),
		wxT("Procedure Handle(Boolean cancel, Number depth)\n")
		wxT("  String label;\n")               // a declared type takes no `var`
		wxT("  label = \"x\";\n")
		wxT("  If cancel Then depth = depth + 1; EndIf;\n")
		wxT("EndProcedure\n"),
		1294653115986560284ULL);   // 2026-11-14: a class id is a constant, SET_TYPE names it by its index (format 38)
}

TEST(CompilerContract, MethodCallChain) {
	ExpectEmission(wxT("MethodCallChain"),
		wxT("Function Build() Public\n")
		wxT("  var arr; arr = New Array;\n")
		wxT("  arr.Add(1); arr.Add(2);\n")
		wxT("  Return arr.Count();\n")
		wxT("EndFunction\n"),
		15608926386389644183ULL);   // 2026-11-14: a class id is a constant, NEW names it by its index; a method of a
		                            // receiver unknown at compile time is unstamped (p4 0,0) and asked by name (format 38)
}

// ===========================================================================
// Lambdas and LINQ — the most entangled emission, and the arc's real target
// ===========================================================================

TEST(CompilerContract, LambdaWithCapture) {
	ExpectEmission(wxT("LambdaWithCapture"),
		wxT("Function MakeAdder(n)\n")
		wxT("  Return Function(x)\n")
		wxT("           Return x + n;\n")
		wxT("         EndFunction;\n")
		wxT("EndFunction\n"),
		17635173908321725357ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, LambdaWithoutCapture) {
	ExpectEmission(wxT("LambdaWithoutCapture"),
		wxT("Function MakeDoubler()\n")
		wxT("  Return Function(x)\n")
		wxT("           Return x * 2;\n")
		wxT("         EndFunction;\n")
		wxT("EndFunction\n"),
		3921096316424075191ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}

TEST(CompilerContract, MethodStyleLinqPipeline) {
	ExpectEmission(wxT("MethodStyleLinqPipeline"),
		wxT("Function Pipe(arr) Public\n")
		wxT("  Return arr.Where(Function(x) Return x > 100 EndFunction)")
		wxT(".Select(Function(x) Return x * 2 EndFunction).Count();\n")
		wxT("EndFunction\n"),
		9517246881818997096ULL);   // 2026-11-03: an expression's temporary renders (-4,n) — #644
}
