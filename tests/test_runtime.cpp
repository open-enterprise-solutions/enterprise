// =============================================================================
// OES Enterprise — runtime (ibProcUnit) execution tests
//
// Compiles small programs via ibCompileCode, runs them through ibProcUnit::
// Execute, and verifies side-effects: variable values via GetPropVal,
// function returns via CallAsFunc.
//
// Runtime context is a sessionless fallback ibProcUnitState — see
// ibSession::GetPUState() in session.cpp (static thread_local instance
// used when no session is bound). No appData / metadata / database
// setup needed.
// =============================================================================

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <thread>   // an idle handler's interval waited out

#include "backend/backend_exception.h"
#include "frmserver/frmserver_exception.h"   // ibFrmServerException — what a form's attribute list refuses
#include "backend/backend_diagnostic.h"   // ibDiagnosticSink — what a failure reports, counted
#include "backend/compiler/compileCode.h"
#include "backend/compiler/procUnit.h"
#include "backend/compiler/procUnitLambda.h"   // ibValueFunction — what a lambda took, read off it
#include "backend/compiler/byteCode.h"
#include "backend/compiler/lambdaQueryAST.h"   // ibBuildQueryAstFromRange — the key a block's lock reads off its where
#include "core/query/queryAST.h"               // ibQueryAstExpr — what that key reads as
#include "core/compiler/codeDef.h"             // OPER_LINQ_LOCK — the block's lock, found in its bytecode
#include "backend/compiler/value.h"
#include "backend/system/systemManager.h"   // ibValueSystemFunction — IsNull / ValueIsFilled impls
#include "backend/system/value/valueBarcode.h"   // ibValueBarcode — a value with names that are only read
#include "backend/compiler/procUnitState.h"   // m_errorPlace — which opcode raised
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h" // MintUnlisted — a harness's session
#include "backend/appData.h"                // the built-in dispatcher reads appData on entry
#include "backend/system/value/valueArray.h"   // ibValueArray - what a table of several rows is chosen as
#include "backend/system/value/valueMap.h"  // ibValueStructure, g_valueStructureCLSID
#include "frmserver/visualView/ctrl/form.h"          // a real form, DataSource bound on it
#include "frmserver/visualView/ctrl/formAttribute.h" // the attribute cell the bind points at
#include "frmserver/visualView/ctrl/tableBox.h"     // a table bound to a value table the module added
#include "backend/system/value/valueType.h"         // ibValueTypeDescription — an attribute's type, as the list reads it
#include "core/serialize/dataBuilder.h"                // a control's saved node and its state
#include "frmserver/visualView/controlEnum.h"         // a button's Representation, a tile among it
#include "frmserver/visualView/visualHost.h"          // a form's document — a demonstration's takes no modification
#include "frmserver/client/clientFrameWorkspace.h"    // a client's frame — its tabs, closed as a client closes them
#include "frmserver/docView/docManager.h"             // ibDocTemplate - a document's kind
#include "frmserver/docView/docManagerWorkspace.h"    // a client's document kinds, named in the reader's language
#include "core/localization/dictionary.h"
#include "frmserver/client/clientChildFrame.h"
#include "frmserver/client/clientSession.h"
#include "protocol/protocol.h"                       // the state a client reads a tile from
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibFormDesigner
#include "backend/backend_mainFrame.h"               // a frame so the form can be born
#include "framedSession.h"                            // KeyFrame, FramedSession — the frame a form is born against
#include "backend/metaCollection/attribute/metaAttributeObject.h"            // a tabular section's column
#include "backend/metaCollection/partial/commonObject.h"                     // …of an object, the rows of a table on a form
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "backend/metaCollection/metaModuleObject.h" // a form module, so the bind has somewhere to live
#include "backend/metadataApplication.h"             // the module's file name is asked of its metadata
#include "backend/metaCollection/metaFormObject.h"  // a shared form: what a tile's form is created by
#include "backend/moduleManager/moduleManager.h"
#include "backend/system/value/valueDynamicList.h"
#include "backend/system/value/valueList.h"        // ibValueValueList — a value list is a table source
#include "backend/system/value/valuePicture.h"     // g_valuePictureCLSID — the type of a value list's picture
#include "core/picturePredefined.h"                  // g_picErrorCLSID — an engine picture PictureLib names
#include "backend/metaCollection/metaPictureObject.h"  // an application's own picture, for PictureApplicationLib
#include "frmserver/visualView/layers/commandBar.h"    // a form's command bar, its entries reached by a script
#include "frmserver/visualView/ctrl/formCommand.h"     // ibFormCommandValue — the command a bar's entry runs
#include "backend/system/value/valueSpreadsheet.h"     // ibValueSpreadsheetDocument — a sheet a script makes read-only
#include "backend/system/value/valueTable.h"           // ibValueModelTable — a table given to an attribute
#include "frmserver/visualView/ctrl/gridBox.h"         // g_controlGridBoxCLSID — the box a sheet is shown in
#include "frmserver/docView/templates/docViewSpreadsheet.h"   // ibSheetView — a sheet shown in a tab of its own
#include "threadSpeaks.h"   // ThreadSpeaks - the language a number is read in

#include <wx/init.h>
#include <wx/log.h>    // wxLogStderr — a wx warning must not become a modal box                        // wxInitializer — wxBase before appData

namespace {

// ===========================================================================
// CALLING A BUILT-IN NEEDS APPLICATION DATA
//
// `ibValueSystemFunction::CallAsFunc` opens with `if (!appData->StudioMode())`
// — before any dispatch, on a global that a bare backend test binary leaves
// NULL. So every built-in call access-violates here, and that is why nothing in
// this tree had ever executed one: not a policy, a wall.
//
// A real host always has it, so this is the test's job and not the engine's.
// The same wall stands in front of ibValueMap (six sites), which is why
// the Structure benchmarks throw.
//
// Cost of not knowing this: seven builds spent proving the compiler innocent.
// The layer split that found it took one — call the value directly, no
// interpreter, and see the fault survive.
// ===========================================================================
struct BuiltInRuntime : ::testing::Test {
	// wx FIRST. CreateAppDataEnv brings up the session registry and the
	// connection pool, both of which use wxBase; without an initializer it
	// faults inside SetUp, which reads as "the test is broken" rather than
	// "the environment was never started". Same order as test_jobTenancy.cpp.
	wxInitializer m_wxInit;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";

		// NO MODAL DIALOGS, whatever warns. wx's default log target is
		// wxLogGui, where a warning IS a MessageBox — in a headless run that is
		// not a failure but a HANG, and the report says "timed out" without
		// naming anything. Same trap the GUI harness hit; same remedy.
		if (wxLog::GetActiveTarget() != nullptr)
			delete wxLog::SetActiveTarget(new wxLogStderr());

		if (ibApplicationInstance::Get() == nullptr
		 && !ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
	}
};

// A FAILURE HAS TO SAY WHAT IT WAS.
//
// This returned a bare `bool`, so `ASSERT_TRUE(TryCompile(...))` printed
// "Actual: false" and nothing else — the compiler had the message and the test
// threw it away. Every diagnosis then started by re-running the source by hand
// to find out what it objected to.
//
// ::testing::AssertionResult streams its reason into the gtest report and
// converts to bool, so no callsite changes and no second helper to remember.
::testing::AssertionResult TryCompile(ibCompileCode& cc, const ibString& src) {
	try {
		if (cc.Compile(src))
			return ::testing::AssertionSuccess();
		return ::testing::AssertionFailure() << "Compile() returned false without raising";
	} catch (const ibBackendException& err) {
		return ::testing::AssertionFailure() << err.GetErrorDescription().ToStdString();
	} catch (...) {
		return ::testing::AssertionFailure() << "unknown exception";
	}
}

// A COMPILER THAT TAKES ITS PARENT ON THE WAY IN, assembled on the TEST side.
//
// `Compile()` opens with `Reset()`, which keeps the bytecode's parent link. This
// is the same five steps ibCompileCode::Compile(strCode) runs, with SetParent
// inserted at step two; four of the five are public and CompileModule() is
// protected, which a subclass may call. Nothing in the compiler changes to make a
// test work.
class ParentedCompiler : public ibCompileCode {
public:
	explicit ParentedCompiler(const ibString& strName)
		: ibCompileCode(strName, wxT("memory"), false) {}

	// Names its failure, like TryCompile. Unguarded, a compile error raised here
	// left gtest with "Unknown C++ exception thrown in the test body" — the
	// exception is not a std::exception, so gtest cannot even print its text, and
	// the one thing that knew what was wrong was thrown away at the boundary.
	::testing::AssertionResult CompileUnder(ibCompileCode* parent, const ibString& src) {
		try {
			Reset();
			if (parent != nullptr)
				SetParent(parent);
			Load(src);
			if (!Translate())
				return ::testing::AssertionFailure() << "Translate() failed";
			PrepareModuleData();
			if (!CompileModule())
				return ::testing::AssertionFailure() << "CompileModule() returned false without raising";
			return ::testing::AssertionSuccess();
		} catch (const ibBackendException& err) {
			return ::testing::AssertionFailure() << err.GetErrorDescription().ToStdString();
		} catch (...) {
			return ::testing::AssertionFailure() << "unknown exception";
		}
	}
};

// The same thing, but it SAYS what went wrong. A bare false costs a rebuild to
// find out, and the last three compile failures here each cost one.
[[maybe_unused]] bool TryCompileNamed(ibCompileCode& cc, const ibString& src, ibString& outError) {
	try {
		if (cc.Compile(src))
			return true;
		outError = wxT("Compile() returned false without raising");
	} catch (const ibBackendException& err) {
		outError = err.GetErrorDescription();
	} catch (...) {
		outError = wxT("unknown exception");
	}
	return false;
}

// Same rule for the run: a script that raised must report WHAT it raised, or
// "Actual: false" is all anyone ever learns from a broken pipeline.
::testing::AssertionResult TryExecute(ibProcUnit& pu, const ibByteCodeConstPtr& bc) {
	try {
		pu.Execute(bc);
		return ::testing::AssertionSuccess();
	} catch (const ibBackendException& err) {
		return ::testing::AssertionFailure() << err.GetErrorDescription().ToStdString();
	} catch (...) {
		return ::testing::AssertionFailure() << "unknown exception";
	}
}

// BOUND, and the failure SAYS WHAT IT WAS.
//
// Two differences from TryExecute, both learned the hard way. It goes through
// `CreateBinder()`, which is what fills the slots a module DECLARES as bindings
// — every case above binds nothing, so the plain overload suits them, but a
// module that says `Message(...)` names a context whose slot must be filled or
// the run refuses before the first opcode ("Required binding not provided").
// And it reports the raise, because a bare `false` is the least useful sentence
// available and reading the engine to guess which one fired costs a day.
bool RunBound(ibCompileCode& cc, ibProcUnit& pu, ibString& outError) {
	try {
		ibByteBinder binder = cc.CreateBinder();
		pu.Execute(cc.m_cByteCode, binder);
		return true;
	} catch (const ibBackendException& err) {
		outError = err.GetErrorDescription();
	} catch (...) {
		outError = wxT("unknown exception");
	}
	return false;
}

} // namespace

// ===========================================================================
// Empty bytecode — Execute must be a no-op (no crash, no side effects)
// ===========================================================================

TEST(RuntimeTest, EmptyBytecodeNoop) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	EXPECT_TRUE(TryExecute(pu, cc.m_cByteCode));
}

// ===========================================================================
// Variable assignment — after Execute, the module-level variable holds
// the assigned value. Read back via GetPropVal.
// ===========================================================================

TEST(RuntimeTest, ConstantAssignment) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var a public; a = 42;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	EXPECT_TRUE(pu.GetPropVal(wxT("a"), val));
	EXPECT_EQ(val.GetType(), ibValueTypes::TYPE_NUMBER);
	EXPECT_EQ(val.GetInteger(), 42);
}

TEST(RuntimeTest, ArithmeticAddition) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var a public; a = 1 + 2;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	EXPECT_TRUE(pu.GetPropVal(wxT("a"), val));
	EXPECT_EQ(val.GetInteger(), 3);
}

TEST(RuntimeTest, ArithmeticAllOps) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var sum    public;\n")
		wxT("var diff   public;\n")
		wxT("var prod   public;\n")
		wxT("var quot   public;\n")
		wxT("sum    = 10 + 4;\n")
		wxT("diff   = 10 - 4;\n")
		wxT("prod   = 10 * 4;\n")
		wxT("quot   = 10 / 4;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("sum"), v));   EXPECT_EQ(v.GetInteger(), 14);
	ASSERT_TRUE(pu.GetPropVal(wxT("diff"), v));  EXPECT_EQ(v.GetInteger(),  6);
	ASSERT_TRUE(pu.GetPropVal(wxT("prod"), v));  EXPECT_EQ(v.GetInteger(), 40);
	// Division — 10/4 = 2.5 in exact-decimal ibNumber.
	ASSERT_TRUE(pu.GetPropVal(wxT("quot"), v));
	EXPECT_NEAR(v.GetDouble(), 2.5, 1e-9);
}

TEST(RuntimeTest, StringConcatenation) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var s public; s = \"hello, \" + \"world\";")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	EXPECT_TRUE(pu.GetPropVal(wxT("s"), val));
	EXPECT_EQ(val.GetType(), ibValueTypes::TYPE_STRING);
	EXPECT_EQ(val.GetString(), wxT("hello, world"));
}

TEST(RuntimeTest, BooleanComparison) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var lt public; var gt public; var eq public;\n")
		wxT("lt = 3 < 5;\n")
		wxT("gt = 7 > 2;\n")
		wxT("eq = 4 = 4;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("lt"), v)); EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("gt"), v)); EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("eq"), v)); EXPECT_TRUE(v.GetBoolean());
}

// ===========================================================================
// Control flow — if / while
// ===========================================================================

TEST(RuntimeTest, IfStatementTakesTrueBranch) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var a public;\n")
		wxT("a = 0;\n")
		wxT("If 1 = 1 Then\n")
		wxT("  a = 100;\n")
		wxT("EndIf;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), v));
	EXPECT_EQ(v.GetInteger(), 100);
}

TEST(RuntimeTest, IfStatementSkipsFalseBranch) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var a public;\n")
		wxT("a = 7;\n")
		wxT("If 1 = 2 Then\n")
		wxT("  a = 100;\n")
		wxT("EndIf;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), v));
	EXPECT_EQ(v.GetInteger(), 7);
}

TEST(RuntimeTest, IfElseTakesElseBranch) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var a public;\n")
		wxT("If 1 = 2 Then\n")
		wxT("  a = 1;\n")
		wxT("Else\n")
		wxT("  a = 2;\n")
		wxT("EndIf;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), v));
	EXPECT_EQ(v.GetInteger(), 2);
}

// ===========================================================================
// ?(cond, a, b) — only the chosen branch runs
//
// It used to compile both values and then copy one (OPER_ITER), so the branch
// the condition did not pick still ran: a call there raised, and
// `?(Ref <> Undefined, Ref.Description, "")` died reading Description of
// Undefined. The chosen value is what the expression answers; the other
// branch's call does not happen.
// ===========================================================================

TEST(RuntimeTest, TernaryChoosesAValue) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var yes public; var no public;\n")
		wxT("yes = ?(1 = 1, 10, 20);\n")
		wxT("no  = ?(1 = 2, 10, 20);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("yes"), v));
	EXPECT_EQ(v.GetInteger(), 10);
	ASSERT_TRUE(pu.GetPropVal(wxT("no"), v));
	EXPECT_EQ(v.GetInteger(), 20);
}

TEST(RuntimeTest, TernaryDoesNotRunTheBranchItDidNotChoose) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var fromFalse public; var fromTrue public;\n")
		wxT("Function Touch(n) Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return n;\n")
		wxT("EndFunction\n")
		wxT("Function Boom() Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Raise(\"unchosen branch ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("fromFalse = ?(False, Boom(), Touch(7));\n")
		wxT("fromTrue  = ?(True, Touch(3), Boom());\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("fromFalse"), v));
	EXPECT_EQ(v.GetInteger(), 7);
	ASSERT_TRUE(pu.GetPropVal(wxT("fromTrue"), v));
	EXPECT_EQ(v.GetInteger(), 3);
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "each chosen branch ran once; the raising branch did not";
}

// The branch that IS chosen still runs, including when it raises. A ternary
// that skipped both branches would pass the test above.
TEST(RuntimeTest, TernaryRunsTheBranchItChoosesEvenWhenThatBranchRaises) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Boom() Public\n")
		wxT("  Raise(\"chosen branch ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("var result public;\n")
		wxT("result = ?(True, Boom(), 1);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	const auto failed = TryExecute(pu, cc.m_cByteCode);
	EXPECT_FALSE(failed);
	EXPECT_NE(std::string(failed.message()).find("chosen branch ran"), std::string::npos)
		<< failed.message();
}

// The guard the old ternary could not express: a member of a reference is
// read only when the reference is there.
TEST(RuntimeTest, TernaryGuardsAMemberOfUndefined) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var Ref public; var missing public; var present public;\n")
		wxT("Ref = Undefined;\n")
		wxT("missing = ?(Ref <> Undefined, Ref.Description, \"\");\n")
		wxT("Ref = New Structure(\"Description\", \"Goods\");\n")
		wxT("present = ?(Ref <> Undefined, Ref.Description, \"\");\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("missing"), v));
	EXPECT_EQ(v.GetString(), wxT(""));
	ASSERT_TRUE(pu.GetPropVal(wxT("present"), v));
	EXPECT_EQ(v.GetString(), wxT("Goods"));
}

// A ternary inside a ternary patches its own jumps. The outer branch that is
// not taken does not run, and the inner one still chooses.
TEST(RuntimeTest, TernaryNestedChoosesTheInnerBranch) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var inner public; var outer public;\n")
		wxT("Function Touch(n) Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return n;\n")
		wxT("EndFunction\n")
		wxT("Function Boom() Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Raise(\"unchosen branch ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("inner = ?(True, ?(False, Boom(), Touch(2)), Boom());\n")
		wxT("outer = ?(False, ?(True, Boom(), 1), Touch(4));\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("inner"), v));
	EXPECT_EQ(v.GetInteger(), 2);
	ASSERT_TRUE(pu.GetPropVal(wxT("outer"), v));
	EXPECT_EQ(v.GetInteger(), 4);
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "each chosen branch ran once; neither Boom ran";
}

// A Number condition takes the typed OPER_IF (CorrectTypeDef, TYPE_DELTA1):
// zero is the branch not taken, any other number is the branch taken.
TEST(RuntimeTest, TernaryWithANumberConditionUsesTheTypedTest) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Number n;\n")
		wxT("var calls public; var whenZero public; var whenOther public;\n")
		wxT("Function Touch(k) Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return k;\n")
		wxT("EndFunction\n")
		wxT("Function Boom() Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Raise(\"unchosen branch ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("n = 0;\n")
		wxT("whenZero = ?(n, Boom(), Touch(20));\n")
		wxT("n = 4;\n")
		wxT("whenOther = ?(n, Touch(10), Boom());\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("whenZero"), v));
	EXPECT_EQ(v.GetInteger(), 20);
	ASSERT_TRUE(pu.GetPropVal(wxT("whenOther"), v));
	EXPECT_EQ(v.GetInteger(), 10);
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2);
}

// `and` / `or` used to run both operands, so a guard written the usual way
// (`u <> Undefined and u.Property(...)`) raised on the reference it had just
// tested. The side that cannot change the answer does not run; the side that
// can still does, including when it raises.
TEST(RuntimeTest, AndOrDoesNotRunTheOperandItDidNotChoose) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var fromAnd public; var fromOr public;\n")
		wxT("var guarded public; var took public; var present public;\n")
		wxT("Function Touch(n) Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return n;\n")
		wxT("EndFunction\n")
		wxT("Function Boom() Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Raise(\"unchosen operand ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("fromAnd = False And Boom();\n")
		wxT("fromOr  = True Or Boom();\n")
		wxT("fromAnd = fromAnd Or Touch(1);\n")
		wxT("fromOr  = True And Touch(1);\n")
		wxT("var Ref;\n")
		wxT("Ref = Undefined;\n")
		wxT("guarded = Ref <> Undefined And Ref.Description;\n")
		wxT("If Ref = Undefined Or Ref.Description Then\n")
		wxT("  took = 1;\n")
		wxT("EndIf;\n")
		wxT("Ref = New Structure(\"Description\", \"Goods\");\n")
		wxT("present = Ref <> Undefined And Ref.Description;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("fromAnd"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("fromOr"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("guarded"), v));
	EXPECT_EQ(ibValueTypes::TYPE_BOOLEAN, v.GetType());
	EXPECT_FALSE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("took"), v));
	EXPECT_EQ(v.GetInteger(), 1);
	ASSERT_TRUE(pu.GetPropVal(wxT("present"), v));
	EXPECT_EQ(ibValueTypes::TYPE_BOOLEAN, v.GetType());
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "each chosen Touch ran once; neither Boom ran";
}

TEST(RuntimeTest, AndOrRunsTheOperandItChoosesEvenWhenThatOperandRaises) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Boom() Public\n")
		wxT("  Raise(\"chosen operand ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("var result public;\n")
		wxT("result = True And Boom();\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	const auto failed = TryExecute(pu, cc.m_cByteCode);
	EXPECT_FALSE(failed);
	EXPECT_NE(std::string(failed.message()).find("chosen operand ran"), std::string::npos)
		<< failed.message();
}

// `a and b and c` is (a and b) and c, and `a or b and c` is a or (b and c).
// A false and-chain never reaches the later calls; a true or never enters the
// and that follows it.
TEST(RuntimeTest, AndOrNestedShortCircuit) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var chain public; var mixed public;\n")
		wxT("Function Touch(n) Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return n;\n")
		wxT("EndFunction\n")
		wxT("Function Boom() Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Raise(\"unchosen operand ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("chain = False And Boom() And Touch(1);\n")
		wxT("mixed = True Or False And Boom();\n")
		wxT("chain = chain Or Touch(1);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("chain"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("mixed"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 1) << "only the chosen Touch ran";
}

// A declared Number or Boolean used to make `if (a And b)` read the operand's
// own field: And's answer was typed as the left side, and a non-zero number
// then took the branch. The answer is Boolean, and a zero / False left still
// does not run the right side.
TEST(RuntimeTest, AndOrTypedConditionsShortCircuit) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Number a; Number b; Number n;\n")
		wxT("Boolean t; Boolean f;\n")
		wxT("var branch public; var both public; var calls public;\n")
		wxT("var whenZero public; var whenOther public;\n")
		wxT("Function Boom() Public\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Raise(\"unchosen operand ran\");\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("a = 1; b = 0;\n")
		wxT("If a And b Then\n")
		wxT("  branch = 1;\n")
		wxT("Else\n")
		wxT("  branch = 2;\n")
		wxT("EndIf;\n")
		wxT("t = True; f = False;\n")
		wxT("If t And Not f Then\n")
		wxT("  both = 1;\n")
		wxT("Else\n")
		wxT("  both = 0;\n")
		wxT("EndIf;\n")
		wxT("n = 0;\n")
		wxT("whenZero = n And Boom();\n")
		wxT("n = 4;\n")
		wxT("whenOther = n Or Boom();\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("branch"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "1 And 0 is false, so If takes Else";
	ASSERT_TRUE(pu.GetPropVal(wxT("both"), v));
	EXPECT_EQ(v.GetInteger(), 1);
	ASSERT_TRUE(pu.GetPropVal(wxT("whenZero"), v));
	EXPECT_FALSE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("whenOther"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 0) << "a zero and a non-zero or both skip Boom";
}

// A BODY WITHOUT BRACES IS ONE STATEMENT, whatever word it opens with. A statement opened by a
// keyword (`if`, `while`, `try`) used to run on into the next one: `else if (…) { … } b = 7;` put
// `b = 7` inside the else, and a loop counting its passes that way never ended. The forms that
// always stopped — an assignment, `a = 1; else …` — are here too, so the fix is held to both.
TEST(RuntimeTest, ABraceLessBodyIsOneStatementOfAnyKind) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);

	struct Case { const wxChar* body; int a; int b; };
	const Case cases[] = {
		{ wxT("if (1 == 1) { a = 1; } else if (1 == 2) { a = 2; } b = 7;"), 1, 7 },
		{ wxT("if (1 == 2) { a = 1; } else if (1 == 1) { a = 2; } b = 7;"), 2, 7 },
		{ wxT("if (1 == 2) while (a < 3) { a = a + 1; } b = 7;"),           0, 7 },
		{ wxT("if (1 == 2) try { a = 1; } except { a = 2; } b = 7;"),       0, 7 },
		{ wxT("if (1 == 2) if (1 == 1) { a = 1; } b = 7;"),                 0, 7 },
		{ wxT("if (1 == 1) a = 1; else a = 2; b = 7;"),                     1, 7 },
		{ wxT("if (1 == 2) a = 1; else a = 2; b = 7;"),                     2, 7 },
	};
	for (const Case& c : cases) {
		const std::string body = ibString(c.body).ToStdString();
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc, ibString(wxT("var a public; var b public; a = 0; b = 0; ")) + c.body)) << body;

		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode)) << body;

		ibValue v;
		ASSERT_TRUE(pu.GetPropVal(wxT("a"), v)); EXPECT_EQ(v.GetInteger(), c.a) << body;
		ASSERT_TRUE(pu.GetPropVal(wxT("b"), v)); EXPECT_EQ(v.GetInteger(), c.b) << body;
	}
}

// A call compiled before its function exists is a jump to the end of the module,
// where the real call is appended, and a jump back. The outbound jump used to
// leave the try, so an exception from a function declared later was not caught.
// The same call is caught when the callee is declared first, because that call
// is emitted in place.
TEST(RuntimeTest, TryCatchesAFunctionDeclaredLater) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);

	const wxChar* const caught[] = {
		wxT("function C(d) { try { return N(); } except { return d; } }\n")
		wxT("function N() { Raise(\"boom\"); return 0; }\n")
		wxT("var r public; r = C(7);\n"),

		wxT("function C(d) { var v; try { v = N(); return v; } except { return d; } }\n")
		wxT("function N() { Raise(\"boom\"); return 0; }\n")
		wxT("var r public; r = C(7);\n"),

		wxT("function C(s, p, d) { try { return N(s, p); } except { return d; } }\n")
		wxT("function N(s, p) { return s[p]; }\n")
		wxT("var r public; r = C(New Structure(\"A\", 1), \"NoSuch\", 7);\n"),

		wxT("function N() { Raise(\"boom\"); return 0; }\n")
		wxT("function C(d) { try { return N(); } except { return d; } }\n")
		wxT("var r public; r = C(7);\n"),
	};
	for (const wxChar* src : caught) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc, src)) << ibString(src).ToStdString();

		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode)) << ibString(src).ToStdString();

		ibValue v;
		ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
		EXPECT_EQ(v.GetInteger(), 7) << ibString(src).ToStdString();
	}

	// The try finishes, then the function calls a callee declared later. That
	// call is not inside the try. Catching it would mean the handler was left
	// in place. The try must not return, or the call is never reached.
	{
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		const ibString src =
			wxT("function C() { try { var x; x = 1; } except { return 2; } return N(); }\n")
			wxT("function N() { Raise(\"left the try\"); return 0; }\n")
			wxT("var r public; r = C();\n");
		ASSERT_TRUE(TryCompile(cc, src));

		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		const ::testing::AssertionResult ran = TryExecute(pu, cc.m_cByteCode);
		EXPECT_FALSE(ran);
		if (!ran) {
			EXPECT_NE(std::string(ran.message()).find("left the try"), std::string::npos) << ran.message();
		}
	}
}

TEST(RuntimeTest, WhileLoopCountsToTen) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var i public;\n")
		wxT("i = 0;\n")
		wxT("While i < 10 Do\n")
		wxT("  i = i + 1;\n")
		wxT("EndDo;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("i"), v));
	EXPECT_EQ(v.GetInteger(), 10);
}

// ===========================================================================
// THE COUNTED LOOP RUNS ITS BOUND, AND STOPS ON AN EMPTY RANGE
//
// Both of these were broken and neither was covered: the suite compiled `For`
// (CompileTree.ForEmitsItsHeaderAndNext, CompilerContract.ForLoop) but never
// EXECUTED one, so nothing asked how many times the body ran.
//
// OPER_FOR left the loop when the counter EQUALLED the bound, which meant the
// body ran for [from, to) while the language reference calls the range
// inclusive — every counted loop in every application quietly dropped its
// last turn. A probe adding 0.01 a thousand times returned 9.99, which reads
// as a defect in the money type rather than in the loop.
//
// The same equality never arrived at all when the range was empty or
// backwards, so `For i = 5 To 1` did not run zero times: it ran forever.
// ===========================================================================

TEST(RuntimeTest, ForLoopIncludesItsUpperBound) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var turns public; var last public;\n")
		wxT("turns = 0; last = 0;\n")
		wxT("For i = 1 To 10 Do\n")
		wxT("  turns = turns + 1;\n")
		wxT("  last = i;\n")
		wxT("EndDo;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("turns"), v));
	EXPECT_EQ(v.GetInteger(), 10) << "1 To 10 is ten turns — the bound is included";
	ASSERT_TRUE(pu.GetPropVal(wxT("last"), v));
	EXPECT_EQ(v.GetInteger(), 10) << "the last turn must see the bound itself";
}

TEST(RuntimeTest, ForLoopOverOneValueRunsOnce) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var turns public;\n")
		wxT("turns = 0;\n")
		wxT("For i = 4 To 4 Do\n")
		wxT("  turns = turns + 1;\n")
		wxT("EndDo;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("turns"), v));
	EXPECT_EQ(v.GetInteger(), 1) << "a range of one value is one turn, not none";
}

TEST(RuntimeTest, ForLoopOverEmptyRangeRunsNever) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	// The shape this arrives in for real: `1 To collection.Count()` with nothing
	// in the collection. A guard counter is here so that a REGRESSION FAILS THE
	// TEST INSTEAD OF HANGING CI — the defect this pins was an infinite loop.
	const ibString src =
		wxT("var turns public;\n")
		wxT("turns = 0;\n")
		wxT("For i = 1 To 0 Do\n")
		wxT("  turns = turns + 1;\n")
		wxT("  If turns > 1000 Then\n")
		wxT("    Break;\n")
		wxT("  EndIf;\n")
		wxT("EndDo;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("turns"), v));
	EXPECT_EQ(v.GetInteger(), 0) << "an empty range is no turns at all — it used to be endless";
}

TEST(RuntimeTest, ForLoopOverBackwardsRangeRunsNever) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var turns public;\n")
		wxT("turns = 0;\n")
		wxT("For i = 5 To 1 Do\n")
		wxT("  turns = turns + 1;\n")
		wxT("  If turns > 1000 Then\n")
		wxT("    Break;\n")
		wxT("  EndIf;\n")
		wxT("EndDo;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("turns"), v));
	EXPECT_EQ(v.GetInteger(), 0) << "counting up from 5 to 1 is no turns, not an endless loop";
}

// ===========================================================================
// Functions — declaration, call, return value
// ===========================================================================

TEST(RuntimeTest, CallFunctionByName) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Square(x) Public\n")
		wxT("  Return x * x;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	ibValue arg(7);
	pu.CallAsFunc(wxT("Square"), ret, arg);   // variadic overload builds ppParams; throws on failure
	EXPECT_EQ(ret.GetType(), ibValueTypes::TYPE_NUMBER);
	EXPECT_EQ(ret.GetInteger(), 49);
}

TEST(RuntimeTest, CallFunctionWithMultipleParams) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Add3(a, b, c) Public\n")
		wxT("  Return a + b + c;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret, a(10), b(20), c(30);
	pu.CallAsFunc(wxT("Add3"), ret, a, b, c);
	EXPECT_EQ(ret.GetInteger(), 60);
}

// The arguments a caller leaves out are the declaration's defaults. Inside one
// script that already happened at the call site; a call into the module from
// outside used to leave the parameter Undefined.
TEST(RuntimeTest, AnOmittedArgumentTakesTheDeclaredDefault) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var same public;\n")
		wxT("var kept public;\n")
		wxT("Function Piece(text, sep = \",\") Public\n")
		wxT("  Return text + sep + text;\n")
		wxT("EndFunction\n")
		wxT("Function Flag(show = true) Public\n")
		wxT("  If show Then\n")
		wxT("    Return 1;\n")
		wxT("  EndIf;\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("Function Offset(n, delta = 2) Public\n")
		wxT("  Return n + delta;\n")
		wxT("EndFunction\n")
		wxT("Function Both(a, b = \"b\", c = \"c\") Public\n")
		wxT("  Return b + c;\n")
		wxT("EndFunction\n")
		wxT("Function Need(a, b) Public\n")
		wxT("  Return b;\n")
		wxT("EndFunction\n")
		wxT("Function Inner(a, b = \"same\")\n")
		wxT("  Return b;\n")
		wxT("EndFunction\n")
		wxT("Procedure Stamp(name = \"rows\") Public\n")
		wxT("  kept = name;\n")
		wxT("EndProcedure\n")
		wxT("same = Inner(1);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue same;
	ASSERT_TRUE(pu.GetPropVal(wxT("same"), same));
	EXPECT_EQ(same.GetString(), wxT("same"));

	ibValue ret;
	ibValue text(ibT("X"));
	ASSERT_TRUE(pu.CallAsFunc(wxT("Piece"), ret, text));
	EXPECT_EQ(ret.GetString(), wxT("X,X"));

	ibValue dash(ibT("-"));
	ASSERT_TRUE(pu.CallAsFunc(wxT("Piece"), ret, text, dash));
	EXPECT_EQ(ret.GetString(), wxT("X-X"));

	ASSERT_TRUE(pu.CallAsFunc(wxT("Flag"), ret));
	EXPECT_EQ(ret.GetInteger(), 1);

	ibValue hide(false);
	ASSERT_TRUE(pu.CallAsFunc(wxT("Flag"), ret, hide));
	EXPECT_EQ(ret.GetInteger(), 0);

	ibValue ten(10);
	ASSERT_TRUE(pu.CallAsFunc(wxT("Offset"), ret, ten));
	EXPECT_EQ(ret.GetInteger(), 12);

	ibValue one(ibT("a"));
	ASSERT_TRUE(pu.CallAsFunc(wxT("Both"), ret, one));
	EXPECT_EQ(ret.GetString(), wxT("bc"));

	ibValue ex(ibT("X"));
	ASSERT_TRUE(pu.CallAsFunc(wxT("Both"), ret, one, ex));
	EXPECT_EQ(ret.GetString(), wxT("Xc"));

	// The second parameter has no default. The call is refused, rather than
	// answered with Undefined.
	EXPECT_THROW(pu.CallAsFunc(wxT("Need"), ret, one), ibBackendRuntimeException);

	ASSERT_TRUE(pu.CallAsProc(wxT("Stamp")));
	ibValue kept;
	ASSERT_TRUE(pu.GetPropVal(wxT("kept"), kept));
	EXPECT_EQ(kept.GetString(), wxT("rows"));

	ibValue other(ibT("other"));
	ASSERT_TRUE(pu.CallAsProc(wxT("Stamp"), other));
	ASSERT_TRUE(pu.GetPropVal(wxT("kept"), kept));
	EXPECT_EQ(kept.GetString(), wxT("other"));
}

// `Lib.Piece("X")` is a call on a shared module's own unit. The default belongs
// to that module. A hole in the middle is filled there too, and a required
// argument that was left out is refused.
TEST_F(BuiltInRuntime, ASharedModuleUnitFillsAHoleInTheMiddle) {
	ibSession session(wxT("mod-default"), ibSessionKind::Workspace);
	ibSessionScope scope(&session);

	// The module is written with Procedure/EndFunction. The process default
	// is CES, and under that those words are identifiers.
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	auto* mod = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg.CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(mod, nullptr);
	mod->SetModuleText(
		wxT("Function Piece(text, sep = \",\") Public\n")
		wxT("  Return text + sep + text;\n")
		wxT("EndFunction\n")
		wxT("Function Flag(show = true) Public\n")
		wxT("  If show Then\n")
		wxT("    Return 1;\n")
		wxT("  EndIf;\n")
		wxT("  Return 0;\n")
		wxT("EndFunction\n")
		wxT("Function Both(a, b = \"m\", c) Public\n")
		wxT("  Return \"\" + a + b + c;\n")
		wxT("EndFunction\n")
		wxT("Function Need(a, b) Public\n")
		wxT("  Return b;\n")
		wxT("EndFunction\n"));

	ibValueModuleManagerStudio manager(&cfg, root);
	// The shared module is compiled against the application module, so that
	// module has to be compiled and running before the shared module's own
	// frame will accept it.
	ASSERT_TRUE(manager.Compile());
	ASSERT_TRUE(manager.AddSharedModule(mod));
	ibValueModuleManager::ibValueModuleUnit* unit = manager.FindSharedModule(mod);
	ASSERT_NE(unit, nullptr);
	ASSERT_TRUE(unit->Compile());
	manager.InitializeRuntime();
	manager.Run(false);
	unit->InitializeRuntime();
	unit->Run(false);
	unit->InvalidateNames();

	ibCompileCode caller(wxT("caller"), wxT("memory"), false);
	caller.AddContextVariable(wxT("Lib"), unit, false);
	ASSERT_TRUE(TryCompile(caller,
		wxT("var joined public;\n")
		wxT("var dashed public;\n")
		wxT("var shown public;\n")
		wxT("var holed public;\n")
		wxT("joined = Lib.Piece(\"X\");\n")
		wxT("dashed = Lib.Piece(\"X\", \"-\");\n")
		wxT("shown = Lib.Flag();\n")
		wxT("holed = Lib.Both(1, , 3);\n")));

	const auto callerUnitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& callerUnit = *callerUnitHolder;
	ibString error;
	ASSERT_TRUE(RunBound(caller, callerUnit, error)) << error.ToStdString();

	ibValue joined;
	ASSERT_TRUE(callerUnit.GetPropVal(wxT("joined"), joined));
	EXPECT_EQ(joined.GetString(), wxT("X,X"));

	ibValue dashed;
	ASSERT_TRUE(callerUnit.GetPropVal(wxT("dashed"), dashed));
	EXPECT_EQ(dashed.GetString(), wxT("X-X"));

	ibValue shown;
	ASSERT_TRUE(callerUnit.GetPropVal(wxT("shown"), shown));
	EXPECT_EQ(shown.GetInteger(), 1);

	ibValue holed;
	ASSERT_TRUE(callerUnit.GetPropVal(wxT("holed"), holed));
	EXPECT_EQ(holed.GetString(), wxT("1m3"));

	ibValue ret;
	ibValue one(1);
	ibValue* args[] = { &one };
	EXPECT_THROW(unit->CallAsFunc(unit->FindMethod(wxT("Need")), ret, args, 1), ibBackendRuntimeException);
}

// A FUNCTION A LAMBDA CALLS BY NAME IS ITS MODULE'S: outside it stands its module, never what the lambda took (#821).
// It was given the lambda's frames, and read and wrote `own` for `base` - 72 here, and no failure said so. The same
// between the modules of an application: test_lambdaModules.cpp.
TEST(RuntimeTest, AFunctionALambdaCallsReadsItsModulesVariable) {
	const struct { const char* road; const wxChar* call; } roads[] = {
		{ "called by name", wxT("f = Make(1); r = f(5);\n") },
		{ "called by a pipeline", wxT("r = Piped(1);\n") },
	};
	for (const auto& road : roads) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc,
			ibString(wxT("var base; var f; var r public;\n"))
			+ wxT("Function Add(x)\n  base = base + 1;\n  Return base + x;\nEndFunction\n")
			+ wxT("Function Make(own)\n  Return Function(x) Return Add(x) * 10 + own; EndFunction;\nEndFunction\n")
			+ wxT("Function Piped(own)\n  var a; a = New Array; a.Add(5);\n")
			+ wxT("  Return a.Select(Function(x) Return Add(x) * 10 + own; EndFunction).First();\nEndFunction\n")
			+ wxT("base = 100;\n") + road.call)) << road.road;
		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		EXPECT_TRUE(TryExecute(pu, cc.m_cByteCode)) << road.road;
		ibValue r;
		ASSERT_TRUE(pu.GetPropVal(wxT("r"), r)) << road.road;
		EXPECT_EQ(r.GetInteger(), 1061) << road.road;
	}
}

// A LAMBDA THAT CALLS THE FUNCTION IT IS WRITTEN IN (#924). The call was emitted while that function's body was
// still compiling, with the frame size it had then - none - so the inner call read its parameters off a frame with
// no slots: the process died, or the call saw them empty. Called at once, kept and called after the function has
// returned, from a lambda inside a lambda, and from a pipeline.
TEST(RuntimeTest, ALambdaCallsTheFunctionItIsWrittenIn) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		ibString(wxT("var atOnce public; var kept public; var nested public; var piped public; var f;\n"))
		+ wxT("Function Outer(a, road)\n")
		+ wxT("  var w; w = \"/\";\n")
		+ wxT("  If a <> Undefined Then\n    Return \"\" + a + w + road;\n  EndIf;\n")
		+ wxT("  If road = 1 Then\n    f = Function(x) Return Outer(x, 0); EndFunction;\n    Return f(7);\n  EndIf;\n")
		+ wxT("  If road = 2 Then\n    Return Function(x) Return Outer(x, 0); EndFunction;\n  EndIf;\n")
		+ wxT("  If road = 3 Then\n")
		+ wxT("    f = Function(y) h = Function(x) Return Outer(x, 0); EndFunction; Return h(y); EndFunction;\n")
		+ wxT("    Return f(7);\n  EndIf;\n")
		+ wxT("  var arr; arr = New Array; arr.Add(7);\n")
		+ wxT("  Return arr.Select(Function(x) Return Outer(x, 0); EndFunction).First();\n")
		+ wxT("EndFunction\n")
		+ wxT("atOnce = Outer(Undefined, 1);\n")
		+ wxT("f = Outer(Undefined, 2); kept = f(7);\n")
		+ wxT("nested = Outer(Undefined, 3);\n")
		+ wxT("piped = Outer(Undefined, 4);\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
	for (const wxChar* road : { wxT("atOnce"), wxT("kept"), wxT("nested"), wxT("piped") }) {
		ibValue r;
		ASSERT_TRUE(pu.GetPropVal(ibString(road), r)) << ibString(road).ToStdString();
		EXPECT_EQ(r.GetString(), wxT("7/0")) << ibString(road).ToStdString();
	}
}

// A MODULE KEPT BY ITS OWNER GOES WITH IT (#837), and a lambda of it given away does not keep it: its call is refused
// with the reason, from a script and from a pipeline. It read the module's code after it was freed.
TEST(RuntimeTest, ALambdaWhoseModuleHasEndedIsRefused) {
	ibValue kept;
	{
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc, wxT("var f public;\nf = Function(x) Return x + 1; EndFunction;\n")));
		const auto module = std::make_shared<ibProcUnit>();
		ASSERT_TRUE(TryExecute(*module, cc.m_cByteCode));
		ASSERT_TRUE(module->GetPropVal(wxT("f"), kept));
		ibValue one(1), two;
		ASSERT_TRUE(InvokeLambdaWithArg(kept, one, two));
		EXPECT_EQ(two.GetInteger(), 2);
	}

	ibCompileCode caller(wxT("caller"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(caller,
		wxT("Function Call(f) Return f(1); EndFunction\n")
		wxT("Function Piped(f)\n  var a; a = New Array; a.Add(1);\n  Return a.Select(f).First();\nEndFunction\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, caller.m_cByteCode));
	for (const wxChar* road : { wxT("Call"), wxT("Piped") }) {
		ibValue answer;
		try {
			pu.CallAsFunc(ibString(road), answer, kept);
			ADD_FAILURE() << ibString(road).ToStdString() << " answered " << answer.GetString().ToStdString();
		}
		catch (const ibBackendException& err) {
			EXPECT_NE(err.GetErrorDescription().Find(wxT("has ended")), wxNOT_FOUND)
				<< ibString(road).ToStdString() << ": " << err.GetErrorDescription().ToStdString();
		}
	}
}

// A FAILURE A TRY OF THE CALLERS TAKES IS NOT SAID (#794). The innermost frame without a Try used to report
// the failure at once — the dialog in the desktop client, Error in the web client — and only then send it up
// to the caller whose Try took it: the script went on, and the person was shown a failure that was not one.
// Each road the script calls by is held here: a function of the module, a lambda, a shared module's method,
// and a frame without a Try between the Try and the failure. A failure nobody takes is said once, with its stack.
namespace {
class ReportedFailures : public ibDiagnosticSink {
public:
	ReportedFailures() { ibDiagnostics::Subscribe(this); }
	~ReportedFailures() override { ibDiagnostics::Unsubscribe(this); }
	virtual void OnDiagnostic(const ibDiagnostic& diagnostic) override {
		if (diagnostic.m_kind == ibDiagnosticKind::Runtime)
			m_seen.push_back(diagnostic);
	}
	std::vector<ibDiagnostic> m_seen;
};
} // namespace

TEST_F(BuiltInRuntime, AFailureACallersTryTakesIsNotReported) {
	ibSession session(wxT("caller-try"), ibSessionKind::Workspace);
	ibSessionScope scope(&session);

	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);

	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	auto* mod = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg.CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(mod, nullptr);
	// No Try of its own: what leaves it is the caller's.
	mod->SetModuleText(wxT("Function Helper(s) Public { return s[\"No\"]; }\n"));

	ibValueModuleManagerStudio manager(&cfg, root);
	ASSERT_TRUE(manager.Compile());
	ASSERT_TRUE(manager.AddSharedModule(mod));
	ibValueModuleManager::ibValueModuleUnit* unit = manager.FindSharedModule(mod);
	ASSERT_NE(unit, nullptr);
	ASSERT_TRUE(unit->Compile());
	manager.InitializeRuntime();
	manager.Run(false);
	unit->InitializeRuntime();
	unit->Run(false);
	unit->InvalidateNames();

	// Each road by itself, so a road that still reports is named.
	const struct { const wxChar* road; const wxChar* src; } roads[] = {
		{ wxT("a shared module's method"),
			wxT("function Read(s) { try { return Lib.Helper(s); } except { return 7; } }\n") },
		{ wxT("a frame without a Try between"),
			wxT("function Pass(s) { return Lib.Helper(s); }\n")
			wxT("function Read(s) { try { return Pass(s); } except { return 7; } }\n") },
		{ wxT("a function of the module"),
			wxT("function Near(s) { return s[\"No\"]; }\n")
			wxT("function Read(s) { try { return Near(s); } except { return 7; } }\n") },
		{ wxT("a lambda"),
			wxT("function Read(s) { var f = Function(x) { return x[\"No\"]; }; try { return f(s); } except { return 7; } }\n") },
		{ wxT("a lambda the engine calls (Where)"),
			wxT("function Read(s) { var a = New Array; a.Add(s);\n")
			wxT("  try { return a.Where(Function(x) { return x[\"No\"]; }).Count(); } except { return 7; } }\n") },
	};
	for (const auto& road : roads) {
		const std::string name = ibString(road.road).ToStdString();
		ReportedFailures reported;
		ibCompileCode caller(wxT("caller"), wxT("memory"), false);
		caller.AddContextVariable(wxT("Lib"), unit, false);
		ASSERT_TRUE(TryCompile(caller,
			ibString(wxT("var r public;\n")) + road.src + wxT("r = Read(New Structure(\"A\", 1));\n"))) << name;

		const auto callerUnitHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& callerUnit = *callerUnitHolder;
		ibString error;
		ASSERT_TRUE(RunBound(caller, callerUnit, error)) << name << ": " << error.ToStdString();

		ibValue v;
		ASSERT_TRUE(callerUnit.GetPropVal(wxT("r"), v)) << name;
		EXPECT_EQ(v.GetInteger(), 7) << name;
		EXPECT_TRUE(reported.m_seen.empty())
			<< name << ": a failure a Try took was reported: " << reported.m_seen.front().m_message.ToStdString();
	}

	// What the Try reads is the failure's own text, as for one raised in the Try itself: the module and the line
	// came in front of it only because the failure had been reported on its way.
	{
		ibCompileCode caller(wxT("caller"), wxT("memory"), false);
		caller.AddContextVariable(wxT("Lib"), unit, false);
		ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // ErrorDescription()
		caller.AddContextVariable(wxT("System"), valueSystem, true);
		ASSERT_TRUE(TryCompile(caller,
			wxT("var r public;\n")
			wxT("function Read(s) { try { return Lib.Helper(s); } except { return ErrorDescription(); } }\n")
			wxT("r = Read(New Structure(\"A\", 1));\n")));
		const auto callerUnitHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& callerUnit = *callerUnitHolder;
		ibString error;
		ASSERT_TRUE(RunBound(caller, callerUnit, error)) << error.ToStdString();
		ibValue v;
		ASSERT_TRUE(callerUnit.GetPropVal(wxT("r"), v));
		EXPECT_EQ(v.GetString(), wxT("Key 'No' not found!"));
	}

	// Nobody takes it: said once, where it happened, with the frames it left.
	{
		ReportedFailures reported;
		ibCompileCode caller(wxT("caller"), wxT("memory"), false);
		caller.AddContextVariable(wxT("Lib"), unit, false);
		ASSERT_TRUE(TryCompile(caller,
			wxT("var r public;\n")
			wxT("function Pass(s) { return Lib.Helper(s); }\n")
			wxT("r = Pass(New Structure(\"A\", 1));\n")));

		const auto callerUnitHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& callerUnit = *callerUnitHolder;
		ibString error;
		EXPECT_FALSE(RunBound(caller, callerUnit, error));
		ASSERT_EQ(reported.m_seen.size(), 1u);
		EXPECT_EQ(reported.m_seen.front().m_line, 1u);   // where it happened: Helper's line, not Pass's call of it
	}

	// The engine's own call has no Try above it to leave the failure to.
	{
		ReportedFailures reported;
		ibValue ret;
		ibValue s;
		{
			ibCompileCode maker(wxT("maker"), wxT("memory"), false);
			ASSERT_TRUE(TryCompile(maker, wxT("var s public; s = New Structure(\"A\", 1);\n")));
			const auto makerUnitHolder = std::make_shared<ibProcUnit>();
			ibProcUnit& makerUnit = *makerUnitHolder;
			ibString error;
			ASSERT_TRUE(RunBound(maker, makerUnit, error)) << error.ToStdString();
			ASSERT_TRUE(makerUnit.GetPropVal(wxT("s"), s));
		}
		ibValue* args[] = { &s };
		EXPECT_THROW(unit->CallAsFunc(unit->FindMethod(wxT("Helper")), ret, args, 1), ibBackendException);
		EXPECT_EQ(reported.m_seen.size(), 1u);
	}
}

TEST(RuntimeTest, RecursiveFactorial) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Fact(n) Public\n")
		wxT("  If n <= 1 Then\n")
		wxT("    Return 1;\n")
		wxT("  EndIf;\n")
		wxT("  Return n * Fact(n - 1);\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret, n(6);
	pu.CallAsFunc(wxT("Fact"), ret, n);
	EXPECT_EQ(ret.GetInteger(), 720);
}

// ===========================================================================
// LINQ Where over a NULL — SQL three-valued (Kleene) semantics in the RAM floor.
// `Undefined <> "North"` is UNKNOWN, so the row is dropped (not kept) — the script
// RAM pipeline now agrees with the SQL push-down / the L3 RAM fold. Without the
// three-valued mode the two-valued `<>` keeps Undefined and Count would be 2.
// ===========================================================================

TEST(RuntimeTest, LinqWhere_NullThreeValuedLogic) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function CountNotNorth() Public\n")
		wxT("  var arr;\n")
		wxT("  arr = New Array;\n")
		wxT("  arr.Add(\"North\");\n")
		wxT("  arr.Add(\"South\");\n")
		wxT("  arr.Add(Null);\n")
		wxT("  Return arr.Where(Function(x) Return x <> \"North\" EndFunction).Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("CountNotNorth"), ret);
	EXPECT_EQ(ret.GetInteger(), 1);   // only "South"; Undefined <> "North" is UNKNOWN -> dropped
}

// The same rule for the FILTER COMPILED INTO THE LOOP — the query block, and the chain since it became a
// loop (2026-09-08). Its comparisons ran two-valued, and the order puts NULL below every value: `where
// x < 500` kept the NULL, while the server dropped it (a goods folder with no price, 26 rows against 25,
// 2026-09-17). The filter's own instructions carry the mode (LINQ_THREE_VALUED_NULL).
namespace {
long CountThroughFilter(const ibString& body)
{
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Filtered() Public\n")
		wxT("  var arr; var q;\n")
		wxT("  arr = New Array;\n")
		wxT("  arr.Add(Null); arr.Add(5); arr.Add(700);\n")
		+ body +
		wxT("EndFunction\n");
	if (!TryCompile(cc, src))
		return -1;
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	if (!TryExecute(pu, cc.m_cByteCode))
		return -2;
	ibValue ret;
	pu.CallAsFunc(wxT("Filtered"), ret);
	return (long)ret.GetInteger();
}
}

TEST(RuntimeTest, LinqBlockWhere_NullIsNotLessThanAValue) {
	EXPECT_EQ(CountThroughFilter(wxT("  q = from x in arr where x < 500 select x;\n  Return q.Count();\n")), 1);
}

TEST(RuntimeTest, LinqBlockWhere_NotOverNullStaysUnknown) {
	EXPECT_EQ(CountThroughFilter(wxT("  q = from x in arr where Not (x >= 500) select x;\n  Return q.Count();\n")), 1);
}

TEST(RuntimeTest, LinqChainWhere_NullIsNotLessThanAValue) {
	EXPECT_EQ(CountThroughFilter(wxT("  Return arr.Where(Function(x) Return x < 500 EndFunction).Count();\n")), 1);
}

// A verb that ends a sequence takes the condition its elements are chosen by: handed over with it and read by none, `Any(fn)`
// was True of every sequence with an element (2026-12-30).
TEST(RuntimeTest, TheVerbThatEndsASequenceChoosesByItsFunction) {
	const ibString nums = wxT("  var nums; nums = New Array(); nums.Add(1); nums.Add(5); nums.Add(7);\n");
	const auto count = [&nums](const ibString& tail) { return CountThroughFilter(nums + wxT("  Return ") + tail + wxT(";\n")); };
	EXPECT_EQ(count(wxT("nums.Count(Function(x) Return x > 4 EndFunction)")), 2);
	EXPECT_EQ(count(wxT("nums.First(Function(x) Return x > 4 EndFunction)")), 5);
	EXPECT_EQ(count(wxT("nums.Last(Function(x) Return x < 6 EndFunction)")), 5);
	EXPECT_EQ(count(wxT("nums.Single(Function(x) Return x > 6 EndFunction)")), 7);
	EXPECT_EQ(count(wxT("?(nums.Any(Function(x) Return x > 9 EndFunction), 1, 0)")), 0);
	EXPECT_EQ(count(wxT("?(nums.Where(Function(x) Return x > 1 EndFunction).Any(Function(x) Return x = 1 EndFunction), 1, 0)")), 0);
}

// An answer of `select { … }` is a table of the columns it names on the day nothing is found too.
TEST(RuntimeTest, AProjectionWithoutRowsIsATableOfItsColumns) {
	EXPECT_EQ(CountThroughFilter(wxT("  var nums; var t; nums = New Array(); nums.Add(1);\n  t = from x in nums where x > 4 select { Q = x, P = x * 2 };\n")
		wxT("  Return t.Count() + t.Columns.Count();\n")), 2);
}

// What holds nothing is no term of a sum, wherever it stands, of an array and of a pipeline alike.
TEST(RuntimeTest, ASumPassesOverWhatHoldsNothing) {
	const ibString nums = wxT("  var nums; nums = New Array(); nums.Add(Null); nums.Add(5); nums.Add(Undefined); nums.Add(7);\n");
	EXPECT_EQ(CountThroughFilter(nums + wxT("  Return nums.Sum();\n")), 12);
	EXPECT_EQ(CountThroughFilter(nums + wxT("  Return nums.Skip(0).Average();\n")), 6);
	EXPECT_EQ(CountThroughFilter(nums + wxT("  Return nums.Select(Function(x) Return x EndFunction).Min();\n")), 5);
}

// A list of values is a list however it is held; a table of one column is that column, and of several no list at all.
TEST(RuntimeTest, InReadsATableOfOneColumnAsItsColumn) {
	const ibString table = wxT("  var t; t = New ValueTable(); t.Columns.AddColumn(\"A\"); t.Add().A = 5; t.Add().A = 7;\n");
	EXPECT_EQ(CountThroughFilter(table + wxT("  Return ?(5 in (t), 1, 0) + ?(6 in (t), 10, 0);\n")), 1);
	EXPECT_ANY_THROW(CountThroughFilter(table + wxT("  t.Columns.AddColumn(\"B\");\n  Return ?(5 in (t), 1, 0);\n")));
}

TEST(RuntimeTest, NotStopsAtAnd) {
	// (Not (1 = 2)) And False — false. Read the old way, Not ((1 = 2) And False), it was true.
	EXPECT_EQ(CountThroughFilter(wxT("  If Not 1 = 2 And False Then Return 1; EndIf;\n  Return 0;\n")), 0);
}

TEST(RuntimeTest, OutsideAFilter_NullStaysBelowEveryValue) {
	// The mark is the filter's, not the language's: a comparison anywhere else keeps the total order a sort needs.
	EXPECT_EQ(CountThroughFilter(wxT("  If Null < 500 Then Return 1; EndIf;\n  Return 0;\n")), 1);
}

// ===========================================================================
// LINQ group WITHOUT A NAME is the answer — the groups themselves — and a clause
// after it has nothing to read. It was refused as "';' expected" on the clause's
// first word, which tells an author who wrote a Select about a semicolon; the
// compiler now says what it is and how to go on (`into <name>`).
// ===========================================================================

TEST(RuntimeTest, LinqClauseAfterAnUnnamedGroup_IsRefusedByName) {
	const ibString head =
		wxT("Function Grouped() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array; rows.Add(1); rows.Add(1); rows.Add(2);\n");
	const ibString tail =
		wxT("  Return q.Count();\n")
		wxT("EndFunction\n");

	ibCompileCode unnamed(wxT("test"), wxT("memory"), false);
	ibString why;
	EXPECT_FALSE(TryCompileNamed(unnamed, head + wxT("  q = from r in rows group r by r select { K = 1 };\n") + tail, why));
	EXPECT_TRUE(why.Contains(wxT("group without a name"))) << why.ToStdString();

	// Named, the query goes on over the groups; unnamed and last, the groups are the answer.
	ibCompileCode named(wxT("test"), wxT("memory"), false);
	EXPECT_TRUE(TryCompileNamed(named, head + wxT("  q = from r in rows group r by r into g select { K = g.Key };\n") + tail, why))
		<< why.ToStdString();
	ibCompileCode terminal(wxT("test"), wxT("memory"), false);
	EXPECT_TRUE(TryCompileNamed(terminal, head + wxT("  q = from r in rows group r by r;\n") + tail, why))
		<< why.ToStdString();
}

// ===========================================================================
// `lock` HOLDS THE BLOCK'S ONE SOURCE, keyed by the `where` right before it (docs/private/record-locks.md). It
// compiles after the source or a where, shared or not; beside a join or a second from, or after a where that is
// not the one right before it, it is refused by name when the module compiles - not found out when it runs.
// ===========================================================================

TEST(RuntimeTest, LinqLock_IsKeyedByTheWhereRightBeforeIt) {
	const ibString head =
		ibT("Function Locked(p) Public\n")
		ibT("  var rows; var other; var q;\n")
		ibT("  rows = New Array; other = New Array;\n");
	const ibString tail =
		ibT("  Return q.Count();\n")
		ibT("EndFunction\n");
	const auto compiles = [&head, &tail](const ibString& query, ibString& why) {
		ibCompileCode code(ibT("test"), ibT("memory"), false);
		return TryCompileNamed(code, head + ibT("  q = ") + query + ibT(";\n") + tail, why);
	};

	ibString why;
	EXPECT_TRUE(compiles(ibT("from r in rows where r.A = p lock select r"), why)) << why.ToStdString();
	EXPECT_TRUE(compiles(ibT("from r in rows where r.A = p lock shared where r.B > 0 select r"), why)) << why.ToStdString();
	EXPECT_TRUE(compiles(ibT("from r in rows lock select r"), why)) << why.ToStdString();

	EXPECT_FALSE(compiles(ibT("from r in rows join o in other on r.A equals o.A lock select r"), why));
	EXPECT_TRUE(why.Contains(ibT("one source"))) << why.ToStdString();
	EXPECT_FALSE(compiles(ibT("from r in rows from o in other lock select r"), why));
	EXPECT_TRUE(why.Contains(ibT("one source"))) << why.ToStdString();
	EXPECT_FALSE(compiles(ibT("from r in rows where r.A = p where r.B = p lock select r"), why));
	EXPECT_TRUE(why.Contains(ibT("right before it"))) << why.ToStdString();
	EXPECT_FALSE(compiles(ibT("from r in rows where r.A = p orderby r.B lock select r"), why));
	EXPECT_TRUE(why.Contains(ibT("right before it"))) << why.ToStdString();
}

// The key is READ off the where's instructions (ibBuildQueryAstFromRange), and the range BEGINS with one of them — the
// read of the row's field. The reader looked from the instruction after the first, as a lambda's body is read past its
// OPER_LFUNC, so `r.A` came back as the cell it lands in, and a live base refused the lock "says none of them"
// (2026-11-26).
TEST(RuntimeTest, LinqLock_ReadsTheFieldItsWhereBeginsWith) {
	ibCompileCode code(ibT("test"), ibT("memory"), false);
	ibString why;
	ASSERT_TRUE(TryCompileNamed(code,
		ibT("Function Locked(p) Public\n")
		ibT("  var rows; var q;\n")
		ibT("  rows = New Array;\n")
		ibT("  q = from r in rows where r.A = p lock select r;\n")
		ibT("  Return q.Count();\n")
		ibT("EndFunction\n"), why)) << why.ToStdString();

	const ibByteCode& bc = *code.m_cByteCode;
	const auto lock = std::find_if(bc.m_listCode.begin(), bc.m_listCode.end(), [](const ibByteUnit& c) {
		return c.m_numOper == OPER_LINQ_LOCK && c.m_param3.m_numIndex != 0;
	});
	ASSERT_NE(lock, bc.m_listCode.end()) << "the block's lock filled in its place";
	const long from = (long)lock->m_param2.m_numIndex;
	const long to   = (long)lock->m_param2.m_numArray;
	ASSERT_LT(from, to) << "keyed by its where";

	ibString refused;
	const std::shared_ptr<ibQueryAstExpr> key =
		ibBuildQueryAstFromRange(bc, from, to, lock->m_param4, bc.m_listCode[(size_t)to].m_param1, &refused);
	ASSERT_NE(key, nullptr) << refused.ToStdString();
	ASSERT_NE(key->m_lhs, nullptr) << ibDescribeQueryAst(key).ToStdString();
	EXPECT_EQ(key->m_lhs->m_kind, ibQueryAstExprKind::Column) << ibDescribeQueryAst(key).ToStdString();
}

// ===========================================================================
// A REFUSAL THAT SAYS WHAT WAS MEANT (2026-11-19). Writing a demo base, an assistant met three that were
// true and no help: a word of the language used as a name ("Identifier expected", or - at the start of a
// statement - the end of the program two lines on), a loop of another language ("Keyword expected To"), a
// function spelled as another language spells it ("Procedure or function not detected"). Each names its case.
// ===========================================================================

TEST(RuntimeTest, AWordOfTheLanguageAsAName_IsRefusedByName) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);

	ibString why;
	ibCompileCode parameter(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(parameter, wxT("Procedure P(from) {\n}\n"), why));
	EXPECT_TRUE(why.Contains(wxT("'from' is a word of the language"))) << why.ToStdString();

	ibCompileCode assigned(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(assigned, wxT("in = 5;\n"), why));
	EXPECT_TRUE(why.Contains(wxT("'in' is a word of the language"))) << why.ToStdString();

	// …and called: a procedure named by it, the call standing above its declaration too.
	ibCompileCode called(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(called, wxT("Procedure Run() {\n\tTake(1);\n}\n"), why));
	EXPECT_TRUE(why.Contains(wxT("'Take' is a word of the language"))) << why.ToStdString();

	// …asked for a member, read as a value, and a word that opens a statement: the refusal was the end of the text, "Error
	// in expression" and "Identifier expected" (2026-12-30).
	for (const wxChar* const text : { wxT("Group.Clear();\n"), wxT("x = Group;\n"), wxT("x = 1 + Group.Count();\n"), wxT("Group = 1;\n") }) {
		ibCompileCode group(wxT("test"), wxT("memory"), false);
		EXPECT_FALSE(TryCompileNamed(group, text, why));
		EXPECT_TRUE(why.Contains(wxT("'Group' is a word of the language"))) << why.ToStdString();
	}
	ibCompileCode opening(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(opening, wxT("from = 1;\n"), why));
	EXPECT_TRUE(why.Contains(wxT("'from' is a word of the language"))) << why.ToStdString();

	// After a dot it is a member's name, as it always was.
	ibCompileCode member(wxT("test"), wxT("memory"), false);
	EXPECT_TRUE(TryCompileNamed(member, wxT("s = 1;\nx = s.To;\n"), why)) << why.ToStdString();
}

// Two words side by side are no statement, and were refused for the '=' they lack (2026-12-30): what they are is said -
// a word of the language misspelled, a call without its brackets, or, for another language's word, those this one has.
TEST_F(BuiltInRuntime, AWordThatOpensNoStatement_IsRefusedWithTheOnesThatDo) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	const auto refusal = [&](const ibString& text, short codeStyle) {
		ibCompileCode::SetCodeStyle(codeStyle);
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		cc.AddContextVariable(wxT("System"), valueSystem, true);
		ibString why;
		EXPECT_FALSE(TryCompileNamed(cc, text, why)) << text.ToStdString();
		return why;
	};
	EXPECT_TRUE(refusal(wxT("If 1 = 2 Then n = 1; ElsIf 1 = 1 Then n = 2; EndIf;"), CODE_VES).Contains(wxT("Keyword expected Elseif")));
	EXPECT_TRUE(refusal(wxT("n = 1;\nif (n == 2) { n = 1; } ElsIf (n == 1) { n = 2; }"), CODE_CES).Contains(wxT("Elseif")));
	EXPECT_TRUE(refusal(wxT("throw \"no such goods\";"), CODE_CES).Contains(wxT("Raise")));
	EXPECT_TRUE(refusal(wxT("Message \"done\";"), CODE_CES).Contains(wxT("Symbol expected '('")));
}

// `Export`, another language's word for it, was read as the body and refused "Symbol expected '='" (2026-12-26, an
// assistant's, run after run): the word this language has there is said.
TEST(RuntimeTest, AnotherLanguagesModifier_IsRefusedWithTheWordThatStandsThere) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;

	ibString why;
	ibCompileCode::SetCodeStyle(CODE_CES);
	ibCompileCode braces(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(braces, wxT("Procedure P() Export {\n\tn = 1;\n}\n"), why));
	EXPECT_TRUE(why.Contains(wxT("Keyword expected Public"))) << why.ToStdString();

	// …what may stand there is taken as it was: a body of one statement.
	ibCompileCode statement(wxT("test"), wxT("memory"), false);
	EXPECT_TRUE(TryCompileNamed(statement, wxT("Var n;\nProcedure P() n = 1;\n"), why)) << why.ToStdString();

	ibCompileCode::SetCodeStyle(CODE_VES);
	ibCompileCode words(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(words, wxT("Procedure P() Export\n\tn = 1;\nEndProcedure\n"), why));
	EXPECT_TRUE(why.Contains(wxT("Keyword expected Public"))) << why.ToStdString();
}

TEST(RuntimeTest, ALoopWithAStep_IsRefusedWithTheLoopThatCounts) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);

	ibString why;
	ibCompileCode cStyle(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(cStyle, wxT("n = 0;\nfor (i = 0; i < 3; i++) {\n\tn = n + i;\n}\n"), why));
	EXPECT_TRUE(why.Contains(wxT("A for loop counts with To"))) << why.ToStdString();

	ibCompileCode each(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(each, wxT("rows = new Array();\nfor each row in rows {\n}\n"), why));
	EXPECT_TRUE(why.Contains(wxT("foreach (row In rows)"))) << why.ToStdString();

	ibCompileCode counting(wxT("test"), wxT("memory"), false);
	EXPECT_TRUE(TryCompileNamed(counting, wxT("n = 0;\nfor (i = 0 To 2) {\n\tn = n + i;\n}\n"), why)) << why.ToStdString();
}

TEST(RuntimeTest, AnUnknownFunction_NamesTheGlobalSpelledSimilarToIt) {
	ibString why;
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(cc, wxT("x = StrFind(\"abc\", \"b\");\n"), why));
	EXPECT_TRUE(why.Contains(wxT("StrFind"))) << why.ToStdString();
	// Every global spelled close to it is offered (String, Find) - Find among them.
	EXPECT_TRUE(why.Contains(wxT("a global function with a similar name: "))) << why.ToStdString();
	EXPECT_TRUE(why.Contains(wxT(": Find")) || why.Contains(wxT(", Find"))) << why.ToStdString();

	// Three are named, the closest first: Month is GetMonth or AddMonth, and further from BegOfMonth and EndOfMonth,
	// which stand before GetMonth among the globals.
	ibCompileCode month(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(month, wxT("x = Month(1);\n"), why));
	EXPECT_TRUE(why.Contains(wxT("GetMonth"))) << why.ToStdString();

	// A name similar to nothing is refused as before, without a list.
	ibCompileCode unknown(wxT("test"), wxT("memory"), false);
	EXPECT_FALSE(TryCompileNamed(unknown, wxT("x = Qwzxv();\n"), why));
	EXPECT_FALSE(why.Contains(wxT("similar name"))) << why.ToStdString();
}

// ⭐ A MEMBER THE VALUE DOES NOT HAVE IS REFUSED NAMING THE VALUE'S TYPE, and its members spelled similar to the one
// asked for (2026-11-19). It was "Aggregate object field not found 'Amout'", which named neither the value nor what it
// has.
TEST(RuntimeTest, AMemberTheValueHasNot_NamesItsTypeAndTheSimilarOnes) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var s = New Structure(\"Amount\", 1);\nvar x = s.Amout;\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString why;
	EXPECT_FALSE(RunBound(cc, pu, why));
	EXPECT_TRUE(why.Contains(wxT("'Amout' is not a member of Structure"))) << why.ToStdString();
	EXPECT_TRUE(why.Contains(wxT("a member with a similar name: Amount"))) << why.ToStdString();
}

// A PROCEDURE ASKED FOR A VALUE IS NAMED: the refusal stood as "Use procedure as function (%s)", its place for the name unfilled.
TEST(RuntimeTest, AProcedureUsedAsAFunctionIsNamed) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var s = New SpreadsheetDocument();\nvar x;\nx = s.Clear();\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString why;
	EXPECT_FALSE(RunBound(cc, pu, why));
	EXPECT_TRUE(why.Contains(wxT("(Clear)"))) << why.ToStdString();
}

// ⭐ A NAME THE VALUE HAS, OF THE OTHER KIND, IS SAID AS SUCH (2026-12-09). A property asked of a value whose METHOD
// bears the name was refused "'Write' is not a member of … - a member with a similar name: Write" - the refusal
// offering the very name it refused.
TEST(RuntimeTest, ANameTheValueHasOfTheOtherKind_SaysWhichKindItIs) {
	{
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc, wxT("var s = New Structure(\"Amount\", 1);\ns.Insert = 1;\n")));
		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		ibString why;
		EXPECT_FALSE(RunBound(cc, pu, why));
		EXPECT_TRUE(why.Contains(wxT("'Insert' is a method of Structure - not a property"))) << why.ToStdString();
		EXPECT_FALSE(why.Contains(wxT("similar name"))) << why.ToStdString();
	}
	{
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc, wxT("var s = New Structure(\"Amount\", 1);\ns.Amount();\n")));
		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		ibString why;
		EXPECT_FALSE(RunBound(cc, pu, why));
		EXPECT_TRUE(why.Contains(wxT("'Amount' is a property of Structure - not a method"))) << why.ToStdString();
	}
}

// ===========================================================================
// LINQ block join — a key with SEVERAL matching inner rows fans out into one
// result row per match, like the `.Join()` executor and SQL. This used to die
// at hash-build time: the block's index was a plain Container, and
// Container::Insert refuses a duplicate key ("Key is already using") — so an
// inner table with repeated join keys (orders per customer) killed the whole
// query. The index now maps a key to a BUCKET of rows.
// ===========================================================================

TEST(RuntimeTest, LinqBlockJoin_DuplicateInnerKeys_FanOut) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function JoinCount() Public\n")
		wxT("  var outer; var inner; var q;\n")
		wxT("  outer = New Array; outer.Add(1); outer.Add(2); outer.Add(3);\n")
		wxT("  inner = New Array; inner.Add(1); inner.Add(1); inner.Add(2);\n")
		wxT("  q = from a in outer join b in inner on a equals b select a;\n")
		wxT("  Return q.Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("JoinCount"), ret);
	// a=1 matches twice, a=2 once, a=3 not at all -> 2 + 1 + 0.
	EXPECT_EQ(ret.GetInteger(), 3);
}

// The block and the `.Join()` method are two spellings of one operation, so
// over the same duplicate-key data they must agree row for row.
TEST(RuntimeTest, LinqBlockJoin_AgreesWithJoinMethod) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function BlockMinusMethod() Public\n")
		wxT("  var outer; var inner; var q; var m;\n")
		wxT("  outer = New Array; outer.Add(1); outer.Add(2); outer.Add(3);\n")
		wxT("  inner = New Array; inner.Add(1); inner.Add(1); inner.Add(2);\n")
		wxT("  q = from a in outer join b in inner on a equals b select a;\n")
		wxT("  m = outer.Join(inner,\n")
		wxT("        Function(o) Return o EndFunction,\n")
		wxT("        Function(i) Return i EndFunction,\n")
		wxT("        Function(o, i) Return o EndFunction);\n")
		wxT("  Return q.Count() - m.Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("BlockMinusMethod"), ret);
	EXPECT_EQ(ret.GetInteger(), 0);
}

// A `where` after a join filters PER JOINED ROW: failing one match takes the
// NEXT match of the same outer row, it does not abandon the outer row. Two
// inner rows share the key and differ in payload; the filter keeps one.
TEST(RuntimeTest, LinqBlockJoin_WhereFiltersPerMatch) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function KeptPayload() Public\n")
		wxT("  var outer; var inner; var s; var q;\n")
		wxT("  outer = New Array; outer.Add(1);\n")
		wxT("  inner = New Array;\n")
		wxT("  s = New Structure; s.Insert(\"K\", 1); s.Insert(\"V\", 1); inner.Add(s);\n")
		wxT("  s = New Structure; s.Insert(\"K\", 1); s.Insert(\"V\", 2); inner.Add(s);\n")
		wxT("  q = from a in outer join b in inner on a equals b.K where b.V > 1 select b.V;\n")
		wxT("  If q.Count() <> 1 Then Return -1; EndIf;\n")
		// `select b.V` answers with the values themselves, as C#'s `select` does (2026-12-16; from
		// 2026-09-08 it was a table whose column the walk named, `q[0].V`).
		wxT("  Return q[0];\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("KeptPayload"), ret);
	EXPECT_EQ(ret.GetInteger(), 2);   // the V=1 match was filtered, the V=2 match survived
}

// Boundary: block `skip` over an EMPTY source always passed — the loop never
// runs, so the function's local count stays low and the guard temp's index
// stays inside the module frame. The marker of where the fixed bug did NOT bite.
// Array.Insert accepts index == size as an APPEND (the valid range is [0,size],
// one wider than element access). This used to be refused by the shared index
// check and there was no way to insert at the very end except Add.
TEST(RuntimeTest, ArrayInsert_AtEnd_Appends) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function InsertEnd() Public\n")
		wxT("  var a; a = New Array; a.Add(1); a.Add(2);\n")
		wxT("  a.Insert(2, 3);\n")            // index == size -> append
		wxT("  a.Insert(0, 0);\n")            // index 0 -> front
		wxT("  Return a.Get(0) * 1000 + a.Get(1) * 100 + a.Get(2) * 10 + a.Get(3);\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("InsertEnd"), ret);
	EXPECT_EQ(ret.GetInteger(), 123);   // [0,1,2,3]
}

// A Map round-trips its keys and values (the redesigned vector + hash
// store), preserves insertion order, and overwrites on `[key] = v`.
TEST(RuntimeTest, ContainerStore_InsertGetOverwriteOrder) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function C() Public\n")
		wxT("  var m; m = New Map;\n")
		wxT("  m.Insert(\"b\", 2); m.Insert(\"a\", 1);\n")
		wxT("  var got; m.Property(\"a\", got);\n")
		wxT("  If got <> 1 Then Return -1; EndIf;\n")
		wxT("  If m.Count() <> 2 Then Return -2; EndIf;\n")
		wxT("  Return got;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("C"), ret);
	EXPECT_EQ(ret.GetInteger(), 1);
}

TEST(RuntimeTest, LinqBlockSkip_EmptySourceProbe) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function EmptySkip() Public\n")
		wxT("  var outer; var q;\n")
		wxT("  outer = New Array;\n")
		wxT("  q = from a in outer skip 1 select a;\n")
		wxT("  Return q.Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("EmptySkip"), ret);
	EXPECT_EQ(ret.GetInteger(), 0);
}

// Block `skip` inside a function, followed by an `If` guard whose comparison
// allocates another typed temp. This was the minimal repro of a latent
// interpreter bug: the module-init pass that pre-stamps MODULE-level types
// walked INTO named-function bodies (it skipped only lambda fences, not FUNC/
// ENDFUNC) and applied a function-local SET_TYPE against the smaller module
// frame — an out-of-range pRefLocVars read (AV). Harmless until a clause like a
// LINQ `skip` grew the function's local count enough to push the index past the
// module frame. Fixed by making the pre-pass step over function bodies too.
TEST(RuntimeTest, LinqBlockSkip_NoJoin) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function AfterPlainSkip() Public\n")
		wxT("  var outer; var q;\n")
		wxT("  outer = New Array; outer.Add(1); outer.Add(2); outer.Add(3);\n")
		wxT("  q = from a in outer skip 1 select a;\n")
		wxT("  If q.Count() <> 2 Then Return -1; EndIf;\n")
		// `select a` answers with the rows themselves: numbers have no properties, so they are an Array
		// of themselves, as C#'s `select a` (2026-12-16; it was a table with a `Value` column).
		wxT("  Return q[0] * 10 + q[1];\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("AfterPlainSkip"), ret);
	EXPECT_EQ(ret.GetInteger(), 23);   // [2,3]: 2*10 + 3
}

// Bisect control: the string-key join WITHOUT the `.Join()` method beside it —
// pins down whether the case test's failure is the mismatch jump or the method.
TEST(RuntimeTest, LinqBlockJoin_StringKeysBlockOnly) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function CaseCountBlock() Public\n")
		wxT("  var outer; var inner; var q;\n")
		wxT("  outer = New Array; outer.Add(\"A\");\n")
		wxT("  inner = New Array; inner.Add(\"a\"); inner.Add(\"A\");\n")
		wxT("  q = from a in outer join b in inner on a equals b select b;\n")
		wxT("  Return q.Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("CaseCountBlock"), ret);
	EXPECT_EQ(ret.GetInteger(), 1);
}

// `skip` after a join counts JOINED rows, not outer ones: dropping one row of
// a fanned-out outer element must keep that element's remaining matches (the
// skip GOTO targets the innermost bucket continue, so it steps per joined row).
TEST(RuntimeTest, LinqBlockJoin_SkipCountsJoinedRows) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function AfterSkip() Public\n")
		wxT("  var outer; var inner; var q;\n")
		wxT("  outer = New Array; outer.Add(1); outer.Add(2);\n")
		wxT("  inner = New Array; inner.Add(1); inner.Add(1); inner.Add(2);\n")
		wxT("  q = from a in outer join b in inner on a equals b skip 1 select a;\n")
		wxT("  If q.Count() <> 2 Then Return -1; EndIf;\n")
		wxT("  Return q[0] * 10 + q[1];\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("AfterSkip"), ret);
	// Joined rows in order: (1,1) (1,1) (2,2); skip 1 keeps the SECOND match of
	// a=1 and the a=2 row. Counting outer rows would have kept only a=2.
	EXPECT_EQ(ret.GetInteger(), 12);
}

// ⚠ THE TABLE A QUERY ANSWERS WITH MUST BE THE SAME SIZE TO EVERY READER, and it has two of them:
// `Count()` on a query result is a LINQ method, so it ITERATES; everything else a table offers —
// indexing, UnloadColumn, Sort, and the grid — asks the MODEL through GetRowCount. A query builds
// its table by putting rows straight into the storage without notifying anybody (procUnitLINQ.cpp,
// TableOfRows, deliberately: notifying per row is O(n²) and cost seventy seconds on 50 000 rows),
// so "did the model come out the same size as the iteration" is exactly the question that
// arrangement has to answer, and nothing was asking it.
TEST(RuntimeTest, LinqResultTable_TheModelIsTheSameSizeAsTheIteration) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function BothSides() Public\n")
		wxT("  var flat; var q;\n")
		wxT("  flat = New Array; flat.Add(3); flat.Add(1); flat.Add(2);\n")
		wxT("  q = from r in flat select { V = r };\n")
		wxT("  Return q.Count() * 100 + q.UnloadColumn(\"V\").Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("BothSides"), ret);
	// 3 rows either way. A 300 here means the iteration sees three rows and the model sees none.
	EXPECT_EQ(ret.GetInteger(), 303);
}

// --- orderby with SEVERAL keys ----------------------------------------------
//
// A second key is not a second sort: `orderby A, B` is ONE ordering whose keys
// are consulted in the order they were written, and B is looked at only where A
// is equal. Sorting twice — once by B, then by A — is a different thing that
// happens to agree when the sort is stable, and reading these as two passes is
// exactly the mistake the wire form has to rule out.
//
// The three below pin the three claims that can each be wrong on their own: the
// tie-break, what `descending` applies to, and that a THIRD key is still
// reached. A single-key case is kept beside them because the multi-key emission
// changed the shape of the one-key emission too (the row now travels on the
// first KEEP only), and nothing else in the suite would have noticed.
TEST(RuntimeTest, LinqOrderBy_SecondKeyBreaksTheTie) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function TwoKeys() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  rows.Add(New Structure(\"A, B\", 2, 1));\n")
		wxT("  rows.Add(New Structure(\"A, B\", 1, 2));\n")
		wxT("  rows.Add(New Structure(\"A, B\", 1, 1));\n")
		wxT("  q = from r in rows orderby r.A, r.B select { V = r.A * 10 + r.B };\n")
		wxT("  If q.Count() <> 3 Then Return -1; EndIf;\n")
		// The column is NAMED here on purpose: what the synthetic name would be is a separate rule
		// with its own tests, and an ordering test should fail for the ordering.
		wxT("  Return q[0].V * 10000 + q[1].V * 100 + q[2].V;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("TwoKeys"), ret);
	// (1,1) (1,2) (2,1) -> 11, 12, 21. By the FIRST key alone the two A=1 rows
	// would have kept the order they were added in, giving 12 before 11.
	EXPECT_EQ(ret.GetInteger(), 111221);
}

TEST(RuntimeTest, LinqOrderBy_DescendingTurnsOnlyItsKey) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function TwoKeysDown() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  rows.Add(New Structure(\"A, B\", 2, 1));\n")
		wxT("  rows.Add(New Structure(\"A, B\", 1, 2));\n")
		wxT("  rows.Add(New Structure(\"A, B\", 1, 1));\n")
		wxT("  q = from r in rows orderby r.A, r.B descending select { V = r.A * 10 + r.B };\n")
		wxT("  If q.Count() <> 3 Then Return -1; EndIf;\n")
		wxT("  Return q[0].V * 10000 + q[1].V * 100 + q[2].V;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("TwoKeysDown"), ret);
	// The direction is the KEY'S it is written after: A ascending, and within
	// A = 1 the larger B first - (1,2) (1,1) (2,1) -> 12, 11, 21. Until 2026-09-21
	// it was one flag for the whole query and turned A round too: 21, 12, 11.
	EXPECT_EQ(ret.GetInteger(), 121121);
}

// Every key its own way, the one in the middle included - `orderby f1, f2
// descending, f3` (Max, 2026-09-21). A key before a comma could not carry a
// direction at all until then.
TEST(RuntimeTest, LinqOrderBy_EachKeyRunsItsOwnWay) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function ThreeWays() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 1, 2));\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 2, 1, 1));\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 2, 2));\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 1, 1));\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 2, 1));\n")
		wxT("  q = from r in rows orderby r.A, r.B descending, r.C select { V = r.A * 100 + r.B * 10 + r.C };\n")
		wxT("  If q.Count() <> 5 Then Return -1; EndIf;\n")
		wxT("  If q[3].V <> 112 Or q[4].V <> 211 Then Return -2; EndIf;\n")
		wxT("  Return q[0].V * 1000000 + q[1].V * 1000 + q[2].V;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("ThreeWays"), ret);
	// A up; within A = 1, B down; within each B, C up again - C is what puts 121
	// before 122, which arrived the other way round: 121, 122, 111, 112, 211.
	EXPECT_EQ(ret.GetInteger(), 121122111);
}

TEST(RuntimeTest, LinqOrderBy_ThirdKeyIsStillConsulted) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function ThreeKeys() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 1, 2));\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 1, 1));\n")
		wxT("  rows.Add(New Structure(\"A, B, C\", 1, 0, 9));\n")
		wxT("  q = from r in rows orderby r.A, r.B, r.C select { V = r.C };\n")
		wxT("  If q.Count() <> 3 Then Return -1; EndIf;\n")
		wxT("  Return q[0].V * 100 + q[1].V * 10 + q[2].V;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("ThreeKeys"), ret);
	// A is equal everywhere, B separates the (1,0,9) row out to the front, and
	// only C tells the remaining two apart: 9, 1, 2.
	EXPECT_EQ(ret.GetInteger(), 912);
}

TEST(RuntimeTest, LinqOrderBy_ASingleKeyStillOrders) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function OneKey() Public\n")
		wxT("  var flat; var q;\n")
		wxT("  flat = New Array; flat.Add(3); flat.Add(1); flat.Add(2);\n")
		wxT("  q = from r in flat orderby r select { V = r };\n")
		wxT("  If q.Count() <> 3 Then Return -1; EndIf;\n")
		wxT("  Return q[0].V * 100 + q[1].V * 10 + q[2].V;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("OneKey"), ret);
	EXPECT_EQ(ret.GetInteger(), 123);
}

// ⭐ `skip` / `take` AFTER `orderby` ARE A WINDOW OVER THE ORDER (2026-11-19). They were counted as the rows
// arrived, so `orderby r descending take 2` kept the first two rows READ and then ordered those: a demo base's
// dashboard listed three rows from the middle where `SELECT TOP 3 … ORDER BY … DESC` gave the top. The largest
// arrive last here, so counting as they arrive cannot pass by luck.
TEST(RuntimeTest, LinqOrderBy_SkipAndTakeCutTheOrder) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Window() Public\n")
		wxT("  var flat; var q; var w;\n")
		wxT("  flat = New Array; flat.Add(1); flat.Add(4); flat.Add(2); flat.Add(5); flat.Add(3); flat.Add(6);\n")
		wxT("  q = from r in flat orderby r descending take 2 select { V = r };\n")
		wxT("  If q.Count() <> 2 Then Return -1; EndIf;\n")
		wxT("  w = from r in flat orderby r skip 1 take 3 select { V = r };\n")
		wxT("  If w.Count() <> 3 Then Return -2; EndIf;\n")
		wxT("  Return q[0].V * 100000 + q[1].V * 10000 + w[0].V * 100 + w[1].V * 10 + w[2].V;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret;
	pu.CallAsFunc(wxT("Window"), ret);
	// The top two of 1..6 are 6, 5; past the first of the order, three are 2, 3, 4. Counted as they arrived
	// it was 4, 1 and 2, 4, 5.
	EXPECT_EQ(ret.GetInteger(), 650234);
}

// Case-sensitivity of string join keys is covered by LinqBlockJoin_StringKeysBlockOnly
// (green): the Container index folds "a"/"A" into one bucket, and the per-match
// OPER_EQ re-check drops the case-fold stranger so only exact-case "A" joins.
// A combined block+method-in-one-function variant was dropped: both spellings
// pass alone (StringKeysBlockOnly, LinqMethodJoin_StringInner), and combining
// two LINQ constructs with string temps in one function hits a separate
// scratch-slot interaction unrelated to the join fan-out.

// AND with a NULL operand: UNKNOWN branches drop the row (comparison three-valued +
// keep-on-TRUE). Two-valued would keep Undefined -> Count 2.
TEST(RuntimeTest, LinqWhere_AndNullThreeValuedLogic) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function CountNeither() Public\n")
		wxT("  var arr;\n")
		wxT("  arr = New Array;\n")
		wxT("  arr.Add(\"North\");\n")
		wxT("  arr.Add(\"South\");\n")
		wxT("  arr.Add(Null);\n")
		wxT("  Return arr.Where(Function(x) Return x <> \"North\" And x <> \"East\" EndFunction).Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
	ibValue ret;
	pu.CallAsFunc(wxT("CountNeither"), ret);
	EXPECT_EQ(ret.GetInteger(), 1);   // South only; Undefined branches are UNKNOWN -> dropped
}

// Kleene NOT: NOT(UNKNOWN) = UNKNOWN -> dropped. `Not (Undefined = "North")` drops the Undefined
// row (two-valued NOT(false)=true would keep it -> Count 2). Also exercises the fence fix: `Not`
// in a lambda used to crash module-init (typed BOOLEAN temp's OPER_SET_TYPE applied to the module
// frame). The boolean-tier OPER_NOT+TYPE_DELTA4 carries the three-valued result.
TEST(RuntimeTest, LinqWhere_NotNullThreeValuedLogic) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function CountNotEqNorth() Public\n")
		wxT("  var arr;\n")
		wxT("  arr = New Array;\n")
		wxT("  arr.Add(\"North\");\n")
		wxT("  arr.Add(\"South\");\n")
		wxT("  arr.Add(Null);\n")
		wxT("  Return arr.Where(Function(x) Return Not (x = \"North\") EndFunction).Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
	ibValue ret;
	pu.CallAsFunc(wxT("CountNotEqNorth"), ret);
	EXPECT_EQ(ret.GetInteger(), 1);   // South only; NOT(Undefined = "North") is UNKNOWN -> dropped
}

// Kleene NOT over AND of unknowns: NOT(UNKNOWN AND UNKNOWN) = NOT(UNKNOWN) = UNKNOWN -> dropped.
// Needs both Kleene AND (UNKNOWN propagates, not collapses to false) and three-valued NOT.
TEST(RuntimeTest, LinqWhere_NotAndNullThreeValuedLogic) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function CountKept() Public\n")
		wxT("  var arr;\n")
		wxT("  arr = New Array;\n")
		wxT("  arr.Add(\"North\");\n")
		wxT("  arr.Add(\"South\");\n")
		wxT("  arr.Add(Null);\n")
		wxT("  Return arr.Where(Function(x) Return Not (x = \"North\" And x <> \"East\") EndFunction).Count();\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
	ibValue ret;
	pu.CallAsFunc(wxT("CountKept"), ret);
	EXPECT_EQ(ret.GetInteger(), 1);   // South only; Undefined -> NOT(UNKNOWN AND UNKNOWN) = UNKNOWN -> dropped
}

// Compound assignment + increment/decrement on a bare variable: x++ / x-- / x += / -= / *= / /=.
// Each is sugar for `x = x <op> rhs` (in-place store). The op= form takes a full expression RHS.
TEST(RuntimeTest, CompoundAssignmentOperators) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Calc() Public\n")
		wxT("  var x;\n")
		wxT("  x = 10;\n")
		wxT("  x += 5;\n")        // 15
		wxT("  x -= 3;\n")        // 12
		wxT("  x *= 2;\n")        // 24
		wxT("  x /= 4;\n")        // 6
		wxT("  x++;\n")           // 7
		wxT("  x--;\n")           // 6
		wxT("  x += 2 * 3;\n")    // 12 — op= takes a full expression
		wxT("  x %= 5;\n")        // 2  — 12 % 5
		wxT("  Return x;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
	ibValue ret;
	pu.CallAsFunc(wxT("Calc"), ret);
	EXPECT_EQ(ret.GetInteger(), 2);
}

// Runtime impls behind the IsNull / ValueIsFilled script builtins. IsNull = TYPE_NULL only;
// ValueIsFilled = !IsEmpty (false for Undefined / NULL / "" / 0). An empty reference is "not filled"
// but NOT IsNull (the composite value model — covered at the query layer; here the primitives).
TEST(RuntimeTest, NullAndFilledBuiltins) {
	const ibValue nul(ibValueTypes::TYPE_NULL), undef, str(ibString(wxT("x"))), emptyStr(ibString(wxT("")));

	EXPECT_TRUE (ibValueSystemFunction::IsNull(nul));
	EXPECT_FALSE(ibValueSystemFunction::IsNull(undef));   // Undefined (TYPE_EMPTY) is NOT a SQL NULL
	EXPECT_FALSE(ibValueSystemFunction::IsNull(str));

	EXPECT_TRUE (ibValueSystemFunction::ValueIsFilled(str));
	EXPECT_FALSE(ibValueSystemFunction::ValueIsFilled(nul));
	EXPECT_FALSE(ibValueSystemFunction::ValueIsFilled(undef));
	EXPECT_FALSE(ibValueSystemFunction::ValueIsFilled(emptyStr));
}

// The two rounding rules differ on an EXACT half only: Round15as20 sends it away from zero, Round15as10
// towards it. Past the half both go away — Round15as10 once took 0.4 of the last place off first, and
// 1.6 came out 1.
TEST(RuntimeTest, RoundModesDifferOnAnExactHalfOnly) {
	const auto round = [](const wchar_t* text, int places, ibRoundMode mode) {
		ibNumber n;
		EXPECT_TRUE(n.FromString(ibString(text)));
		return ibValueSystemFunction::Round(ibValue(n), places, mode).ToString().ToStdString();
	};
	constexpr ibRoundMode away = ibRoundMode::ibRoundMode_Round15as20, towards = ibRoundMode::ibRoundMode_Round15as10;

	EXPECT_EQ(round(L"1.5", 0, away), "2");
	EXPECT_EQ(round(L"-1.5", 0, away), "-2");
	EXPECT_EQ(round(L"1.5", 0, towards), "1");
	EXPECT_EQ(round(L"-1.5", 0, towards), "-1");

	EXPECT_EQ(round(L"1.6", 0, towards), "2");
	EXPECT_EQ(round(L"1.51", 0, towards), "2");
	EXPECT_EQ(round(L"-1.6", 0, towards), "-2");
	EXPECT_EQ(round(L"1.4", 0, towards), "1");

	EXPECT_EQ(round(L"1250.565", 2, towards), "1250.56");
	EXPECT_EQ(round(L"1250.565", 2, away), "1250.57");
	EXPECT_EQ(round(L"1250.566", 2, towards), "1250.57");
	EXPECT_EQ(round(L"1250.5650001", 2, towards), "1250.57");
}

// `+=` on a string concatenates (bare OPER_ADD over strings), same as `s = s + ...`.
TEST(RuntimeTest, CompoundAssignmentStringConcat) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Cat() Public\n")
		wxT("  var s;\n")
		wxT("  s = \"a\";\n")
		wxT("  s += \"b\";\n")
		wxT("  s += \"c\";\n")
		wxT("  Return s;\n")
		wxT("EndFunction\n");
	ASSERT_TRUE(TryCompile(cc, src));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
	ibValue ret;
	pu.CallAsFunc(wxT("Cat"), ret);
	EXPECT_EQ(ret.GetString().ToStdString(), "abc");
}

// ===========================================================================
// Module-level state survives across calls — global variable mutated by
// procedure persists into the next call.
// ===========================================================================

TEST(RuntimeTest, ModuleVariablePersistsAcrossCalls) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	// Valid VES module order: Var declaration, then Procedure declaration,
	// then the module body operator. (A body statement before a declaration is
	// rejected under VES — "Expected program operators".)
	const ibString src =
		wxT("var counter public;\n")
		wxT("Procedure Bump() Public\n")
		wxT("  counter = counter + 1;\n")
		wxT("EndProcedure\n")
		wxT("counter = 0;\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	pu.CallAsProc(wxT("Bump"));
	pu.CallAsProc(wxT("Bump"));
	pu.CallAsProc(wxT("Bump"));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("counter"), v));
	EXPECT_EQ(v.GetInteger(), 3);
}

// // ===========================================================================
// Declared types at RUNTIME — the slot is adjusted through the type factory
//
// The compiler emits OPER_SET_TYPE for a typed declaration; the interpreter
// used to answer it with SetType(GetVTById(clsid)) — the primitive path. Since
// 2026-08-04 a NON-primitive declared type goes through
// ibValueTypeDescription::AdjustValue instead, the same door a stored attribute
// uses on write.
//
// These pin what must NOT change while that door is in the way: a declared
// primitive still holds exactly what it was given (an empty qualifier set means
// "unspecified", not "scale 0"), and writing to the slot twice is ordinary.
// ===========================================================================

TEST(DeclaredTypesRuntime, DeclaredNumberIsNotRounded) {
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Number x public; x = 1.5;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("x"), val));
	EXPECT_EQ(ibValueTypes::TYPE_NUMBER, val.GetType());
	EXPECT_EQ(wxT("1.5"), val.GetString());
}

TEST(DeclaredTypesRuntime, DeclaredBooleanHoldsBoolean) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Boolean flag public; flag = True;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("flag"), val));
	EXPECT_EQ(ibValueTypes::TYPE_BOOLEAN, val.GetType());
	EXPECT_TRUE(val.GetBoolean());
}

TEST(DeclaredTypesRuntime, WritingTwiceIsOrdinary) {
	// The type is applied on every write, so re-application has to be harmless —
	// that is what lets the interpreter skip any "was this adjusted already" flag.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Number x public; x = 1; x = 7;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("x"), val));
	EXPECT_EQ(7, val.GetInteger());
}

// `x in (list)` is asked of the list's elements, beside values or alone - and NOT of it is not true of everything.
TEST(RuntimeTest, InAListAsksItsElements) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Var own; Var a public; Var b public; Var c public; Var d public; Var e public;")
		wxT("own = New Array; own.Add(3); own.Add(5);")
		wxT("a = 5 in (own); b = 4 in (own); c = 4 in (own, 4); d = Not (5 in (own)); e = 3 in (1, 2, 3);")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	const auto isTrue = [&](const wxChar* name) { return pu.GetPropVal(name, val) && val.GetBoolean(); };
	EXPECT_TRUE(isTrue(wxT("a")));
	EXPECT_FALSE(isTrue(wxT("b")));
	EXPECT_TRUE(isTrue(wxT("c")));
	EXPECT_FALSE(isTrue(wxT("d")));
	EXPECT_TRUE(isTrue(wxT("e")));
}

// `Raise` with nothing after it sends on what THIS handler caught - not what failed last: a handler that undoes its work meets failures of its own,
// and one of those went up instead, under the line of the `Raise` (2026-12-27).
TEST(RuntimeTest, RaiseSendsOnWhatItsHandlerCaught) {
	const auto failureOf = [](const wxString& text) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		if (const auto compiled = TryCompile(cc, text); !compiled)
			return std::string("not compiled: ") + compiled.message();
		const auto puHolder = std::make_shared<ibProcUnit>();
		return std::string(TryExecute(*puHolder, cc.m_cByteCode).message());
	};
	const wxString fails = wxT("Procedure Fails() Raise(\"the first\"); EndProcedure\n");
	EXPECT_NE(failureOf(fails + wxT("Try Fails(); Except Raise; EndTry;")).find("the first"), std::string::npos);
	// A failure met and settled inside the handler is not the one it caught.
	EXPECT_NE(failureOf(fails + wxT("Try Fails(); Except Try Raise(\"the second\"); Except EndTry; Raise; EndTry;")).find("the first"), std::string::npos);
	// In the handler of the inner Try it is the inner failure, and past that handler the outer one again.
	EXPECT_NE(failureOf(wxT("Try Raise(\"outer\"); Except Try Raise(\"inner\"); Except Raise; EndTry; EndTry;")).find("inner"), std::string::npos);
	// Through a procedure between them.
	EXPECT_NE(failureOf(fails + wxT("Procedure Passes() Try Fails(); Except Raise; EndTry; EndProcedure\nTry Passes(); Except Raise; EndTry;")).find("the first"), std::string::npos);
}

// …and ErrorDescription() is the words of the failure being handled: a procedure the handler calls has a Try of its own and leaves
// its failure behind with it; one that catches none reads its caller's.
TEST_F(BuiltInRuntime, ErrorDescriptionIsWhatTheHandlerCaught) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // ErrorDescription()
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Var kept public; Var read public; Var twice public;\n")
		wxT("Procedure Settles() Try Raise(\"the second\"); Except EndTry; EndProcedure\n")
		wxT("Function Words() Return ErrorDescription(); EndFunction\n")
		wxT("Try Raise(\"the first\"); Except\n")
		wxT("  Settles(); kept = ErrorDescription(); read = Words(); twice = ErrorDescription();\n")
		wxT("EndTry;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString error;
	ASSERT_TRUE(RunBound(cc, pu, error)) << error.ToStdString();
	for (const wxChar* const name : { wxT("kept"), wxT("read"), wxT("twice") }) {
		ibValue said;
		ASSERT_TRUE(pu.GetPropVal(name, said));
		EXPECT_NE(said.GetString().find(ibString(wxT("the first"))), ibString::npos) << name << ": " << said.GetString().ToStdString();
	}
}

// What the condition picks is read on, as a bracket is: a member of it, an element, a call.
TEST(RuntimeTest, TheChosenValueIsReadOn) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Var first; Var second; Var counted public; Var taken public;")
		wxT("first = New Array; first.Add(3); second = New Array; second.Add(5); second.Add(7);")
		wxT("counted = ?(1 = 2, first, second).Count(); taken = ?(1 = 1, first, second)[0] + 1;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("counted"), val));
	EXPECT_EQ(val.GetInteger(), 2);
	ASSERT_TRUE(pu.GetPropVal(wxT("taken"), val));
	EXPECT_EQ(val.GetInteger(), 4);
}

// A value the variable's class does not take is refused before it is written: what stood there stands.
TEST(DeclaredTypesRuntime, ARefusedValueIsNotWritten) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Array rows public; Var refused public; Var held public;")
		wxT("rows = New Array; rows.Add(7); refused = False;")
		wxT("Try rows = 5; Except refused = True; EndTry;")
		wxT("held = rows.Count();")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("refused"), val));
	EXPECT_TRUE(val.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("held"), val));
	EXPECT_EQ(1, val.GetInteger());
}

TEST(DeclaredTypesRuntime, ADeclaredNumberComputesToANumber) {
	// The typed arithmetic wrote the figure and not the type: the sum of a declared Number read back as
	// Undefined (2026-09-17). The result of every typed number operation is a number (MakeNumberValue).
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Number y; var z public; y = 5; z = y + 1;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("z"), val));
	EXPECT_EQ(ibValueTypes::TYPE_NUMBER, val.GetType());
	EXPECT_EQ(6, val.GetInteger());
}

TEST(DeclaredTypesRuntime, ATypedParameterComputes) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function Inc(Number x) Public\n")
		wxT("  Return x + 1;\n")
		wxT("EndFunction\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret, arg(7);
	pu.CallAsFunc(wxT("Inc"), ret, arg);
	EXPECT_EQ(ibValueTypes::TYPE_NUMBER, ret.GetType());
	EXPECT_EQ(8, ret.GetInteger());
}

TEST(DeclaredTypesRuntime, ValComesBeforeTheType) {
	// `[Val] [Type] name` — neither `Val Number x` nor `Number Val x` compiled before 2026-09-17.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function Twice(Val Number x) Public\n")
		wxT("  Return x * 2;\n")
		wxT("EndFunction\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue ret, arg(7);
	pu.CallAsFunc(wxT("Twice"), ret, arg);
	EXPECT_EQ(14, ret.GetInteger());
}

TEST(DeclaredTypesRuntime, AValueClassTypeTakesItsOwnValue) {
	// A declared type with no typed tier is checked where the value arrives, not at compile time: the
	// compile-time check refused every assignment to it ("Bad value type").
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Array rows public; rows = New Array; rows.Add(1);")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("rows"), val));
	EXPECT_EQ(wxT("Array"), val.GetClassName());
}

TEST(DeclaredTypesRuntime, AValueClassTypeRefusesAnotherValue) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("Array rows; rows = 5;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	EXPECT_FALSE(TryExecute(pu, cc.m_cByteCode));
}

TEST(RuntimeTest, NewAsAStatementPassesItsArguments) {
	// The argument loop pushed the moved-from constructor instruction instead of the argument's, so the
	// constructor ran with no arguments: `New Structure("a", 1);` raised that its first argument was missing.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("New Structure(\"a\", 1);")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	EXPECT_TRUE(TryExecute(pu, cc.m_cByteCode));
}

TEST(RuntimeTest, NewIsReadOnLikeAnyValue) {
	// What is written after `new Class(…)` - a method, a property, an index - was refused: "Keyword or
	// identifier expected" (#646). A new object is a value, and the chain after it is the one after a variable.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var count public; var field public; var inner public; var element public;\n")
		wxT("count = new Array(3).Count();\n")
		wxT("field = New Structure(\"A, B\", 1, 2).B;\n")
		wxT("inner = new Structure(\"A\", new Array(2)).A.Count();\n")
		wxT("element = new Array(3)[2];")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("count"), val));
	EXPECT_EQ(val.GetInteger(), 3);
	ASSERT_TRUE(pu.GetPropVal(wxT("field"), val));
	EXPECT_EQ(val.GetInteger(), 2);
	ASSERT_TRUE(pu.GetPropVal(wxT("inner"), val));
	EXPECT_EQ(val.GetInteger(), 2);
	ASSERT_TRUE(pu.GetPropVal(wxT("element"), val));
	EXPECT_EQ(val.GetType(), ibValueTypes::TYPE_EMPTY);
}

TEST_F(BuiltInRuntime, StrSplitCutsAtEachSeparatorCharacter) {
	// A line of a "|"-separated export was cut with Find and Mid by hand: there was no StrSplit (#646).
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // the global API, as a host binds it
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc, wxT("var fields public; var blank public; var kept public; var mixed public; var whole public; var empty public;\n")
		wxT("fields = StrSplit(\"2020-01-02|Client 1|5\", \"|\");\n")
		wxT("blank = StrSplit(\"a||b|\", \"|\");\n")
		wxT("kept = StrSplit(\"a||b|\", \"|\", false);\n")
		wxT("mixed = StrSplit(\"a,b;c\", \",;\");\n")
		wxT("whole = StrSplit(\"abc\", \"|\");\n")
		wxT("empty = StrSplit(\"\", \"|\", false);")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	const auto parts = [&pu](const ibString& name) {
		std::vector<ibString> answer;
		ibValue array;
		if (!pu.GetPropVal(name, array))
			return answer;
		ibValue count;
		ibValue* noParams[1] = { nullptr };
		const long countAt = array.FindMethod(wxT("Count"));
		const long getAt = array.FindMethod(wxT("Get"));
		if (countAt < 0 || getAt < 0 || !array.CallAsFunc(countAt, count, noParams, 0))
			return answer;
		for (int i = 0; i < count.GetInteger(); ++i) {
			ibValue index{ ibNumber(i) }, part;   // braces: `index(ibNumber(i))` declares a function
			ibValue* params[1] = { &index };
			if (array.CallAsFunc(getAt, part, params, 1))
				answer.push_back(part.GetString());
		}
		return answer;
	};
	EXPECT_EQ(parts(wxT("fields")), (std::vector<ibString>{ wxT("2020-01-02"), wxT("Client 1"), wxT("5") }));
	EXPECT_EQ(parts(wxT("blank")), (std::vector<ibString>{ wxT("a"), wxT(""), wxT("b"), wxT("") }));
	EXPECT_EQ(parts(wxT("kept")), (std::vector<ibString>{ wxT("a"), wxT("b") }));
	EXPECT_EQ(parts(wxT("mixed")), (std::vector<ibString>{ wxT("a"), wxT("b"), wxT("c") }));
	EXPECT_EQ(parts(wxT("whole")), (std::vector<ibString>{ wxT("abc") }));
	EXPECT_TRUE(parts(wxT("empty")).empty());
}

TEST_F(BuiltInRuntime, StrTemplateConcatStartsAndEnds) {
	// A message was put together by a chain of StrReplace and a list joined by a loop: there was no StrTemplate and no
	// StrConcat (#342). A place with no value is refused by name; StrStartsWith / StrEndsWith ask as Find asks.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // the global API, as a host binds it
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc, wxT("var filled public; var digit public; var percent public; var joined public; var bare public;\n")
		wxT("var starts public; var cased public; var ends public; var refused public;\n")
		wxT("filled = StrTemplate(\"%1 owes %2\", \"Client 1\", 5);\n")
		wxT("digit = StrTemplate(\"%(1)0 of 100%\", 5);\n")
		wxT("percent = StrTemplate(\"%%1 is %1\", \"one\");\n")
		wxT("joined = StrConcat(StrSplit(\"a|b|c\", \"|\"), \", \");\n")
		wxT("bare = StrConcat(StrSplit(\"a|b\", \"|\"));\n")
		wxT("starts = StrStartsWith(\"Invoice 7\", \"Invoice\");\n")
		wxT("cased = StrStartsWith(\"Invoice 7\", \"invoice\");\n")
		wxT("ends = StrEndsWith(\"Invoice 7\", \" 7\");\n")
		wxT("Try\n")
		wxT("  StrTemplate(\"%1 and %2\", \"one\");\n")
		wxT("Except\n")
		wxT("  refused = ErrorDescription();\n")
		wxT("EndTry;")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	const auto read = [&pu](const ibString& name) {
		ibValue value;
		pu.GetPropVal(name, value);
		return value;
	};
	EXPECT_EQ(read(wxT("filled")).GetString(), ibString(wxT("Client 1 owes 5")));
	EXPECT_EQ(read(wxT("digit")).GetString(), ibString(wxT("50 of 100%"))) << "%(1) is the place a digit follows; a bare % stays";
	EXPECT_EQ(read(wxT("percent")).GetString(), ibString(wxT("%1 is one")));
	EXPECT_EQ(read(wxT("joined")).GetString(), ibString(wxT("a, b, c")));
	EXPECT_EQ(read(wxT("bare")).GetString(), ibString(wxT("ab"))) << "no separator - nothing between";
	EXPECT_TRUE(read(wxT("starts")).GetBoolean());
	EXPECT_FALSE(read(wxT("cased")).GetBoolean()) << "the case counts, as Find's";
	EXPECT_TRUE(read(wxT("ends")).GetBoolean());
	EXPECT_NE(read(wxT("refused")).GetString().find(ibString(wxT("%2"))), ibString::npos) << "the place with no value is named";
}

TEST_F(BuiltInRuntime, FillPropertyValuesCopiesWhatBothSidesHave) {
	// There was no FillPropertyValues (#300): a ported module filled a structure field by field. With no list it
	// fills what the source has and the receiver takes; a list names exactly what is filled; exclude leaves out
	// what it names, found as the source finds a name - whatever its case. Nothing is added to the receiver.
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // the global API, as a host binds it
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc, wxT("var all public; var listed public; var excluded public;\n")
		wxT("var src = New Structure(\"Code, Description, Price\", \"001\", \"Bolt\", 5);\n")
		wxT("all = New Structure(\"Description, Price, Comment\", \"\", 0, \"kept\");\n")
		wxT("FillPropertyValues(all, src);\n")
		wxT("listed = New Structure(\"Description, Price\", \"\", 0);\n")
		wxT("FillPropertyValues(listed, src, \" Price ,\");\n")
		wxT("excluded = New Structure(\"Description, Price\", \"\", 0);\n")
		wxT("FillPropertyValues(excluded, src, , \"price\");")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	const auto field = [&pu](const ibString& name, const ibString& property) {
		ibValue holder, value;
		if (pu.GetPropVal(name, holder)) {
			const long at = holder.FindProp(property);
			if (at >= 0)
				holder.GetPropVal(at, value);
		}
		return value;
	};
	const auto has = [&pu](const ibString& name, const ibString& property) {
		ibValue holder;
		return pu.GetPropVal(name, holder) && holder.FindProp(property) >= 0;
	};
	EXPECT_EQ(field(wxT("all"), wxT("Description")).GetString(), ibString(wxT("Bolt")));
	EXPECT_EQ(field(wxT("all"), wxT("Price")).GetInteger(), 5);
	EXPECT_EQ(field(wxT("all"), wxT("Comment")).GetString(), ibString(wxT("kept")));   // the source has none
	EXPECT_FALSE(has(wxT("all"), wxT("Code")));                                         // and nothing is added
	EXPECT_EQ(field(wxT("listed"), wxT("Description")).GetString(), ibString());
	EXPECT_EQ(field(wxT("listed"), wxT("Price")).GetInteger(), 5);
	EXPECT_EQ(field(wxT("excluded"), wxT("Description")).GetString(), ibString(wxT("Bolt")));
	EXPECT_EQ(field(wxT("excluded"), wxT("Price")).GetInteger(), 0);

	// A name the list gives is asked for: one the receiver or the source does not have is refused, as
	// `receiver.Name = source.Name` would be.
	for (const ibString text : {
		wxT("var a = New Structure(\"A\", 1); var b = New Structure(\"B\", 2); FillPropertyValues(b, a, \"A\");"),
		wxT("var a = New Structure(\"A\", 1); var b = New Structure(\"A\", 2); FillPropertyValues(b, a, \"Z\");") }) {
		ibCompileCode refused(wxT("test"), wxT("memory"), false);
		refused.AddContextVariable(wxT("System"), valueSystem, true);
		ASSERT_TRUE(TryCompile(refused, text)) << text;
		const auto runHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& run = *runHolder;
		ibString refusal;
		EXPECT_FALSE(RunBound(refused, run, refusal)) << text;
	}
}

TEST_F(BuiltInRuntime, NumberTakesTheWholeTextOrRefuses) {
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	// Number("234,8") answered 234 and Number("12x") 12, without a word: the parse read the number the text
	// begins with (#646). What is left over after the number is a refusal. The comma is the language's: it divides the
	// digits in English, spoken here, and is no space's place (test_value.cpp has the languages).
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // the global API, as a host binds it
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc, wxT("var point public; var blanks public; var grouped public;\n")
		wxT("point = Number(\"-1.5e2\");\n")
		wxT("blanks = Number(\" 42 \");\n")
		wxT("grouped = Number(\"1,234,567.5\");")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("point"), val));
	EXPECT_EQ(val.GetNumber(), ibNumber(-150));
	ASSERT_TRUE(pu.GetPropVal(wxT("blanks"), val));
	EXPECT_EQ(val.GetInteger(), 42);
	ASSERT_TRUE(pu.GetPropVal(wxT("grouped"), val));
	EXPECT_EQ(val.GetNumber(), ibNumber(ibString(wxT("1234567.5"))));

	for (const ibString text : { wxT("var x; x = Number(\"234,\");"), wxT("var x; x = Number(\"12x\");"),
		wxT("var x; x = Number(\"1 2\");"), wxT("var x; x = Number(\"12 3456\");") }) {
		ibCompileCode refused(wxT("test"), wxT("memory"), false);
		refused.AddContextVariable(wxT("System"), valueSystem, true);
		ASSERT_TRUE(TryCompile(refused, text)) << text;
		const auto runHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& run = *runHolder;
		ibString refusal;
		EXPECT_FALSE(RunBound(refused, run, refusal)) << text;
	}
}

TEST(RuntimeTest, NewAsAStatementIsReadOnToo) {
	// The statement that starts with `new` takes the same chain: the array is made and added to, nothing kept.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("new Array(2).Add(1);")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	EXPECT_TRUE(TryExecute(pu, cc.m_cByteCode));
}

TEST(RuntimeTest, AMissingPropertyNamedLikeAGlobalFunctionIsAMissingProperty) {
	// `P.Type` on a value with no Type was answered "'Type' is a global function - it is not a member of this
	// value" (#365): it read as the compiler taking `.Type` for a call of Type(). After a dot a READ or a WRITE is
	// a property, whatever it is named; the global-function sentence is for a CALL, `x.ValueIsFilled()`.
	const auto raised = [](const wxChar* src) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ibString error;
		EXPECT_TRUE(TryCompileNamed(cc, src, error)) << error.ToStdString();
		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		try {
			pu.Execute(cc.m_cByteCode);
		}
		catch (const ibBackendException& err) {
			return err.GetErrorDescription();
		}
		return ibString();
	};

	// A property that is there is read, however it is named.
	{
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(cc, wxT("var t public; var p; p = New Structure(\"Type, Date\", 1, 2); t = p.Type * 10 + p.Date;\n")));
		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));
		ibValue val;
		ASSERT_TRUE(pu.GetPropVal(wxT("t"), val));
		EXPECT_EQ(val.GetInteger(), 12);
	}

	const ibString read = raised(wxT("var t; var p; p = New Structure(\"A\", 1); t = p.Type;\n"));
	EXPECT_TRUE(read.Contains(wxT("'Type'"))) << read.ToStdString();
	EXPECT_FALSE(read.Contains(wxT("global function"))) << read.ToStdString();

	const ibString written = raised(wxT("var p; p = New Structure(\"A\", 1); p.Date = 2;\n"));
	EXPECT_TRUE(written.Contains(wxT("'Date'"))) << written.ToStdString();
	EXPECT_FALSE(written.Contains(wxT("global function"))) << written.ToStdString();

	// A call still says what a global function is.
	const ibString called = raised(wxT("var t; var p; p = New Structure(\"A\", 1); t = p.ValueIsFilled();\n"));
	EXPECT_TRUE(called.Contains(wxT("global function"))) << called.ToStdString();
}

TEST(RuntimeTest, AFunctionWinsOverAVariableOfItsName) {
	// Names are read whatever their case, so `before = Before();` had the variable hide the module's function and
	// the run failed with "value is not a callable function" (#646). The function wins, as a system one already did,
	// declared above or below the call; a variable no function is named after is still called.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function Before()\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n")
		wxT("Function Run()\n")
		wxT("  var before; before = Before();\n")
		wxT("  var after; after = After();\n")
		wxT("  Return before * 10 + after;\n")
		wxT("EndFunction\n")
		wxT("Function After()\n")
		wxT("  Return 2;\n")
		wxT("EndFunction\n")
		wxT("var result public; var called public; var f;\n")
		wxT("result = Run();\n")
		wxT("f = Function() Return 7; EndFunction;\n")
		wxT("called = f();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue val;
	ASSERT_TRUE(pu.GetPropVal(wxT("result"), val));
	EXPECT_EQ(val.GetInteger(), 12);
	ASSERT_TRUE(pu.GetPropVal(wxT("called"), val));
	EXPECT_EQ(val.GetInteger(), 7);
}
// ===========================================================================
// A CLOSURE WRITING BACK INTO ITS CAPTURED SLOT
//
// `i = i + 1` inside a lambda, where `i` belongs to the enclosing function's
// frame — a cell the lambda took. It is the one assignment whose destination is NOT in the
// current frame, so it is the one that tells whether writing an operation's
// result straight into its destination (compileCode.cpp, EmitAssign) survives
// the outer-frame walk — every other assignment resolves through
// `pRefLocVars[idx]` and would pass either way.
//
// Found by running tests/scripts/test_closure_counter.txt, which had never been
// executed by anything: the whole closure suite tested that such a module
// COMPILES.
// ===========================================================================

TEST(RuntimeTest, ClosureWritesBackIntoItsCapturedSlot) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function MakeCounter()\n")
		wxT("  var i; i = 0;\n")
		wxT("  Return Function()\n")
		wxT("           i = i + 1;\n")
		wxT("           Return i;\n")
		wxT("         EndFunction;\n")
		wxT("EndFunction\n")
		// `public` because GetPropVal reads EXPORT vars only — a plain module var
		// is private to the module and invisible to a host by design.
		wxT("var c public; var a public; var b public;\n")
		wxT("c = MakeCounter();\n")
		wxT("a = c();\n")
		wxT("b = c();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue valA, valB;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), valA));
	ASSERT_TRUE(pu.GetPropVal(wxT("b"), valB));

	// The point is the SECOND call: a counter that always answers 1 has a live
	// lambda and a dead capture.
	EXPECT_EQ(valA.GetInteger(), 1);
	EXPECT_EQ(valB.GetInteger(), 2);
}

// ===========================================================================
// A LAMBDA TAKES THE VARIABLES IT REFERENCES, NOT THE FRAME (2026-11-03)
//
// It took the frame whole, and with it every variable of the frame. A lambda
// stored in a variable of that frame was then a ring nothing released, and an
// Excel object beside it outlived `Quit` until the thread ended (leak6.ces in
// the session that found it). What a lambda keeps is read off the lambda: its
// first rung is what it took from Make's frame, and `big` is not in it.
// ===========================================================================

TEST(RuntimeTest, ALambdaTakesOnlyTheVariablesItReferences) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var none public; var one public; var sum public;\n")
		wxT("Function Make()\n")
		wxT("  var big; big = 7;\n")
		wxT("  var small; small = 5;\n")
		wxT("  none = Function(x) Return x EndFunction;\n")
		wxT("  one = Function(x) Return x + small EndFunction;\n")
		wxT("EndFunction\n")
		wxT("Make();\n")
		wxT("sum = one(1);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue none, one, sum;
	ASSERT_TRUE(pu.GetPropVal(wxT("none"), none));
	ASSERT_TRUE(pu.GetPropVal(wxT("one"), one));
	ASSERT_TRUE(pu.GetPropVal(wxT("sum"), sum));
	EXPECT_EQ(sum.GetInteger(), 6) << "the lambda lost 'small' when Make's frame ended";

	const ibValueFunction* const takesNothing = AsFunction(none);
	const ibValueFunction* const takesSmall = AsFunction(one);
	ASSERT_NE(takesNothing, nullptr);
	ASSERT_NE(takesSmall, nullptr);
	ASSERT_EQ(takesNothing->CapturedDepth(), 1u) << "one rung: Make's frame";
	ASSERT_EQ(takesSmall->CapturedDepth(), 1u);

	EXPECT_EQ(takesNothing->CapturedAt(0)->GetLocalCount(), 0)
		<< "a lambda that references nothing took Make's variables";

	// `small` is taken, `big` is not — by the slots Make's own table gives them.
	const ibRunCaptureContext* const rung = takesSmall->CapturedAt(0);
	ASSERT_NE(rung->m_currentFunction, nullptr);
	// Not `small`: <windows.h> (rpcndr.h) defines it as `char`.
	long bigSlot = -1, smallSlot = -1;
	for (const auto& local : rung->m_currentFunction->m_listLocals) {
		if (local.m_strRealName.IsSameAs(wxT("big"), false)) bigSlot = local.m_slotIndex;
		if (local.m_strRealName.IsSameAs(wxT("small"), false)) smallSlot = local.m_slotIndex;
	}
	ASSERT_GE(bigSlot, 0);
	ASSERT_GE(smallSlot, 0);
	ASSERT_LT(smallSlot, rung->GetLocalCount());
	EXPECT_NE(rung->m_pRefLocVars[smallSlot], &rung->m_pLocVars[smallSlot]) << "'small' was not taken";
	EXPECT_EQ(rung->m_pRefLocVars[smallSlot]->GetInteger(), 5);
	EXPECT_TRUE(bigSlot >= rung->GetLocalCount() || rung->m_pRefLocVars[bigSlot] == &rung->m_pLocVars[bigSlot])
		<< "'big' was taken though nothing references it";
}

// ===========================================================================
// A SLOT HOLDING A REFERENCE THAT RECEIVES A STRING SUM RELEASES IT ONCE
//
// CHECK_READONLY (procUnit.cpp) released the destination's reference and left
// its tag and pointer in place; the string branch of AddValue then cleared the
// destination again and released the SAME reference a second time. An object a
// variable still held was freed under it - the three corpus scripts the address
// sanitizer stopped on (test_closure_iterator, test_closure_linq,
// test_linq_chain_extended). The probe counts its own destruction, so the second
// release shows in any build, with a sanitizer or without.
// ===========================================================================

namespace {
class ReleaseProbe : public ibValue {
public:
	explicit ReleaseProbe(int* destroyed)
		: ibValue(ibValueTypes::TYPE_VALUE, false), m_destroyed(destroyed) {}
	~ReleaseProbe() override { ++*m_destroyed; }
private:
	int* m_destroyed;
};
} // namespace

TEST(RuntimeTest, AStringSumIntoASlotHoldingAReferenceReleasesItOnce) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var keep public; var slot public;\n")
		wxT("Procedure Run() Public\n")
		wxT("  slot = keep;\n")
		wxT("  slot = \"n=\" + 1;\n")
		wxT("EndProcedure\n")));

	// Before the unit: the unit's frame releases the probe when it ends, and the probe counts into this.
	int destroyed = 0;
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ASSERT_TRUE(pu.SetPropVal(wxT("keep"), ibValue(static_cast<ibValue*>(new ReleaseProbe(&destroyed)))));
	pu.CallAsProc(wxT("Run"));

	EXPECT_EQ(destroyed, 0) << "released by the slot that stopped holding it, and once more";
	ibValue slot;
	ASSERT_TRUE(pu.GetPropVal(wxT("slot"), slot));
	EXPECT_EQ(slot.GetString(), ibString(wxT("n=1")));
}

// ===========================================================================
// AN ASSIGNMENT MOVES ITS TEMPORARY (2026-11-03)
//
// `slot = Source.Next` reads the value into a temporary, and the assignment
// COPIED it, so the temporary held the object until the frame ended:
// `slot = Undefined` let go of one holder of two. An out-of-process Excel stayed
// alive that way after `Quit` (excelclosure3.ces in the session that found it).
// The module's frame is still alive when the test looks — a temporary that kept
// the probe would be in it.
// ===========================================================================

namespace {
// A probe a chain can go through: `Value` answers 7.
class ProbeLink : public ReleaseProbe {
public:
	explicit ProbeLink(int* destroyed) : ReleaseProbe(destroyed) {}
	long FindProp(const ibString& strPropName) const override {
		return strPropName.IsSameAs(wxT("Value"), false) ? 0 : wxNOT_FOUND;
	}
	bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		pvarPropVal = 7;
		return true;
	}
};

// Answers a new probe each time `Next` is read, and a new link each time `Link` is.
class ProbeSource : public ibValue {
public:
	explicit ProbeSource(int* destroyed)
		: ibValue(ibValueTypes::TYPE_VALUE, false), m_destroyed(destroyed) {}
	long FindProp(const ibString& strPropName) const override {
		if (strPropName.IsSameAs(wxT("Next"), false)) return 0;
		if (strPropName.IsSameAs(wxT("Link"), false)) return 1;
		return wxNOT_FOUND;
	}
	bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		if (lPropNum == 1)
			pvarPropVal = ibValue(static_cast<ibValue*>(new ProbeLink(m_destroyed)));
		else
			pvarPropVal = ibValue(static_cast<ibValue*>(new ReleaseProbe(m_destroyed)));
		return true;
	}
private:
	int* m_destroyed;
};
} // namespace

// A NAME OF THE SCOPE THAT IS ONLY READ is refused where it is assigned, not when the line runs: names take no notice of
// case, so `goods = New Array()` in a document with a section Goods is that section (2026-12-29). A barcode stands in for
// the object: its Text is read, its ShowText is written.
TEST(RuntimeTest, AReadOnlyNameOfTheScope_IsNotAssigned) {
	ibValuePtr<ibValueBarcode> object(new ibValueBarcode());
	const auto compiles = [&](const ibString& code, ibString& why) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		cc.AddContextVariable(wxT("ThisObject"), object, true);
		return TryCompileNamed(cc, code, why);
	};

	ibString why;
	EXPECT_FALSE(compiles(wxT("text = 1;\n"), why));
	EXPECT_TRUE(why.Contains(wxT("text"))) << why.ToStdString();

	EXPECT_TRUE(compiles(wxT("mine = Text; ShowText = True;\n"), why)) << why.ToStdString();
	EXPECT_TRUE(compiles(wxT("Var text; text = 1;\n"), why)) << "a variable of its own - " << why.ToStdString();

	// …and so is a name bound to ANOTHER module, a shared module's in every one under it: `money = 5` beside a shared module
	// Money was met when it ran, and in a shared module by an application that did not start (2026-12-30). The module it is
	// bound to may give it anew.
	ibCompileCode above(wxT("above"), wxT("memory"), false);
	above.AddContextVariable(wxT("Money"), object, false);
	ASSERT_TRUE(TryCompileNamed(above, wxT("Money = Money;\n"), why)) << why.ToStdString();
	const auto under = [&](const ibString& code, ibString& said) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		cc.SetParent(above.m_cByteCode);
		return TryCompileNamed(cc, code, said);
	};
	EXPECT_FALSE(under(wxT("money = 5;\n"), why));
	EXPECT_TRUE(why.Contains(wxT("money"))) << why.ToStdString();
	EXPECT_TRUE(under(wxT("Var money; money = 5;\n"), why)) << "a variable of its own - " << why.ToStdString();
}

TEST(RuntimeTest, AnAssignmentMovesItsTemporary) {
	int destroyed = 0;
	ibValuePtr<ProbeSource> source(new ProbeSource(&destroyed));
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	cc.AddContextVariable(wxT("Source"), source, false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var held = Source.Next;\n")
		wxT("var slot public;\n")
		wxT("held = Undefined;\n")
		wxT("slot = Source.Next;\n")
		wxT("slot = Undefined;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString error;
	ASSERT_TRUE(RunBound(cc, pu, error)) << error.ToStdString();
	EXPECT_EQ(destroyed, 2) << "a temporary still holds what an assignment or a declaration took from it";
}

// ===========================================================================
// A LINK OF A CHAIN LETS GO OF THE LINK BEFORE (2026-11-03)
//
// `Source.Link.Value` reads the link into a temporary and the value out of it;
// the link stayed in the temporary until the frame ended. That is how
// `Excel.Workbooks.Count` kept a Workbooks, and with it Excel, alive after
// `Quit` (excelclosure3.ces). The module's frame is alive when the test looks.
// ===========================================================================

TEST(RuntimeTest, AChainLetsGoOfTheLinkBefore) {
	int destroyed = 0;
	ibValuePtr<ProbeSource> source(new ProbeSource(&destroyed));
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	cc.AddContextVariable(wxT("Source"), source, false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var n public;\n")
		wxT("n = Source.Link.Value;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString error;
	ASSERT_TRUE(RunBound(cc, pu, error)) << error.ToStdString();
	EXPECT_EQ(destroyed, 1) << "a temporary still holds the link the chain went through";
	ibValue n;
	ASSERT_TRUE(pu.GetPropVal(wxT("n"), n));
	EXPECT_EQ(n.GetInteger(), 7);
}

// ===========================================================================
// A BUILT-IN GLOBAL CALLED WITH FEWER ARGUMENTS THAN IT DECLARES
//
// `Message` declares two parameters (text, status) and every script passes one.
// A call emits one argument opcode per DECLARED parameter, so the missing tail
// is padded with the DEF_VAR_DEFAULT sentinel — a NEGATIVE index that the
// OPER_SETCONST branch of OPER_CALL_METHOD used to hand straight to the const
// pool, walking off the vector.
//
// Nothing caught it because nothing in tests/ had ever EXECUTED a built-in
// global — the suites bound them so scripts would compile, and stopped there.
// Found by running tests/scripts/*.txt for the first time.
// ===========================================================================

TEST_F(BuiltInRuntime, ABuiltInGlobalTakesFewerArgumentsThanItDeclares) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	// The host binds the global API as a transparent scope, exactly as
	// coderunner and the corpus do. It must outlive the ProcUnit.
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc, wxT("Message(\"boom\");")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	EXPECT_TRUE(RunBound(cc, pu, strError))
		<< "an omitted optional argument must leave the slot empty, not index the const pool with -2 — "
		<< strError.ToStdString();
}

// ===========================================================================
// A BUILT-IN FUNCTION AS THE ARGUMENT OF A BUILT-IN PROCEDURE
//
// `Message(Sqrt(16))` — two context-method calls, the inner one supplying the
// outer one's argument. It access-violates: not a raised error, a hardware
// fault, which no `catch (...)` in a host will stop.
//
// Found by tests/scripts/test_math_suite.txt, whose first sixteen lines run and
// whose seventeenth kills the process. Nothing had ever executed a built-in at
// all, so nesting two of them had never happened either.
// ===========================================================================

TEST_F(BuiltInRuntime, ABuiltInFunctionSuppliesABuiltInProcedureArgument) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc, wxT("Message(Sqrt(16));")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	EXPECT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();
}

// ===========================================================================
// x++ / x-- — the POSTFIX contract: yield the old value, then store the new
//
// Not covered anywhere until now (test_number.cpp's PostIncrement is C++'s
// operator on ibNumber, not the language's). It matters more than it looks: the
// increment is emitted as `ADD x, x, 1`, where the destination IS the left
// operand — the aliasing shape every arithmetic handler had to be taught to
// survive when assignment started writing its own destination.
// ===========================================================================

TEST(RuntimeTest, PostfixIncrementYieldsTheOldValueThenStores) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var i public; var taken public; var j public; var back public;\n")
		wxT("i = 5;\n")
		wxT("taken = i++;\n")     // taken = 5, i = 6
		wxT("j = 5;\n")
		wxT("back = j--;\n")));   // back = 5, j = 4

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("taken"), v)); EXPECT_EQ(v.GetInteger(), 5);
	ASSERT_TRUE(pu.GetPropVal(wxT("i"),     v)); EXPECT_EQ(v.GetInteger(), 6);
	ASSERT_TRUE(pu.GetPropVal(wxT("back"),  v)); EXPECT_EQ(v.GetInteger(), 5);
	ASSERT_TRUE(pu.GetPropVal(wxT("j"),     v)); EXPECT_EQ(v.GetInteger(), 4);
}

// ===========================================================================
// WHAT `Message("boom")` ACTUALLY COMPILES TO
//
// Not a test — a printout, DISABLED by default. Three hypotheses about this one
// line were argued from reading the emitter and all three were wrong; the
// operands are a fact and take one run to obtain.
//
//   oes_tests --gtest_also_run_disabled_tests --gtest_filter=*DumpBuiltInCall*
// ===========================================================================

TEST_F(BuiltInRuntime, DISABLED_DumpBuiltInCall) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc, wxT("Message(\"boom\");")));

	const ibByteCode& bc = *cc.m_cByteCode;

	std::printf("vars %u\n", (unsigned)bc.m_listVar.size());
	for (const auto& v : bc.m_listVar)
		std::printf("  kind=%d slot=%d name=%s\n",
			(int)v.m_kind, (int)(long)v,
			v.m_strRealName.ToUTF8().c_str());

	// The CONTENTS, not just the count. An operand names a const-pool index, so
	// "const 2" says nothing about whether index 0 holds what the call thinks it
	// holds — which is the only question left once the opcodes read correctly.
	std::printf("const %u\n", (unsigned)bc.m_listConst.size());
	for (size_t i = 0; i < bc.m_listConst.size(); i++)
		std::printf("  [%u] type=%d text=%s\n", (unsigned)i,
			(int)bc.m_listConst[i].GetType(),
			bc.m_listConst[i].GetString().ToUTF8().c_str());
	std::printf("code %u\n", (unsigned)bc.m_listCode.size());
	for (size_t i = 0; i < bc.m_listCode.size(); i++) {
		const ibByteUnit& u = bc.m_listCode[i];
		std::printf("  %2u op=%d p1(%d,%d) p2(%d,%d) p3(%d,%d) p4(%d,%d)\n",
			(unsigned)i, (int)u.m_numOper,
			(int)u.m_param1.m_numArray, (int)u.m_param1.m_numIndex,
			(int)u.m_param2.m_numArray, (int)u.m_param2.m_numIndex,
			(int)u.m_param3.m_numArray, (int)u.m_param3.m_numIndex,
			(int)u.m_param4.m_numArray, (int)u.m_param4.m_numIndex);
	}
	SUCCEED();
}

// ===========================================================================
// THE ARITY A BUILT-IN IS TOLD IT RECEIVED
//
// A call emits one argument opcode per DECLARED parameter and passes the
// DECLARED count as lSizeArray. Implementations read that count to decide
// whether an optional argument was supplied —
//
//     Message(paParams[0]->GetString(),
//             lSizeArray > 1 ? paParams[1]->ConvertToEnumValue<...>() : default)
//
// — so a padded, never-written slot is read as if the caller had passed it.
// These two cases separate "built-ins are broken" from "OMITTED built-in
// arguments are broken", which three rounds of reading the emitter did not.
// ===========================================================================

TEST_F(BuiltInRuntime, ABuiltInProcedureWithEveryArgumentWritten) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	// TWO messages, both with only the text — the omitted-status shape, twice,
	// so a state left behind by the first call would show. A literal status
	// cannot be written here: it is an ENUM, and a number in its place raises
	// "Variable type does not support this operation" quite correctly.
	ASSERT_TRUE(TryCompile(cc, wxT("Message(\"boom\"); Message(\"again\");")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	EXPECT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();
}

TEST_F(BuiltInRuntime, ABuiltInFunctionWithEveryArgumentWritten) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	// Sqrt takes exactly one; if THIS crashes the receiver is at fault, and if
	// it runs the fault is the omitted-argument path and nothing else.
	ASSERT_TRUE(TryCompile(cc, wxT("var r public; r = Sqrt(16);")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 4);
}

// ===========================================================================
// THE HOST VALUE ITSELF — no compiler, no bytecode, no interpreter
//
// Four script-level cases all die the same way, which says the fault is shared
// and says nothing about WHERE. This calls ibValueSystemFunction the way the
// interpreter would, straight from C++: resolve the method by name, read its
// arity, invoke it. If this crashes, the built-in surface is unusable in a bare
// backend binary and the interpreter is innocent; if it passes, the fault is in
// the call path and the surface is fine.
//
// Splitting the LAYER rather than guessing the CAUSE — three cause-guesses in a
// row were wrong, and each cost a build.
// ===========================================================================

TEST_F(BuiltInRuntime, TheBuiltInSurfaceAnswersDirectly) {
	ibValueSystemFunction valueSystem;

	const long numSqrt = valueSystem.FindMethod(wxT("Sqrt"));
	ASSERT_GE(numSqrt, 0) << "the global API does not know its own name";

	const long numParams = valueSystem.GetNParams(numSqrt);
	std::printf("Sqrt: method=%ld params=%ld hasRet=%d\n",
		numSqrt, numParams, (int)valueSystem.HasRetVal(numSqrt));

	ibValue  arg((int)16);
	ibValue  ret;
	ibValue* params[] = { &arg };

	// THE SAME COMPUTATION, HERE. NumberMath.SqrtApproxFour is green, but it runs
	// BEFORE any fixture brings up application data — so "ibNumber::Sqrt works"
	// has only ever been established in a process that differs from this one.
	// Computing it in place is what tells the two apart.
	const ibNumber direct = ibNumber(16).Sqrt();
	std::printf("direct sqrt(16) = %s\n", direct.ToString().ToUTF8().c_str());

	std::printf("arg: type=%d text=%s\n",
		(int)arg.GetType(), arg.GetString().ToUTF8().c_str());

	ASSERT_TRUE(valueSystem.CallAsFunc(numSqrt, ret, params, 1));

	// PRINTED THROUGH GetString, which is known to work on this value, because
	// GetInteger is GetNumber().ToInt() and that is two suspects in one read:
	// "Sqrt returned zero" and "the root is right but the conversion is not"
	// are different defects and this tells them apart.
	std::printf("ret: type=%d text=%s int=%d\n",
		(int)ret.GetType(), ret.GetString().ToUTF8().c_str(), (int)ret.GetInteger());

	EXPECT_EQ(ret.GetInteger(), 4);
}

// ===========================================================================
// A FRESH ibValue(int) MUST ALREADY BE ITS NUMBER
//
// `Sqrt(16)` returned 0 until a printf read the value's type and text first,
// and then returned 4 — the read was the only difference between two runs of
// the same binary. So something about a freshly constructed numeric value is
// not settled until it is touched, and every built-in that takes a number is
// downstream of it.
//
// Two calls, one untouched value and one read first. If they disagree, the
// defect is exactly here and nowhere in the eight layers above it.
// ===========================================================================

TEST_F(BuiltInRuntime, AFreshNumericValueIsUsableWithoutBeingReadFirst) {
	ibValueSystemFunction valueSystem;
	const long numSqrt = valueSystem.FindMethod(wxT("Sqrt"));
	ASSERT_GE(numSqrt, 0);

	// UNTOUCHED — straight from the constructor into the call.
	{
		ibValue  arg((int)16);
		ibValue  ret;
		ibValue* params[] = { &arg };
		ASSERT_TRUE(valueSystem.CallAsFunc(numSqrt, ret, params, 1));
		EXPECT_EQ(ret.GetInteger(), 4)
			<< "a number that has not been read yet is not yet a number";
	}

	// READ FIRST — the same value, after asking it what it is.
	{
		ibValue  arg((int)16);
		(void)arg.GetType();
		(void)arg.GetString();
		ibValue  ret;
		ibValue* params[] = { &arg };
		ASSERT_TRUE(valueSystem.CallAsFunc(numSqrt, ret, params, 1));
		EXPECT_EQ(ret.GetInteger(), 4);
	}
}

// ===========================================================================
// A PIPELINE LAMBDA THAT CAPTURES A MODULE VARIABLE
//
// `nums.Sum(Function(x) Return x * k EndFunction)` where `k` is declared at
// module level. Two corpus scripts die on exactly this with "Attempt to write
// to a constant value", and the suspicion is that it is not a third defect but
// the SAME one as the nested-join failure: capture on the pipeline invoke path,
// which builds a C-stack frame and never promotes
// (procUnitLINQ.cpp, CallLambdaWithArgs — see the note there).
//
// Written to find out, not to assert a belief. If it reproduces, three corpus
// failures collapse into one arc; if it passes, the two scripts fail for some
// other reason and I have been reading a coincidence.
// ===========================================================================

TEST(RuntimeTest, APipelineLambdaCapturesAModuleVariable) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var k public; var nums public; var r public;\n")
		wxT("k = 3;\n")
		wxT("nums = New Array;\n")
		wxT("nums.Add(10); nums.Add(20);\n")
		wxT("r = nums.Sum(Function(x) Return x * k EndFunction);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 90) << "(10 + 20) * 3 — the captured k must reach the selector";
}

// The same call with NOTHING CAPTURED. It answered 30 above — the plain sum,
// i.e. the selector did not run — and that is a different symptom from the two
// corpus scripts, which RAISE. So this pair separates "capture is lost" from
// "the selector is ignored", which one test could not.
TEST(RuntimeTest, APipelineSelectorRunsWithoutCapturingAnything) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var nums public; var r public;\n")
		wxT("nums = New Array;\n")
		wxT("nums.Add(10); nums.Add(20);\n")
		wxT("r = nums.Sum(Function(x) Return x * 3 EndFunction);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 90)
		<< "a selector with no capture at all — if this is 30 the selector is ignored "
		   "outright and capture has nothing to do with it";
}

// ===========================================================================
// `var k = 3` AT MODULE LEVEL — declaration and assignment in one line
//
// Two corpus scripts raise "Attempt to write to a constant value" on exactly
// this line, and every runtime test here writes the separated form
// (`var k public; k = 3;`) which works. The reader splits the joined form on
// purpose: the declaration takes only the keyword and the NAME stays in the
// module body so the assignment is read there as the assignment it is
// (translateAST.cpp, BuildModuleDeclarations). This asks whether the halves still
// name the same slot.
// ===========================================================================

TEST(RuntimeTest, AModuleVarDeclaredAndAssignedInOneLine) {
	// `var k public = 3` does NOT compile — the modifier has no place in the
	// joined form — so the corpus spelling is used as written and the value is
	// read through a neighbour that IS exported.
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc, wxT("var k = 3;\nvar r public; r = k + 1;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 4) << "the declaration and the assignment must name one slot";
}

// ===========================================================================
// THE JOINED `var` FORM WITHOUT A TERMINATOR
//
// Bisecting test_aggregations_selector.txt names line 30 — `var k = 3` — with
// the preceding twenty-nine lines present; the same line ALONE runs. The one
// difference from every test here is the terminator: the corpus is VES and ends
// statements with a newline, and the reader deliberately cuts the declaration at
// the keyword so the assignment stays in the body. Where the cut lands is
// exactly what a missing `;` can change.
//
// Two cases so the answer is not a guess: one joined declaration, then a second
// one after it.
// ===========================================================================

TEST(RuntimeTest, AJoinedVarWithoutATerminator) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var k = 3\n")
		wxT("var r public\n")
		wxT("r = k + 1\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 4);
}

TEST(RuntimeTest, ASecondJoinedVarAfterAFirstOne) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var nums = New Array\n")
		wxT("var k = 3\n")
		wxT("var r public\n")
		wxT("r = k + 1\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 4) << "a joined declaration following another one";
}

// ===========================================================================
// A MODULE `var x = …` AFTER A PIPELINE LAMBDA
//
// Four lines, produced by bisecting and then minimising
// test_aggregations_selector.txt (ScriptCorpus.DISABLED_BisectFirstFailingLine)
// while requiring the SAME error text at every reduction step. Five hand-built
// repros of the named line had all passed, because every one of them left out
// the thing that matters: a lambda emitted BEFORE the declaration.
//
// A lambda's body is emitted inline behind an OPER_LFUNC / OPER_ENDLFUNC fence,
// and the module body continues after it. The suspicion is that a declaration
// read after that fence gets a slot from the wrong context — but the point of
// this case is to hold the shape, not the theory.
// ===========================================================================

TEST_F(BuiltInRuntime, AModuleVarAfterAPipelineLambda) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var orders = New Array\n")
		wxT("Message(orders.Average(Function(o) Return o.Amount EndFunction))\n")
		wxT("var k = 3\n")
		wxT("var r public\n")
		wxT("r = k\n")));

	// The operands, printed, because the last three explanations of a failure
	// this shape were all wrong and the tape settles it in one read.
	const ibByteCode& bc = *cc.m_cByteCode;
	std::printf("vars %u\n", (unsigned)bc.m_listVar.size());
	for (const auto& var : bc.m_listVar)
		std::printf("  kind=%d slot=%d name=%s\n",
			(int)var.m_kind, (int)(long)var, var.m_strRealName.ToUTF8().c_str());
	for (size_t i = 0; i < bc.m_listCode.size(); i++) {
		const ibByteUnit& unit = bc.m_listCode[i];
		std::printf("  %2u op=%d line=%u p1(%d,%d) p2(%d,%d) p3(%d,%d)\n",
			(unsigned)i, (int)unit.m_numOper, (unsigned)unit.m_numLine,
			(int)unit.m_param1.m_numArray, (int)unit.m_param1.m_numIndex,
			(int)unit.m_param2.m_numArray, (int)unit.m_param2.m_numIndex,
			(int)unit.m_param3.m_numArray, (int)unit.m_param3.m_numIndex);
	}

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	const bool bRan = RunBound(cc, pu, strError);

	// WHICH INSTRUCTION raised it. The tape above is correct, so the fault is in
	// execution, and the opcode index says whether the run was where the emitter
	// put it — a stray argument opcode executed as a top-level instruction would
	// land in the dispatcher's default, since OPER_SET / OPER_SETCONST have no
	// case of their own outside a call's argument loop.
	if (!bRan) {
		if (auto* state = ibSession::GetPUState())
			std::printf("raised at opcode %ld\n", (long)state->m_errorPlace.m_errorLine);
	}

	ASSERT_TRUE(bRan) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 3);
}

// ===========================================================================
// A LAMBDA INSIDE A PIPELINE LAMBDA, CAPTURING ITS PARAMETER
//
// `SelectMany(x => src.Select(y => x + y))` — the inner lambda reads the outer
// one's parameter. This is what a query block's second binding compiles to, and
// `test_linq_nested_join.txt` dies on it with "a variable is not an aggregate
// object", i.e. the captured row arrives as nothing.
//
// The suspected cause was that the pipeline invoke path (procUnitLINQ.cpp,
// CallLambdaWithArgs) builds a C-stack frame and never honoured the heap-frame
// flag of the day, so the outer frame was an ordinary one and the inner
// lambda found nothing it may capture. Promoting it was tried once and made things worse; the
// note there said not to re-apply without a repro that fails first.
//
// This is that repro.
// ===========================================================================

// ✅ FIXED 2026-08-10, and this test is what judged the fix.
//
// It sat DISABLED through two failed attempts, both of which promoted the frame
// to the heap and stopped there. The missing half was the ARGUMENTS: the pipeline
// invoke path binds each parameter to the caller's `ibValue` by POINTER, and under
// a pipeline those point into the iterator state, which dies before a captured
// frame does. A promoted frame then read its own parameters through a dangling
// pointer — that was the access violation, not the capture machinery. A lambda
// whose parameters a lambda inside it takes now COPIES its arguments
// (`procUnitLINQ.cpp`, `CallLambdaWithArgs`), and the frame makes cells of them.
//
// The emission side was verified separately rather than inferred from this test
// going green: `RuntimeBench.DISABLED_DumpNestedLambda` shows what each lambda's
// `m_listCaptured` holds, and that the inner body reads `x` at frame depth 1 —
// exactly where `ibValueFunction::Execute` installs `m_capturedFrames[0]`. The
// two halves agree by construction.
TEST(RuntimeTest, ALambdaInsideAPipelineLambdaSeesTheOuterParameter) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var a public; var r public;\n")
		wxT("a = New Array;\n")
		wxT("a.Add(10); a.Add(20);\n")
		// The inner filter compares against the OUTER parameter, so the count
		// itself says whether the capture arrived: a = [10, 20], and
		//   x=10 -> y > 10 -> {20} -> 1
		//   x=20 -> y > 20 -> {}   -> 0
		// A lost capture reads x as nothing, every y passes, and the count is 4.
		wxT("r = a.SelectMany(Function(x)\n")
		wxT("      Return a.Where(Function(y) Return y > x EndFunction);\n")
		wxT("    EndFunction).Count();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 1)
		<< "4 means the inner lambda never saw the outer lambda's x";
}

// ===========================================================================
// A LAMBDA WRITTEN INSIDE A BODY THE CHAIN WOULD FOLD (2026-11-03)
//
// The same reading of the outer parameter, on the road that compiles a chain as
// a loop in the caller's frame — the braces dialect and a terminal `ToArray`.
// The fold bound `x` on its block scope, the inner lambda read it as its own
// frame's slot, and `Crossed` died of an access violation on the stand. Such a
// body now keeps the dispatcher road (compileCodeLINQ.cpp, IsFoldableLambdaBody),
// where each call owns its row — which `Rows` checks: a lambda kept past its row
// answers with that row, not the last one.
// ===========================================================================
TEST(RuntimeTest, ALambdaWrittenInAFoldedBodyKeepsItsRow) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);   // the fold is the braces dialect's road

	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function Crossed(a, b) { return a.SelectMany(Function(x) { return b.Select(Function(y) { return x + y; }); }).ToArray(); }\n")
		wxT("Function Rows(a) { return a.Select(Function(x) { return Function() { return x; }; }).ToArray(); }\n")
		wxT("var r public; var f public; var g public;\n")
		wxT("var a = New Array; a.Add(10); a.Add(20);\n")
		wxT("var b = New Array; b.Add(1); b.Add(2);\n")
		wxT("r = \"\";\n")
		wxT("foreach (v in Crossed(a, b)) { r = r + v + \";\"; }\n")
		wxT("var fs = Rows(a);\n")
		wxT("var f0 = fs[0]; f = f0();\n")
		wxT("var f1 = fs[1]; g = f1();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue r, f, g;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), r));
	ASSERT_TRUE(pu.GetPropVal(wxT("f"), f));
	ASSERT_TRUE(pu.GetPropVal(wxT("g"), g));
	EXPECT_EQ(r.GetString(), wxT("11;12;21;22;"));
	EXPECT_EQ(f.GetInteger(), 10) << "the first row's lambda answers with a row that is not its own";
	EXPECT_EQ(g.GetInteger(), 20);
}

// ===========================================================================
// A FOLDED CHAIN IN A LOOP STARTS EVERY RUN WITH NO ANSWER (2026-11-03)
//
// The answer of `First` / `Last` / `Min` / `Max` / `Single` / `ElementAt` lives in
// one slot of the frame, and the fold took it as empty — true on the first run
// only. In a loop the slot kept the run before's answer: the second group's
// `Max` was measured against the first group's, and a `First` that found nothing
// answered with the first group's row.
// ===========================================================================
TEST(RuntimeTest, AFoldedChainInALoopStartsWithNoAnswer) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_CES);   // the fold is the braces dialect's road

	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var maxes public; var nones public;\n")
		wxT("var a = New Array; a.Add(9); a.Add(4);\n")
		wxT("var b = New Array; b.Add(2); b.Add(3);\n")
		wxT("var groups = New Array; groups.Add(a); groups.Add(b);\n")
		wxT("maxes = \"\"; nones = 0;\n")
		wxT("foreach (gr in groups) {\n")
		wxT("  var m = gr.Where(Function(x) { return x > 0; }).Max();\n")
		wxT("  maxes = maxes + m + \";\";\n")
		wxT("  var f = gr.Where(Function(x) { return x > 5; }).First();\n")
		wxT("  if (f == Undefined) { nones = nones + 1; }\n")
		wxT("}\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ASSERT_TRUE(TryExecute(pu, cc.m_cByteCode));

	ibValue maxes, nones;
	ASSERT_TRUE(pu.GetPropVal(wxT("maxes"), maxes));
	ASSERT_TRUE(pu.GetPropVal(wxT("nones"), nones));
	EXPECT_EQ(maxes.GetString(), wxT("9;3;")) << "the second group's Max was measured against the first group's";
	EXPECT_EQ(nones.GetInteger(), 1) << "a First that found nothing answered with the group before's row";
}

// ===========================================================================
// A LITERAL PASSED ACROSS A MODULE BOUNDARY COMES FROM THE CALLER'S POOL
//
// `OPER_SETCONST` carries two different things and looks identical either way:
//   - a literal written at the CALL SITE      -> the CALLER's constant pool
//   - a parameter DEFAULT compiled with the callee -> the CALLEE's pool
//
// The runtime read the callee's pool for both. Inside one module those are the
// same object, so every existing test agreed; a call into a PARENT module read
// whatever the parent happened to hold at the caller's index.
//
// This is the shape that catches it: the parent's pool is deliberately padded so
// index 0 there is NOT what the child passes. A wrong-pool read returns the
// parent's first constant instead of the caller's string, which is a wrong value
// rather than a crash — the reason it could sit unnoticed.
//
// The two modules are assembled the way the DESCRIPTOR assembles them — compile
// each, link them, hand the bytecode to a ProcUnit — rather than by teaching the
// compiler a new trick. See ParentedCompiler above.
// ===========================================================================
TEST(RuntimeTest, ALiteralArgumentToAParentModuleFunctionKeepsItsValue) {
	// The PARENT. The three pads land in its pool ahead of anything else, so a
	// read of "the callee's pool at the caller's index" returns one of them —
	// a wrong VALUE rather than a crash, which is why this could sit unnoticed.
	ParentedCompiler ccGlobal(wxT("global"));
	// MODULE ORDER IS PART OF THE LANGUAGE: declarations first — `Var`, then
	// `Function` / `Procedure` — and the executable body last. The first
	// statement CLOSES the declaration section (CompileModule's loop breaks on
	// it), so a function written after an assignment is met as a statement and
	// refused: "Expected program operators". The pads are still the first entries
	// in the pool, which is what this test needs — `Echo` contributes no
	// constants of its own.
	ASSERT_TRUE(ccGlobal.CompileUnder(nullptr,
		wxT("var padA public; var padB public; var padC public;\n")
		// `Public` goes AFTER the signature on a function — the modifier that makes
		// it visible past this module's edge (ResolveFunctionAt filters IsLocal()
		// entries once depth crosses the boundary).
		wxT("Function Echo(s) Public\n")
		wxT("  Return s;\n")
		wxT("EndFunction\n")
		wxT("padA = \"WRONG-A\"; padB = \"WRONG-B\"; padC = \"WRONG-C\";\n")));

	// The CHILD, compiled against the parent's live compile contexts.
	ParentedCompiler ccLocal(wxT("local"));
	ASSERT_TRUE(ccLocal.CompileUnder(&ccGlobal,
		wxT("var r public;\n")
		wxT("r = Echo(\"CALLER\");\n")));

	const auto puGlobalHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& puGlobal = *puGlobalHolder;
	ASSERT_TRUE(TryExecute(puGlobal, ccGlobal.m_cByteCode));

	const auto puLocalHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& puLocal = *puLocalHolder;
	puLocal.SetParent(&puGlobal);
	ibString strError;
	ASSERT_TRUE(RunBound(ccLocal, puLocal, strError)) << strError.ToStdString();

	ibValue r;
	ASSERT_TRUE(puLocal.GetPropVal(wxT("r"), r));
	EXPECT_EQ(r.GetString(), wxT("CALLER"))
		<< "a WRONG-* value here means the argument was read from the callee's pool";
}

// A MODULE IS COMPILED UNDER ITS PARENT'S BYTECODE: no compiler stands above it. The parent's name has one
// address on that road, from the module body and from a function in it alike, and a second compile keeps the parent.
TEST(RuntimeTest, AModuleCompiledUnderItsParentsByteCodeReadsItsNames) {
	ibCompileCode ccParent(wxT("parent"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(ccParent,
		wxT("var common public;\n")
		wxT("Function Twice(x) Public\n")
		wxT("  Return x * 2;\n")
		wxT("EndFunction\n")
		wxT("common = 21;\n")));

	ibCompileCode ccChild(wxT("child"), wxT("memory"), false);
	ccChild.SetParent(ccParent.m_cByteCode);
	const ibString text =
		wxT("var fromBody public; var fromFunction public;\n")
		wxT("Function Read()\n")
		wxT("  Return common;\n")
		wxT("EndFunction\n")
		wxT("fromBody = Twice(common);\n")
		wxT("fromFunction = Read();\n");
	ASSERT_TRUE(TryCompile(ccChild, wxT("var first public; first = common;\n")));
	ASSERT_TRUE(TryCompile(ccChild, text));
	EXPECT_EQ(ccChild.m_cByteCode->m_parent, ccParent.m_cByteCode);

	const auto puParentHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& puParent = *puParentHolder;
	ASSERT_TRUE(TryExecute(puParent, ccParent.m_cByteCode));

	const auto puChildHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& puChild = *puChildHolder;
	puChild.SetParent(&puParent);
	ASSERT_TRUE(TryExecute(puChild, ccChild.m_cByteCode));

	ibValue fromBody, fromFunction;
	ASSERT_TRUE(puChild.GetPropVal(wxT("fromBody"), fromBody));
	ASSERT_TRUE(puChild.GetPropVal(wxT("fromFunction"), fromFunction));
	EXPECT_EQ(fromBody.GetInteger(), 42);
	EXPECT_EQ(fromFunction.GetInteger(), 21);
}

// An object module and its manager are different methods. The same exported
// name in both used to be refused while compiling the object module, because
// the manager's export was treated as a declaration in this module. The
// object's own function is the one its body calls. Two exports in one module
// are still one name.
TEST(RuntimeTest, AnObjectModuleMayExportTheManagersName) {
	struct StyleGuard {
		const short saved = ibCompileCode::GetCodeStyle();
		~StyleGuard() { ibCompileCode::SetCodeStyle(saved); }
	} guard;
	ibCompileCode::SetCodeStyle(CODE_VES);

	ParentedCompiler manager(wxT("manager"));
	ASSERT_TRUE(manager.CompileUnder(nullptr,
		wxT("Function GetRate() Public\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n")
		wxT("var managerResult public;\n")
		wxT("managerResult = GetRate();\n")));

	ParentedCompiler object(wxT("object"));
	ASSERT_TRUE(object.CompileUnder(&manager,
		wxT("Function GetRate() Public\n")
		wxT("  Return 2;\n")
		wxT("EndFunction\n")
		wxT("var objectResult public;\n")
		wxT("objectResult = GetRate();\n")));

	const auto puManagerHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& puManager = *puManagerHolder;
	ASSERT_TRUE(TryExecute(puManager, manager.m_cByteCode));
	ibValue managerValue;
	ASSERT_TRUE(puManager.GetPropVal(wxT("managerResult"), managerValue));
	EXPECT_EQ(managerValue.GetInteger(), 1);

	const auto puObjectHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& puObject = *puObjectHolder;
	puObject.SetParent(&puManager);
	ibString strError;
	ASSERT_TRUE(RunBound(object, puObject, strError)) << strError.ToStdString();
	ibValue objectValue;
	ASSERT_TRUE(puObject.GetPropVal(wxT("objectResult"), objectValue));
	EXPECT_EQ(objectValue.GetInteger(), 2) << "the object called the manager's function";

	ibCompileCode again(wxT("test"), wxT("memory"), false);
	const ::testing::AssertionResult duplicate = TryCompile(again,
		wxT("Function GetRate() Public\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n")
		wxT("Function GetRate() Public\n")
		wxT("  Return 2;\n")
		wxT("EndFunction\n"));
	EXPECT_FALSE(duplicate);
	if (!duplicate) {
		EXPECT_NE(std::string(duplicate.message()).find("already defined"), std::string::npos)
			<< duplicate.message();
	}
}

// ===========================================================================
// `Mod` AND `%` ARE ONE OPERATOR
//
// Two spellings, deliberately: the VES dialect reads like Visual Basic, where
// modulo is a word, and `And` / `Or` / `Not` already arrive as keywords through
// the same table. Adding `Mod` there means it inherits precedence (30, with `*`
// and `/`), associativity and emission with nothing added downstream — which is
// exactly what this test checks, by making the two spellings meet in one
// expression where a precedence difference would show up as a wrong number.
//
// The price is that `Mod` is now reserved and cannot name a variable. That is
// the same price `And` / `Or` / `Not` already cost.
// ===========================================================================
TEST(RuntimeTest, ModAndPercentAreTheSameOperator) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var a public; var b public; var c public;\n")
		wxT("a = 17 Mod 5;\n")            // 2
		wxT("b = 17 % 5;\n")              // 2
		// The discriminating shape. At the `*` level and left-associative:
		//     (20 Mod 6) * 2 == 2 * 2 == 4
		// If `Mod` bound any looser it would read
		//      20 Mod (6 * 2) == 20 Mod 12 == 8
		// so 4 and 8 tell the two apart in one number.
		wxT("c = 20 Mod 6 * 2;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue a, b, c;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), a));
	ASSERT_TRUE(pu.GetPropVal(wxT("b"), b));
	ASSERT_TRUE(pu.GetPropVal(wxT("c"), c));
	EXPECT_EQ(a.GetInteger(), 2);
	EXPECT_EQ(b.GetInteger(), 2) << "`%` and `Mod` must agree";
	EXPECT_EQ(c.GetInteger(), 4) << "`Mod` must bind at the `*` level, left-associative";
}

// ===========================================================================
// A CORRELATED JOIN — the inner source is read off the row
//
// `join m in c.Meta` names a different sequence for every c, so the hash join
// has nothing to build its table from before the first row. The compiler lowers
// it to `from m in c.Meta where <pred>`, which is the same rows in the same
// order for an inner join, and the SelectMany + Where path already works.
//
// The assertion is the CONCATENATION, not the count: a count of 3 would also
// come out of pairing every key with every meta and filtering wrongly, whereas
// "AaBbCc" can only be produced by the right key meeting the right row.
// ===========================================================================
TEST(RuntimeTest, ACorrelatedJoinPairsEachKeyWithItsOwnRowsMeta) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var cats public; var r public;\n")
		wxT("var k1 = New Array; k1.Add(\"a\"); k1.Add(\"b\");\n")
		wxT("var m1 = New Array;\n")
		wxT("m1.Add(New Structure(\"Id, Tag\", \"a\", \"A\"));\n")
		wxT("m1.Add(New Structure(\"Id, Tag\", \"b\", \"B\"));\n")
		wxT("var k2 = New Array; k2.Add(\"c\");\n")
		wxT("var m2 = New Array;\n")
		wxT("m2.Add(New Structure(\"Id, Tag\", \"c\", \"C\"));\n")
		// A second category, so a table built once from the FIRST one would show
		// up as a missing "Cc" rather than as merely reordered output.
		wxT("cats = New Array;\n")
		wxT("cats.Add(New Structure(\"Keys, Meta\", k1, m1));\n")
		wxT("cats.Add(New Structure(\"Keys, Meta\", k2, m2));\n")
		wxT("var q = from c in cats\n")
		wxT("        from k in c.Keys\n")
		wxT("        join m in c.Meta on k equals m.Id\n")
		wxT("        select m.Tag + k;\n")
		wxT("r = \"\";\n")
		// Walking the query yields the values of `select m.Tag + k` themselves, as in C# (2026-12-16;
		// from 2026-09-08 a table answered, its rows read as `t.Field1`).
		wxT("Foreach t In q Do\n")
		wxT("  r = r + t;\n")
		wxT("EndDo\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetString(), wxT("AaBbCc"));
}

// ===========================================================================
// THE EVAL PATH HAS A CURSOR OF ITS OWN
//
// `ibProcUnit::CompileExpression` — the one door behind the debugger's watch
// panel, `Evaluate(...)` and `Execute(...)` — goes Translate → GetExpression
// and never runs CompileModule(), which is where a module compile parks the
// lexem cursor at -1. The field carried no initialiser, so the eval walk began
// at whatever the heap held: the first ExpectLexem read past the end of the token
// array and raised ibScriptError_CodeDefine ("Module code expected") for EVERY watch
// expression — `q.Execute()` and the literal `4` alike.
//
// Nothing caught it because nothing in tests/ had ever gone through eval: the
// path is reachable from a script only via the two built-ins below.
//
// A CONSTANT expression on purpose — it needs no name resolution, so a failure
// here is the cursor and cannot be scope binding.
// ===========================================================================

TEST_F(BuiltInRuntime, EvaluateComputesAConstantExpression) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc, wxT("var a public; a = Evaluate(\"2 + 2\");")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), v));

	// A failed eval comes back as its reason, a string (ibProcUnit::Evaluate's
	// reportFailure), so print the value rather than only its number — "expected
	// 4, actual 0" would hide the reason the engine already knows.
	EXPECT_EQ(v.GetType(), ibValueTypes::TYPE_NUMBER)
		<< "eval returned " << v.GetString().ToStdString();
	EXPECT_EQ(v.GetInteger(), 4);
}

// The same door, now with a NAME in the expression: the eval frame resolves it
// out of the host's frame (pppArrayList[1], wired by CompileExpression). Split
// from the case above so a scope-chain failure cannot be read as a cursor one.
TEST_F(BuiltInRuntime, EvaluateReadsAVariableOfTheHostModule) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var k public; var a public;\n")
		wxT("k = 40;\n")
		wxT("a = Evaluate(\"k + 2\");\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), v));
	EXPECT_EQ(v.GetType(), ibValueTypes::TYPE_NUMBER)
		<< "eval returned " << v.GetString().ToStdString();
	EXPECT_EQ(v.GetInteger(), 42);
}

// …and a variable of the module that is NOT public: the expression runs inside the module, as its lines do, so the
// module's own variables are its whatever their kind — from the module's body and from its procedure alike. Before
// 2026-12-15 the host was asked as a parent module, which sees none of them: a debugger's watch on one said "cannot
// be evaluated here", and the language's Evaluate "Var is not found".
TEST_F(BuiltInRuntime, EvaluateReadsAVariableOfTheHostModuleThatIsNotPublic) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	// `c` — an expression evaluated inside an expression runs inside the same host: the inner one reads the
	// procedure's `inner` and the module's `k` as the outer one does.
	ASSERT_TRUE(TryCompile(cc,
		wxT("var k; var a public; var b public; var c public;\n")
		wxT("Procedure Fill()\n")
		wxT("  b = Evaluate(\"k + 3\");\n")
		wxT("  inner = \"k + 5\";\n")
		wxT("  c = Evaluate(\"Evaluate(inner)\");\n")
		wxT("EndProcedure\n")
		wxT("k = 40;\n")
		wxT("a = Evaluate(\"k + 2\");\n")
		wxT("Fill();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue a, b, c;
	ASSERT_TRUE(pu.GetPropVal(wxT("a"), a));
	ASSERT_TRUE(pu.GetPropVal(wxT("b"), b));
	ASSERT_TRUE(pu.GetPropVal(wxT("c"), c));
	EXPECT_EQ(c.GetType(), ibValueTypes::TYPE_NUMBER) << "an expression in an expression: " << c.GetString().ToStdString();
	EXPECT_EQ(c.GetInteger(), 45);
	EXPECT_EQ(a.GetType(), ibValueTypes::TYPE_NUMBER) << "from the module's body: " << a.GetString().ToStdString();
	EXPECT_EQ(a.GetInteger(), 42);
	EXPECT_EQ(b.GetType(), ibValueTypes::TYPE_NUMBER) << "from the module's procedure: " << b.GetString().ToStdString();
	EXPECT_EQ(b.GetInteger(), 43);
}

// ===========================================================================
// `Cached` — the result is kept per argument tuple
//
// What is being asserted is NOT that the value is right (an uncached function
// returns the same value); it is that THE BODY DID NOT RUN AGAIN. So every
// case below counts calls in a module variable and reads the counter, which is
// the only thing that tells a working cache from a call that merely repeats
// cheaply.
// ===========================================================================

TEST(CachedFunction, SecondCallWithTheSameArgumentDoesNotRunTheBody) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var r1 public; var r2 public;\n")
		wxT("Function Ten(x) Public Cached\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return x * 10;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("r1 = Ten(5);\n")
		wxT("r2 = Ten(5);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r1"), v));
	EXPECT_EQ(v.GetInteger(), 50);
	ASSERT_TRUE(pu.GetPropVal(wxT("r2"), v));
	EXPECT_EQ(v.GetInteger(), 50) << "the kept result must equal the computed one";
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 1) << "the body ran twice — the second call was not served from the cache";
}

// A DIFFERENT tuple is a different entry, so the body runs again. Without this
// the test above would also pass for a cache that ignores its arguments and
// answers every call with the first result — the worst possible failure, since
// it returns a plausible number.
TEST(CachedFunction, ADifferentArgumentIsADifferentEntry) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var r1 public; var r2 public; var r3 public;\n")
		wxT("Function Ten(x) Public Cached\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return x * 10;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("r1 = Ten(5);\n")
		wxT("r2 = Ten(7);\n")
		wxT("r3 = Ten(5);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r1"), v));
	EXPECT_EQ(v.GetInteger(), 50);
	ASSERT_TRUE(pu.GetPropVal(wxT("r2"), v));
	EXPECT_EQ(v.GetInteger(), 70) << "a second argument was answered with the first one's result";
	ASSERT_TRUE(pu.GetPropVal(wxT("r3"), v));
	EXPECT_EQ(v.GetInteger(), 50);
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "expected one run per distinct argument";
}

// The tuple is keyed BY VALUE, not by type name or by text: 1 and "1" are
// different keys. A cache that joined its arguments into a string would answer
// the second call with the first result here.
TEST(CachedFunction, ANumberAndAStringThatSpellTheSameAreDifferentKeys) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var r1 public; var r2 public;\n")
		wxT("Function Kind(x) Public Cached\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return calls;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("r1 = Kind(1);\n")
		wxT("r2 = Kind(\"1\");\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "the number 1 and the string \"1\" collapsed into one key";
}

// No arguments at all — the empty tuple is a key like any other, and the
// once-only case is the one a settings lookup actually uses.
TEST(CachedFunction, AFunctionWithoutArgumentsRunsOnce) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var r1 public; var r2 public;\n")
		wxT("Function Once() Public Cached\n")
		wxT("  calls = calls + 1;\n")
		wxT("  Return 99;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("r1 = Once();\n")
		wxT("r2 = Once();\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r2"), v));
	EXPECT_EQ(v.GetInteger(), 99);
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 1);
}

// `Cached` is a SECOND AXIS, so it combines with an access modifier and neither
// owns a position: `Private Cached` and `Cached Private` are one declaration.
TEST(CachedFunction, CombinesWithAnAccessModifierInEitherOrder) {
	for (const ibString& modifiers : { ibString(wxT("Private Cached")), ibString(wxT("Cached Private")) }) {
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		const ibString src =
			wxT("var calls public; var r public;\n")
			wxT("Function Ten(x) ") + modifiers + wxT("\n")
			wxT("  calls = calls + 1;\n")
			wxT("  Return x * 10;\n")
			wxT("EndFunction\n")
			wxT("calls = 0;\n")
			wxT("r = Ten(4);\n")
			wxT("r = Ten(4);\n");
		ASSERT_TRUE(TryCompile(cc, src)) << modifiers.ToStdString();

		const auto puHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& pu = *puHolder;
		ibString strError;
		ASSERT_TRUE(RunBound(cc, pu, strError)) << modifiers.ToStdString() << ": " << strError.ToStdString();

		ibValue v;
		ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
		EXPECT_EQ(v.GetInteger(), 1) << modifiers.ToStdString();
	}
}

// A raise is not a result. The failed call must leave nothing behind, or the
// next call with those arguments would be answered with a value the function
// never returned.
TEST(CachedFunction, ACallThatRaisedIsNotKept) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("var calls public; var r public;\n")
		wxT("Function Guarded(x) Public Cached\n")
		wxT("  calls = calls + 1;\n")
		wxT("  If calls < 2 Then\n")
		wxT("    Raise(\"first attempt fails\");\n")
		wxT("  EndIf;\n")
		wxT("  Return x * 10;\n")
		wxT("EndFunction\n")
		wxT("calls = 0;\n")
		wxT("Try\n")
		wxT("  r = Guarded(3);\n")
		wxT("Except\n")
		wxT("EndTry;\n")
		wxT("r = Guarded(3);\n");
	ASSERT_TRUE(TryCompile(cc, src));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("r"), v));
	EXPECT_EQ(v.GetInteger(), 30) << "the retry after a raise did not compute a result";
	ASSERT_TRUE(pu.GetPropVal(wxT("calls"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "the raising call was kept and answered the retry";
}

// ===========================================================================
// Max / Min — the descending case
//
// `Max(3, 5)` always worked and `Max(5, 3)` HUNG: the index advanced inside the
// comparison (`maxValue = paParams[i++]`), so a losing candidate left i where it
// was and the same argument was compared forever. It survived because neither
// function had a test and because a hang is the one failure that reports
// nothing — the process is simply frozen, with no call to point at.
//
// The ascending case is here on purpose: without it a fix that always returned
// the first argument would pass.
// ===========================================================================

TEST_F(BuiltInRuntime, MaxAndMinTerminateWhateverTheArgumentOrder) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		// NOT named `descending` / `ascending` — those are LINQ keywords
		// (KEY_DESCENDING / KEY_ASCENDING), and the declaration fails with
		// "Identifier expected".
		wxT("var highFromDesc public; var highFromAsc public;\n")
		wxT("var lowFromDesc public; var lowFromAsc public;\n")
		wxT("var several public;\n")
		wxT("highFromDesc = Max(5, 3);\n")   // used to hang
		wxT("highFromAsc  = Max(3, 5);\n")
		wxT("lowFromDesc = Min(5, 3);\n")
		wxT("lowFromAsc  = Min(3, 5);\n")    // used to hang
		wxT("several = Max(2, 9, 4, 1);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("highFromDesc"), v));
	EXPECT_EQ(v.GetInteger(), 5);
	ASSERT_TRUE(pu.GetPropVal(wxT("highFromAsc"), v));
	EXPECT_EQ(v.GetInteger(), 5);
	ASSERT_TRUE(pu.GetPropVal(wxT("lowFromDesc"), v));
	EXPECT_EQ(v.GetInteger(), 3);
	ASSERT_TRUE(pu.GetPropVal(wxT("lowFromAsc"), v));
	EXPECT_EQ(v.GetInteger(), 3);
	ASSERT_TRUE(pu.GetPropVal(wxT("several"), v));
	EXPECT_EQ(v.GetInteger(), 9) << "the winner was not the largest of four";
}

// ===========================================================================
// StrCountOccur / StrLineCount — the two that answered with a POSITION
//
// Both were `Find(...)` under a counting name: StrCountOccur returned where the
// first occurrence was, StrLineCount returned where the first line break was,
// plus one. The second is the worse of the two — a text with no break at all
// gave npos + 1 == 0, "a text with no lines" — because it is the answer a loop
// bound is written from.
// ===========================================================================

TEST_F(BuiltInRuntime, StringCountingFunctionsCountRatherThanLocate) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var occurNone public; var occurOne public; var occurThree public;\n")
		wxT("var linesOne public; var linesThree public; var linesCrLf public;\n")
		wxT("var lineTwo public;\n")
		wxT("occurNone  = StrCountOccur(\"abcabc\", \"z\");\n")
		wxT("occurOne   = StrCountOccur(\"abcabc\", \"bca\");\n")
		wxT("occurThree = StrCountOccur(\"aaa\", \"a\");\n")
		wxT("linesOne   = StrLineCount(\"one line, no break\");\n")
		wxT("linesThree = StrLineCount(\"a\" + Chr(10) + \"b\" + Chr(10) + \"c\");\n")
		wxT("linesCrLf  = StrLineCount(\"a\" + Chr(13) + Chr(10) + \"b\");\n")
		wxT("lineTwo    = StrGetLine(\"a\" + Chr(10) + \"b\", 2);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("occurNone"), v));
	EXPECT_EQ(v.GetInteger(), 0);
	ASSERT_TRUE(pu.GetPropVal(wxT("occurOne"), v));
	EXPECT_EQ(v.GetInteger(), 1) << "a single occurrence away from position 0 was reported as its position";
	ASSERT_TRUE(pu.GetPropVal(wxT("occurThree"), v));
	EXPECT_EQ(v.GetInteger(), 3);

	ASSERT_TRUE(pu.GetPropVal(wxT("linesOne"), v));
	EXPECT_EQ(v.GetInteger(), 1) << "a text with no line break must still be one line, not zero";
	ASSERT_TRUE(pu.GetPropVal(wxT("linesThree"), v));
	EXPECT_EQ(v.GetInteger(), 3);
	ASSERT_TRUE(pu.GetPropVal(wxT("linesCrLf"), v));
	EXPECT_EQ(v.GetInteger(), 2) << "CRLF must count as one break — StrGetLine walks it that way";

	// The two must agree about what a line IS, which is why StrGetLine is here.
	ASSERT_TRUE(pu.GetPropVal(wxT("lineTwo"), v));
	EXPECT_EQ(v.GetString(), wxT("b"));
}

// ===========================================================================
// Where a string position STARTS — ONE, for both of them
//
// Find was always 1-based on purpose (`nStart - 1` going in, `+ 1` coming out,
// 0 left free to mean "not found"). Mid used to hand its argument straight to
// ibString::Mid, which counts from zero, so `Mid(s, Find(s, x))` was off by a
// character — and an omitted length meant ONE character rather than the rest.
// Both were aligned on 2026-09-04 (Max's call, a deliberate breaking change).
// The composition below is the point of the test: the two functions have to be
// usable together, which is what they are for.
// ===========================================================================

TEST_F(BuiltInRuntime, StringPositionsAsTheyActuallyAre) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var found public; var missing public;\n")
		wxT("var midTwo public; var midDefault public; var composed public;\n")
		wxT("var leftThree public; var rightThree public;\n")
		wxT("found      = Find(\"abcdef\", \"c\");\n")
		wxT("missing    = Find(\"abcdef\", \"z\");\n")
		wxT("midTwo     = Mid(\"abcdef\", 2, 3);\n")
		wxT("midDefault = Mid(\"abcdef\", 2);\n")
		wxT("composed   = Mid(\"abcdef\", Find(\"abcdef\", \"c\"));\n")
		wxT("leftThree  = Left(\"abcdef\", 3);\n")
		wxT("rightThree = Right(\"abcdef\", 3);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("found"), v));
	EXPECT_EQ(v.GetInteger(), 3) << "Find is 1-based: 'c' is the third character";
	ASSERT_TRUE(pu.GetPropVal(wxT("missing"), v));
	EXPECT_EQ(v.GetInteger(), 0) << "not found is 0, which is why Find is 1-based";

	ASSERT_TRUE(pu.GetPropVal(wxT("midTwo"), v));
	EXPECT_EQ(v.GetString(), wxT("bcd")) << "Mid counts from ONE, the same as Find answers";
	ASSERT_TRUE(pu.GetPropVal(wxT("midDefault"), v));
	EXPECT_EQ(v.GetString(), wxT("bcdef")) << "an omitted length means the REST of the string";

	// THE POINT OF THE ALIGNMENT: the position Find answers with is the position
	// Mid takes. If these two ever disagree again, this is the line that says so.
	ASSERT_TRUE(pu.GetPropVal(wxT("composed"), v));
	EXPECT_EQ(v.GetString(), wxT("cdef")) << "Mid(s, Find(s, x)) must start AT the match";

	ASSERT_TRUE(pu.GetPropVal(wxT("leftThree"), v));
	EXPECT_EQ(v.GetString(), wxT("abc"));
	ASSERT_TRUE(pu.GetPropVal(wxT("rightThree"), v));
	EXPECT_EQ(v.GetString(), wxT("def"));
}

// ===========================================================================
// PROBE — the calendar, as it actually answers
//
// 2024-01-01 was a Monday, so a full week of known days runs through here. The
// expectations below are ISO (Monday = 1 … Sunday = 7); where the engine
// disagrees the test says so by name rather than by a number nobody can place.
// ===========================================================================

TEST_F(BuiltInRuntime, DayOfWeekIsIsoAndTheWeekIsSevenDays) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var mon public; var tue public; var wed public; var thu public;\n")
		wxT("var fri public; var sat public; var sun public;\n")
		wxT("var weekSpan public; var begIsMonday public;\n")
		wxT("mon = GetDayOfWeek(Date(2024, 1, 1));\n")
		wxT("tue = GetDayOfWeek(Date(2024, 1, 2));\n")
		wxT("wed = GetDayOfWeek(Date(2024, 1, 3));\n")
		wxT("thu = GetDayOfWeek(Date(2024, 1, 4));\n")
		wxT("fri = GetDayOfWeek(Date(2024, 1, 5));\n")
		wxT("sat = GetDayOfWeek(Date(2024, 1, 6));\n")
		wxT("sun = GetDayOfWeek(Date(2024, 1, 7));\n")
		// A week must span seven days, whatever day it is asked about.
		wxT("weekSpan   = GetDayOfYear(EndOfWeek(Date(2024, 1, 3))) - GetDayOfYear(BegOfWeek(Date(2024, 1, 3)));\n")
		wxT("begIsMonday = GetDayOfWeek(BegOfWeek(Date(2024, 1, 3)));\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	auto dayOf = [&](const wxChar* name) {
		ibValue v;
		EXPECT_TRUE(pu.GetPropVal(name, v));
		return v.GetInteger();
	};

	EXPECT_EQ(dayOf(wxT("mon")), 1) << "Monday";
	EXPECT_EQ(dayOf(wxT("tue")), 2) << "Tuesday";
	EXPECT_EQ(dayOf(wxT("wed")), 3) << "Wednesday";
	EXPECT_EQ(dayOf(wxT("thu")), 4) << "Thursday";
	EXPECT_EQ(dayOf(wxT("fri")), 5) << "Friday";
	EXPECT_EQ(dayOf(wxT("sat")), 6) << "Saturday";
	EXPECT_EQ(dayOf(wxT("sun")), 7) << "Sunday";

	EXPECT_EQ(dayOf(wxT("weekSpan")), 6) << "a week from its first day to its last spans six days";
	EXPECT_EQ(dayOf(wxT("begIsMonday")), 1) << "the week must begin on a Monday";
}

// PROBE — is the DATE itself right, before blaming the weekday?
TEST_F(BuiltInRuntime, ACalendarDateKeepsItsOwnComponents) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var y public; var m public; var d public;\n")
		wxT("var doy public; var woy public;\n")
		wxT("y = GetYear(Date(2024, 1, 1));\n")
		wxT("m = GetMonth(Date(2024, 1, 1));\n")
		wxT("d = GetDay(Date(2024, 1, 1));\n")
		wxT("doy = GetDayOfYear(Date(2024, 1, 1));\n")
		wxT("woy = GetWeekOfYear(Date(2024, 1, 1));\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("y"), v));   EXPECT_EQ(v.GetInteger(), 2024) << "year";
	ASSERT_TRUE(pu.GetPropVal(wxT("m"), v));   EXPECT_EQ(v.GetInteger(), 1)    << "month";
	ASSERT_TRUE(pu.GetPropVal(wxT("d"), v));   EXPECT_EQ(v.GetInteger(), 1)    << "day";
	ASSERT_TRUE(pu.GetPropVal(wxT("doy"), v)); EXPECT_EQ(v.GetInteger(), 1)    << "day of year";
	ASSERT_TRUE(pu.GetPropVal(wxT("woy"), v)); EXPECT_EQ(v.GetInteger(), 1)    << "week of year";
}

// The difference of two dates is in SECONDS, the unit a number added to a date is read in — so the two
// operations undo each other. It was milliseconds: a two-week vacation counted `(to - from) / 86400 + 1`
// came out 13001 days.
TEST_F(BuiltInRuntime, TheDifferenceOfTwoDatesIsInSeconds) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var day public; var span public; var back public;\n")
		wxT("day  = (Date(2026, 4, 2) - Date(2026, 4, 1));\n")
		wxT("span = (Date(2026, 4, 14) - Date(2026, 4, 1)) / 86400 + 1;\n")
		wxT("back = ((Date(2026, 4, 1) + 3600) - Date(2026, 4, 1));\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("day"), v));  EXPECT_EQ(v.GetInteger(), 86400) << "one day apart";
	ASSERT_TRUE(pu.GetPropVal(wxT("span"), v)); EXPECT_EQ(v.GetInteger(), 14)    << "the 1st to the 14th, both ends";
	ASSERT_TRUE(pu.GetPropVal(wxT("back"), v)); EXPECT_EQ(v.GetInteger(), 3600)  << "adding seconds and subtracting the date gives them back";
}

// …and both are read on the CALENDAR, not the clock: across the night the clocks move (the last Sunday
// of March in much of Europe) a day is still 86400 seconds, so March is 31 days and two days after the
// 28th is the 30th at midnight. Read off moments they came out an hour short. (On a machine whose zone
// has no switch the old arithmetic passes too; this locks the calendar reading where one does.)
TEST_F(BuiltInRuntime, DateArithmeticIgnoresTheClockChange) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var march public; var later public; var year public;\n")
		wxT("march = (Date(2026, 4, 1) - Date(2026, 3, 1)) / 86400;\n")
		wxT("later = (Date(2026, 3, 28) + 2 * 86400) - Date(2026, 3, 30);\n")
		wxT("year  = (Date(2027, 1, 1) - Date(2026, 1, 1)) / 86400;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("march"), v)); EXPECT_EQ(v.GetInteger(), 31)  << "March is 31 whole days";
	ASSERT_TRUE(pu.GetPropVal(wxT("later"), v)); EXPECT_EQ(v.GetInteger(), 0)   << "two days after the 28th is the 30th at midnight";
	ASSERT_TRUE(pu.GetPropVal(wxT("year"), v));  EXPECT_EQ(v.GetInteger(), 365) << "a year both of whose switches fall inside it";
}

// ===========================================================================
// A BUILT-IN OF NEGATIVE ARITY TAKES WHAT IT IS GIVEN
//
// `Max` and `Min` are registered with arity -1 — "as many as it is given" —
// and the help publishes `Max(num : number, ...)`. They were UNCALLABLE:
// every call, at every count including one, answered "Too many parameters
// passed to 'Max'", because a negative arity declares an EMPTY parameter list
// and the compiler's arity check read the caller's first argument as one too
// many.
//
// The flag that says otherwise (ibFunction::m_valueVariadic) was set at
// registration and never carried in the bytecode, so it survived only while a
// LIVE compile context resolved the name — and a cache hit is precisely the
// case where none exists. Third field of this shape after m_needsHeapFrame (now
// m_listCaptured) and m_valueCached.
//
// ⚠ WHAT THIS TEST DOES NOT DO, said plainly so nobody trusts it for that: it
// CANNOT catch the defect it was written after. Here the context is live — the
// fixture registers the built-ins itself — so the flag is set and the call
// compiles with or without the bytecode carrying it. What the shipped engine
// does instead is resolve through a CACHED bytecode, and that road is pinned by
// the round trip in test_byteCodeAOT.cpp (ListFuncWithLocalsAndParams, which
// asserts all three flags come back).
// This one guards the other half: that the compiler's arity checks keep letting
// a negative arity through at all.
// ===========================================================================

TEST_F(BuiltInRuntime, AVariadicBuiltInAcceptsEveryCount) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);

	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var one public; var two public; var many public;\n")
		wxT("one  = Max(42);\n")
		wxT("two  = Max(3, 9);\n")
		wxT("many = Min(10, 2, 7, 5);\n")))
		<< "a negative-arity built-in refused a call the help says it takes";

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("one"), v));
	EXPECT_EQ(v.GetInteger(), 42) << "one argument is a legitimate count for Max";
	ASSERT_TRUE(pu.GetPropVal(wxT("two"), v));
	EXPECT_EQ(v.GetInteger(), 9);
	ASSERT_TRUE(pu.GetPropVal(wxT("many"), v));
	EXPECT_EQ(v.GetInteger(), 2);
}

// ===========================================================================
// ⭐⭐ A FRAME'S SLOTS LET GO OF ONE ARRAY ONCE, and the walk that reads it is a
// SECOND holder, not a second owner.
//
// AddressSanitizer, nightly of 2026-09-24: a heap-use-after-free inside
// ibRunContextSmall::DestroyLocals — the SAME loop freed the object and then read
// it. The 64-byte region was an ibValueArray minted by `New Array`
// (ibValue::CreateObject, OPER_NEW), and the two readers were two slots of one
// module frame: whoever walks an array holds it while the walk lasts, and the
// counting has to survive both ends.
//
// It surfaced through ScriptCorpus.EveryScriptRuns — every script of the corpus in
// one run, so the stack named the destructor and nothing about the shape that got
// there. This is that shape alone: make an array, walk it, make a second one from
// it, walk that. Under a sanitiser it either passes or names the place directly.
//
// ⚠ It PASSED under ASan on 34715afe while the corpus still failed, so this is not
// the shape. The corpus now runs one case per script
// (Corpus/ScriptCorpusRun.RunsToTheEnd/<file>), and the next sanitiser run names
// the file instead.
// ===========================================================================

// Issue #203, as it was reported: the numbers 1, 2 and 3 in a column added without a type, unloaded
// into an array, totalled 1 and averaged 1/3. Two changes answer it together: a column with no type
// keeps the number that was written, and Sum adds every element. This pins the script, end to end.
TEST(RuntimeTest, AColumnUnloadedIntoAnArraySumsAndAveragesItsNumbers) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var n public; var total public; var mean public; var projected public;\n")
		wxT("var t; t = New ValueTable;\n")
		wxT("t.Columns.AddColumn(\"A\");\n")
		wxT("var r; r = t.Add(); r.A = 1;\n")
		wxT("r = t.Add(); r.A = 2;\n")
		wxT("r = t.Add(); r.A = 3;\n")
		wxT("var col; col = t.UnloadColumn(\"A\");\n")
		wxT("n = col.Count();\n")
		wxT("total = col.Sum();\n")
		wxT("mean = col.Average();\n")
		wxT("projected = col.Sum(Function(x) Return x EndFunction);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("n"), v));
	EXPECT_EQ(3, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("total"), v));
	EXPECT_EQ(ibValueTypes::TYPE_NUMBER, v.GetType());
	EXPECT_EQ(6, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("mean"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("projected"), v));
	EXPECT_EQ(6, v.GetInteger());
}

// An aggregate over a table walks ROWS: with nothing named they were added as they were, a row plus a row is text, and
// `(from x in arr select x).Sum()` answered `ValueTableRow` (2026-11-19, the demo base, when that query answered a
// table; since 2026-12-16 it answers the numbers, and the table here is made by ToValueTable). The aggregate hands each
// row the verb with the column the call names (ibValueModelReturnLine::DispatchLinqMethod) - on the dispatcher's road
// and on a chain the loop would have compiled; a Select still compiles and makes its own values. A row is never added
// unnamed, of one column or several: the column is said, not guessed.
TEST(RuntimeTest, AnAggregateOverRowsTakesTheColumnItIsNamed) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var total public; var low public; var high public; var mean public; var filtered public;\n")
		wxT("var projected public; var second public; var unnamed public; var notAdded public;\n")
		wxT("var arr; arr = New Array; arr.Add(1); arr.Add(2); arr.Add(3);\n")
		wxT("var q; q = arr.ToValueTable();\n")
		wxT("total = q.Sum(\"Value\"); low = q.Min(\"Value\"); high = q.Max(\"Value\"); mean = q.Average(\"Value\");\n")
		wxT("filtered = q.Where(Function(r) Return r.Value > 1 EndFunction).Sum(\"Value\");\n")
		wxT("projected = q.Select(Function(r) Return r.Value * 10 EndFunction).Sum();\n")
		wxT("var t; t = New ValueTable; t.Columns.AddColumn(\"A\"); t.Columns.AddColumn(\"B\");\n")
		wxT("var r; r = t.Add(); r.A = 1; r.B = 2;\n")
		wxT("r = t.Add(); r.A = 10; r.B = 20;\n")
		wxT("second = t.Sum(\"B\");\n")
		wxT("unnamed = False;\n")
		wxT("Try\n")
		wxT("  q.Sum();\n")
		wxT("Except\n")
		wxT("  unnamed = True;\n")
		wxT("EndTry;\n")
		wxT("var words; words = New ValueTable; words.Columns.AddColumn(\"Name\");\n")
		wxT("r = words.Add(); r.Name = \"bolt\";\n")
		wxT("notAdded = False;\n")
		wxT("Try\n")
		wxT("  words.Sum(\"Name\");\n")
		wxT("Except\n")
		wxT("  notAdded = True;\n")
		wxT("EndTry;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("total"), v));
	EXPECT_EQ(ibValueTypes::TYPE_NUMBER, v.GetType());
	EXPECT_EQ(6, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("low"), v));
	EXPECT_EQ(1, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("high"), v));
	EXPECT_EQ(3, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("mean"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("filtered"), v));
	EXPECT_EQ(5, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("projected"), v));
	EXPECT_EQ(60, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("second"), v));
	EXPECT_EQ(22, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("unnamed"), v));
	EXPECT_TRUE(v.GetBoolean()) << "rows were aggregated with no column named";
	ASSERT_TRUE(pu.GetPropVal(wxT("notAdded"), v));
	EXPECT_TRUE(v.GetBoolean()) << "a column of text was added up";
}

// Issue #416: whether a table has a column was answerable only by trying to read it. The column
// collection now answers Find(name) — the column, in any case, or Undefined — and Count(). The two
// verbs it had before keep working after them (a method number is a position in the member table).
// A ROW'S CELL BY THE PLACE OF ITS COLUMN, as by its name: `row[0] = x` was refused as an array that cannot be set (2026-12-30).
TEST(RuntimeTest, ARowsCellIsReadAndWrittenByTheColumnsPlace) {
	const ibString table = wxT("  var t; var row; t = New ValueTable(); t.Columns.AddColumn(\"A\"); t.Columns.AddColumn(\"B\"); row = t.Add();\n");
	EXPECT_EQ(CountThroughFilter(table + wxT("  row[0] = 5; row[1] = 7;\n  Return row.A * 10 + row.B;\n")), 57);
	EXPECT_EQ(CountThroughFilter(table + wxT("  row.A = 5; row.B = 7;\n  Return row[1] * 10 + row[0] + row[\"A\"];\n")), 80);
	EXPECT_ANY_THROW(CountThroughFilter(table + wxT("  Return row[2];\n")));
}

TEST(RuntimeTest, TableColumnsFindAColumnByNameOrAnswerUndefined) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var found public; var foundName public; var missing public; var before public; var after public;\n")
		wxT("var t; t = New ValueTable;\n")
		wxT("t.Columns.AddColumn(\"Amount\");\n")
		wxT("t.Columns.AddColumn(\"Note\");\n")
		wxT("before = t.Columns.Count();\n")
		wxT("var col; col = t.Columns.Find(\"amount\");\n")
		wxT("found = col <> Undefined;\n")
		wxT("foundName = col.Name;\n")
		wxT("missing = t.Columns.Find(\"Price\") = Undefined;\n")
		wxT("t.Columns.RemoveColumn(\"Note\");\n")
		wxT("after = t.Columns.Count();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("before"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("found"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("foundName"), v));
	EXPECT_EQ(ibT("Amount"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("missing"), v));
	EXPECT_TRUE(v.GetBoolean());
	ASSERT_TRUE(pu.GetPropVal(wxT("after"), v));
	EXPECT_EQ(1, v.GetInteger());
}

TEST(RuntimeTest, AnArrayWalkedAndRewalkedIsLetGoOfOnce) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var total public; var kept public;\n")
		wxT("var arr; arr = New Array;\n")
		wxT("arr.Add(10); arr.Add(20); arr.Add(30);\n")
		wxT("total = 0;\n")
		wxT("Foreach x In arr Do\n")
		wxT("  total = total + x;\n")
		wxT("EndDo;\n")
		// A second array, made from the first by a pipeline that walks it — the
		// iterator holds the source for the length of the fold, and the fold's own
		// result is then walked in its turn.
		wxT("var picked; picked = arr.Where(Function(v) Return v >= 20 EndFunction).ToArray();\n")
		wxT("kept = 0;\n")
		wxT("Foreach y In picked Do\n")
		wxT("  kept = kept + 1;\n")
		wxT("EndDo;\n")))
		<< "the shape this test is about did not compile";

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("total"), v));
	EXPECT_EQ(v.GetInteger(), 60) << "the walk itself must still be right";
	ASSERT_TRUE(pu.GetPropVal(wxT("kept"), v));
	EXPECT_EQ(v.GetInteger(), 2);

	// The frame goes here, with both arrays in it. That is the moment the nightly
	// caught: passing under a sanitiser is the whole assertion.
}

// A form's DataSource is the main attribute's cell. The cell holds a reference
// to the object. A script that writes DataSource.B must change that object,
// and a read-only slot must not answer as if the read had succeeded.
// The read is the module's half of a value's GetPropVal (ibValueModuleDataObject); the test reaches it
// through a form. A form is born against the session's frame (framedSession.h).
struct ReadableForm : ibValueForm {
	// A form with no module meta keeps a bind as any form does: in its maps, and so a row of its table.
	bool ReadBound(const ibString& name, ibValue& out) { return ibValueModuleDataObject::GetPropVal(FindProp(name), out); }
};

// The base goes down with the test. A session's teardown waits behind its queue in the base's worker pool
// (ibSession::Teardown), which starts a worker; left to the end of the process, the pool is stopped from the
// backend's static teardown, and on Windows its workers are gone by then and the wait for them never ends.
struct FormRuntime : BuiltInRuntime {
	void TearDown() override {
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

TEST_F(FormRuntime, AFormScriptWritesThroughDataSource) {
	// UNLISTED, as a harness's session is: a listed one gives itself back to its base's registry as
	// it goes, and this base's registry was never started — the request kept the session alive into the static
	// teardown, past the map of current sessions (ASan: heap-use-after-free; macOS: mutex lock failed).
	auto session = std::make_shared<FramedSession>(wxT("form-write"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	// The call holds ThisForm and releases it when the frame goes. A form on
	// the stack would be deleted by that release.
	ReadableForm* form = new ReadableForm();

	ibValuePtr<ibValueStructure> object(new ibValueStructure());
	object->Insert(ibValue(ibT("A")), ibValue(3));
	object->Insert(ibValue(ibT("B")), ibValue(0));

	ibValue held;
	held = static_cast<ibValue*>(static_cast<ibValueStructure*>(object));
	ibFormAttributeValue* attr = form->AddAttribute(wxT("Src"), g_valueStructureCLSID, ibValue());
	ASSERT_NE(attr, nullptr);
	form->SetMainAttribute(attr);
	attr->SetHeldValue(held);

	ibValue stale(ibT("stale"));
	stale.m_bReadOnly = true;
	EXPECT_FALSE(form->ReadBound(wxT("DataSource"), stale));
	EXPECT_EQ(stale.GetString(), wxT("stale"));

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	const ibValue formValue(static_cast<ibValue*>(form));
	cc.AddContextVariable(wxT("ThisForm"), formValue);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure Write()\n")
		wxT("  ThisForm.DataSource.B = ThisForm.DataSource.A;\n")
		wxT("EndProcedure\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();
	ASSERT_TRUE(pu.CallAsProc(wxT("Write")));

	ibValue got;
	ASSERT_TRUE(object->GetPropVal(object->FindProp(wxT("B")), got));
	EXPECT_EQ(got.GetInteger(), 3);
}

// Reading `Opened` is the engine's own step that runs a form's event, as Show runs beforeOpen.
class EventRunner : public ibValue {
public:
	explicit EventRunner(const ibValueForm* form) : ibValue(ibValueTypes::TYPE_VALUE, false), m_form(form) {}
	long FindProp(const ibString& strPropName) const override {
		return strPropName.IsSameAs(wxT("Opened"), false) ? 0 : wxNOT_FOUND;
	}
	bool GetPropVal(const long, ibValue& pvarPropVal) override {
		pvarPropVal = m_form->CallAsEvent(ibString(ibT("beforeOpen")));
		return true;
	}
private:
	const ibValueForm* m_form;
};

// A FORM'S EVENT GIVES ITS FAILURE TO WHOEVER RAISED IT (#887). A script that opens a form whose beforeOpen fails stops
// there, and the run says the failure as it leaves (#794). Kept by the form and answered as false, it was said by
// nobody - the window did not open, and nothing said why.
TEST_F(FormRuntime, AFormEventsFailureInsideARunIsSaid) {
	auto session = std::make_shared<FramedSession>(wxT("form-event-failure"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_CES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibMetaDataApplicationFile application;
	auto* const meta = dynamic_cast<ibValueMetaObjectFormBase*>(
		application.CreateMetaObject(g_metaSharedFormCLSID, application.GetRootMetaObject(), false));
	ASSERT_NE(meta, nullptr);
	meta->SetModuleText(wxT("procedure beforeOpen() { var s = New Structure(\"A\", 1); s = s[\"No\"]; }\n"));
	ibValuePtr<ibValueForm> form(new ibValueForm(ibFormRequest(), meta));
	ASSERT_TRUE(form->InitializeFormModule());

	ibValuePtr<EventRunner> runner(new EventRunner(form));
	ibCompileCode caller(wxT("caller"), wxT("memory"), false);
	caller.AddContextVariable(wxT("Form"), runner, false);
	ASSERT_TRUE(TryCompile(caller, wxT("var opened public; var after public;\nopened = Form.Opened; after = 7;\n")));

	ReportedFailures reported;
	const auto unitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& unit = *unitHolder;
	ibString error;
	EXPECT_FALSE(RunBound(caller, unit, error)) << "the failure reached the script";

	ibValue v;
	ASSERT_TRUE(unit.GetPropVal(wxT("after"), v));
	EXPECT_NE(v.GetInteger(), 7) << "the caller stopped at the form";
	EXPECT_EQ(reported.m_seen.size(), 1u) << "said once";
}

// A value that runs a module of its OWN, as an object of the application does: compiled, run and gone with it.
class OwnModuleRunner : public ibValue {
public:
	OwnModuleRunner() : ibValue(ibValueTypes::TYPE_VALUE, false) {}
	long FindProp(const ibString& strPropName) const override {
		return strPropName.IsSameAs(wxT("Built"), false) ? 0 : wxNOT_FOUND;
	}
	bool GetPropVal(const long, ibValue& pvarPropVal) override {
		ibCompileCode own(wxT("own"), wxT("memory"), false);
		own.Compile(wxT("var s = New Structure(\"A\", 1);\ns = s[\"No\"];\n"));
		const auto unit = std::make_shared<ibProcUnit>();
		ibByteBinder binder = own.CreateBinder();
		unit->Execute(own.m_cByteCode, binder);   // throws: the module is gone before the caller's frame hears it
		pvarPropVal = true;
		return true;
	}
};

// THE FAILURE IS SAID FROM WHERE IT HAPPENED, THOUGH THE MODULE IT HAPPENED IN IS GONE (#850). The outermost frame says
// it, and an object's module dies with the frame that held the object: the place kept a pointer into its bytecode, and
// the server fell reading it.
TEST_F(BuiltInRuntime, AFailureInAModuleGoneByTheReportIsSaid) {
	ibSession session(wxT("gone-module"), ibSessionKind::Workspace);
	ibSessionScope scope(&session);

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_CES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibValuePtr<OwnModuleRunner> object(new OwnModuleRunner());
	ibCompileCode caller(wxT("caller"), wxT("memory"), false);
	caller.AddContextVariable(wxT("Object"), object, false);
	ASSERT_TRUE(TryCompile(caller, wxT("function Build() { return Object.Built; }\nvar r = Build();\n")));

	ReportedFailures reported;
	const auto unitHolder = std::make_shared<ibProcUnit>();
	ibString error;
	EXPECT_FALSE(RunBound(caller, *unitHolder, error));
	EXPECT_EQ(error, wxT("Key 'No' not found!"));
	ASSERT_EQ(reported.m_seen.size(), 1u) << "said once";
	EXPECT_EQ(reported.m_seen.front().m_moduleName, wxT("own")) << "of the module it happened in";
	EXPECT_EQ(reported.m_seen.front().m_line, 2u);
}

// A module adds an attribute to its open form — a value table of columns a file decides, a flag — through
// ThisForm.Attributes, and reaches its value as ThisForm.<name> from then on. The form builds it; the script says
// only a name and a type. The list walks the attributes as Controls walks the controls — what each one IS, not what
// it holds — and the module can take away what it added and nothing else.
TEST_F(FormRuntime, AFormScriptAddsAndRemovesAnAttribute) {
	auto session = std::make_shared<FramedSession>(wxT("form-add-attribute"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	// HELD, unlike the form above: a METHOD call on ThisForm takes a reference and gives it back, and a form
	// at count zero is deleted by that release - the next ThisForm.<member> would read a freed object.
	ibValuePtr<ReadableForm> form(new ReadableForm());
	ASSERT_NE(form->AddAttribute(wxT("Designed"), g_valueStructureCLSID, ibValue()), nullptr);
	ibFormCommandValue* const reload = form->AddFormCommand(wxT("Reload"), wxT("OnReload"));
	ASSERT_NE(reload, nullptr);
	ibFormCommandValue* const refresh = form->AddFormCommand(wxT("Refresh"), wxT("OnRefresh"));
	ASSERT_NE(refresh, nullptr);
	// The module's names — ThisForm.Attributes and the rest — are bound as a form with no module has them bound.
	ASSERT_TRUE(form->InitializeFormModule());

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	const ibValue formValue(static_cast<ibValue*>(static_cast<ReadableForm*>(form)));
	cc.AddContextVariable(wxT("ThisForm"), formValue);
	// The global API as a transparent scope (Type), as a form module has it.
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc,
		// What Add answers is the attribute's structure; its value is ThisForm.<name>.
		wxT("Function Add()\n")
		wxT("  Made = ThisForm.Attributes.Add(\"Flag\", New TypeDescription(\"Boolean\"));\n")
		wxT("  ThisForm.Flag = Not ThisForm.Flag;\n")
		wxT("  Return Made.Name;\n")
		wxT("EndFunction\n")
		wxT("Function AddNumber()\n")
		wxT("  ThisForm.Attributes.Add(\"Amount\", New TypeDescription(\"Number\"));\n")
		wxT("  Return ThisForm.Amount;\n")
		wxT("EndFunction\n")
		wxT("Function FlagType()\n")
		wxT("  Return ThisForm.Attributes.Flag.Type;\n")
		wxT("EndFunction\n")
		wxT("Function Names()\n")
		wxT("  Names = \"\";\n")
		wxT("  Foreach Attribute In ThisForm.Attributes Do\n")
		wxT("    Names = Names + Attribute.Key + \"=\" + Attribute.Value.Name + \";\";\n")
		wxT("  EndDo;\n")
		wxT("  Return Names;\n")
		wxT("EndFunction\n")
		wxT("Function Count()\n")
		wxT("  Return ThisForm.Attributes.Count();\n")
		wxT("EndFunction\n")
		wxT("Function CommandName()\n")
		wxT("  Return ThisForm.Commands.Find(\"Reload\").Name + \"/\" + ThisForm.Commands[0].Name;\n")
		wxT("EndFunction\n")
		wxT("Procedure Recaption()\n")
		wxT("  ThisForm.Commands.Find(\"Reload\").Caption = \"Again\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure CommandClash()\n")
		wxT("  ThisForm.Commands.Find(\"Refresh\").Name = \"RELOAD\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure CommandUnnamed()\n")
		wxT("  ThisForm.Commands.Find(\"Refresh\").Name = \"\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure CommandRenamed()\n")
		wxT("  ThisForm.Commands.Find(\"Refresh\").Name = \"Renewed\";\n")
		wxT("  ThisForm.Commands.Renewed.Caption = \"Renewed\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure AddAgain(Name)\n")
		wxT("  ThisForm.Attributes.Add(Name, New TypeDescription(\"String\"));\n")
		wxT("EndProcedure\n")
		wxT("Procedure AddUntyped()\n")
		wxT("  ThisForm.Attributes.Add(\"Loose\", \"Boolean\");\n")
		wxT("EndProcedure\n")
		wxT("Procedure Remove(Name)\n")
		wxT("  ThisForm.Attributes.Remove(ThisForm.Attributes.Find(Name));\n")
		wxT("EndProcedure\n")
		// What the attribute is FOR: a value of a complex type a control is bound to and shows.
		wxT("Procedure BindTable(Table)\n")
		wxT("  ThisForm.Attributes.Add(\"Prices\", New TypeDescription(\"ValueTable\"));\n")
		wxT("  ThisForm.Prices.Columns.AddColumn(\"Price\", New TypeDescription(\"Number\"));\n")
		wxT("  Row = ThisForm.Prices.Add();\n")
		wxT("  Row.Price = 42;\n")
		wxT("  Table.Source = \"Prices\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure BindNowhere(Control)\n")
		wxT("  Control.Source = \"Prices.Nowhere\";\n")
		wxT("EndProcedure\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	// Add answers the attribute; a Boolean is born False, and the module wrote its negation through ThisForm.Flag.
	ibValue ret;
	ASSERT_TRUE(pu.CallAsFunc(wxT("Add"), ret));
	EXPECT_EQ(ret.GetString(), wxT("Flag"));
	ibFormAttributeValue* flag = form->GetAttribute(wxT("Flag"));
	ASSERT_NE(flag, nullptr);
	EXPECT_FALSE(flag->IsMain());
	ibValue held;
	ASSERT_TRUE(flag->GetValue(held));
	EXPECT_TRUE(held.GetBoolean());
	const ibFormId flagId = flag->GetId();

	// A Number is born 0: the entry is made a String first, and its "" is not converted into the number.
	ibValue amount;
	ASSERT_TRUE(pu.CallAsFunc(wxT("AddNumber"), amount));
	EXPECT_EQ(amount.GetType(), ibValueTypes::TYPE_NUMBER);
	EXPECT_EQ(amount.GetInteger(), 0);
	ibValue amountName(ibT("Amount"));
	ASSERT_TRUE(pu.CallAsProc(wxT("Remove"), amountName));

	// …its structure is read through the list: its type is the description it was added with.
	ibValue type;
	ASSERT_TRUE(pu.CallAsFunc(wxT("FlagType"), type));
	ibValueTypeDescription* description = nullptr;
	ASSERT_TRUE(type.ConvertToValue(description));
	EXPECT_TRUE(description->GetTypeDesc().ContainType(ibValueTypes::TYPE_BOOLEAN));

	// …and the list is walked as the controls' is: the name, and the attribute it names.
	ibValue names;
	ASSERT_TRUE(pu.CallAsFunc(wxT("Names"), names));
	EXPECT_EQ(names.GetString(), wxT("Designed=Designed;Flag=Flag;"));
	ibValue count;
	ASSERT_TRUE(pu.CallAsFunc(wxT("Count"), count));
	EXPECT_EQ(count.GetInteger(), 2);

	// The form's commands are a list of the same kind.
	ibValue command;
	ASSERT_TRUE(pu.CallAsFunc(wxT("CommandName"), command));
	EXPECT_EQ(command.GetString(), wxT("Reload/Reload"));
	// …and a command is written as a bar entry is (#804): through the door the inspector writes through, where a name
	// another command of the form has, in any case, is refused, said, and so is none.
	ASSERT_TRUE(pu.CallAsProc(wxT("Recaption")));
	EXPECT_EQ(reload->GetCaption(), ibString(ibT("Again")));
	EXPECT_ANY_THROW(pu.CallAsProc(wxT("CommandClash")));
	EXPECT_ANY_THROW(pu.CallAsProc(wxT("CommandUnnamed")));
	EXPECT_EQ(refresh->GetName(), ibString(ibT("Refresh")));
	// A name it takes is its member's name in ThisForm.Commands from then on: the form's names are made stale with it.
	ASSERT_TRUE(pu.CallAsProc(wxT("CommandRenamed")));
	EXPECT_EQ(refresh->GetName(), ibString(ibT("Renewed")));
	EXPECT_EQ(refresh->GetCaption(), ibString(ibT("Renewed")));

	// A name the form has already, in any case, a name that is not one, and a type that is not a description.
	ibValue name(ibT("flag"));
	EXPECT_THROW(pu.CallAsProc(wxT("AddAgain"), name), ibFrmServerException);
	ibValue notAName(ibT("2nd"));
	EXPECT_THROW(pu.CallAsProc(wxT("AddAgain"), notAName), ibFrmServerException);
	EXPECT_THROW(pu.CallAsProc(wxT("AddUntyped")), ibBackendRuntimeException);
	EXPECT_EQ(form->GetAttributeCount(), 2u);

	// The designed one stays; the added one goes, and a second time there is nothing to remove.
	ibValue designed(ibT("Designed"));
	EXPECT_THROW(pu.CallAsProc(wxT("Remove"), designed), ibFrmServerException);
	ibValue added(ibT("Flag"));
	ASSERT_TRUE(pu.CallAsProc(wxT("Remove"), added));
	EXPECT_EQ(form->GetAttribute(wxT("Flag")), nullptr);
	EXPECT_NE(form->GetAttribute(wxT("Designed")), nullptr);
	EXPECT_THROW(pu.CallAsProc(wxT("Remove"), added), ibBackendRuntimeException);

	// The table is bound by the path the script wrote, and what it shows is the attribute's own table, row and all.
	// The table is made as ThisForm.Controls.CreateControl makes it: `Type("Table")` would ask an application,
	// and this form has none.
	ibValueModelTableBox* table = dynamic_cast<ibValueModelTableBox*>(form->CreateControl(ibT("Table"), form));
	ASSERT_NE(table, nullptr);
	ibValue shown(static_cast<ibValue*>(table));
	ASSERT_TRUE(pu.CallAsProc(wxT("BindTable"), shown));
	ibValue tableValue, attributeValue;
	ASSERT_TRUE(table->GetControlValue(tableValue));
	ibFormAttributeValue* prices = form->GetAttribute(wxT("Prices"));
	ASSERT_NE(prices, nullptr);
	ASSERT_TRUE(prices->GetValue(attributeValue));
	ibValueModel* tableModel = nullptr;
	ibValueModel* attributeModel = nullptr;
	ASSERT_TRUE(tableValue.ConvertToValue(tableModel));
	ASSERT_TRUE(attributeValue.ConvertToValue(attributeModel));
	EXPECT_EQ(tableModel, attributeModel);
	EXPECT_EQ(table->GetSourceDesc().GetHopCount(), 1u);
	// …with a column for the one the module gave its table: a Source written at run time is a new table, as a written
	// Value is.
	EXPECT_EQ(table->GetChildCount(), 1u);

	// The removed attribute's id is not handed out again: the table would show what a control bound to it never meant.
	EXPECT_GT(prices->GetId(), flagId);

	// A path that names nothing there raises - and the binding stays the one the table had.
	EXPECT_THROW(pu.CallAsProc(wxT("BindNowhere"), shown), ibBackendRuntimeException);
	EXPECT_EQ(table->GetSourceDesc().GetHopCount(), 1u);

	// An attribute a control shows is not taken from under it.
	ibValue shownByTable(ibT("Prices"));
	EXPECT_THROW(pu.CallAsProc(wxT("Remove"), shownByTable), ibFrmServerException);
	EXPECT_NE(form->GetAttribute(wxT("Prices")), nullptr);

	// What the module added is not part of what the form was designed with: it is not written with it.
	ibDataNode written;
	form->WriteData(written);
	const auto attributes = written.FindChild(ibProtocol::ibView::ibFormDesigner::Attributes);
	ASSERT_TRUE(attributes.has_value());
	std::vector<ibFormId> stored;
	for (const ibDataNode& one : attributes->Children())
		stored.push_back(one.GetMetaId());
	ASSERT_EQ(stored.size(), 1u);   // Designed only - not Prices
	EXPECT_EQ(stored.front(), form->GetAttribute(wxT("Designed"))->GetId());
}

// A TABLE NAMES THE RECORD IT STANDS ON (#795) as a source does (GetSourceReference): a typed command of a list form
// runs on it, the form's command provider being its main table — the current row's reference, as Select hands it back.
// A value table's row is named by nothing outside it, so a table over one names none, on a row or off one, and hands
// no row in a reference's place. Its control value stays the model it is bound to. The table is bound and put on a row
// the way a module does it.
TEST_F(FormRuntime, ATableOverAValueTableNamesNoRecord) {
	auto session = std::make_shared<FramedSession>(wxT("form-table-row"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	ibValuePtr<ReadableForm> form(new ReadableForm());
	ASSERT_TRUE(form->InitializeFormModule());

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	const ibValue formValue(static_cast<ibValue*>(static_cast<ReadableForm*>(form)));
	cc.AddContextVariable(wxT("ThisForm"), formValue);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure Bind(Table)\n")
		wxT("  ThisForm.Attributes.Add(\"Prices\", New TypeDescription(\"ValueTable\"));\n")
		wxT("  ThisForm.Prices.Columns.AddColumn(\"Price\", New TypeDescription(\"Number\"));\n")
		wxT("  ThisForm.Prices.Add().Price = 1;\n")
		wxT("  ThisForm.Prices.Add().Price = 2;\n")
		wxT("  Table.Source = \"Prices\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure StandOn(Table, Index)\n")
		wxT("  Table.CurrentRow = ThisForm.Prices[Index];\n")
		wxT("EndProcedure\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	ibValueModelTableBox* table = dynamic_cast<ibValueModelTableBox*>(form->CreateControl(ibT("Table"), form));
	ASSERT_NE(table, nullptr);
	ibValue shown(static_cast<ibValue*>(table));
	ASSERT_TRUE(pu.CallAsProc(wxT("Bind"), shown));

	// Bound and on no row yet: it names nothing.
	EXPECT_EQ(table->GetSourceReference(), nullptr);

	ibValue second(1);
	ASSERT_TRUE(pu.CallAsProc(wxT("StandOn"), shown, second));

	// The control value is the model, as the binding reads it, and the table stands on a row of it…
	ibValue tableValue;
	ASSERT_TRUE(table->GetControlValue(tableValue));
	ibValueModel* tableModel = nullptr;
	ASSERT_TRUE(tableValue.ConvertToValue(tableModel));
	ASSERT_NE(table->GetCurrentLine(), nullptr);
	EXPECT_EQ(table->GetCurrentLine()->GetOwnerModel(), tableModel);

	// …which names no record: the row is a value of the table, not a reference.
	EXPECT_EQ(table->GetSourceReference(), nullptr);
}

// A TABLE TAKES A MODEL ONLY IF ITS BINDING YIELDS ONE (#787), through the door any value comes into it by
// (SetControlValue). Read straight into the model's holder, what the binding yielded was called as a model whatever it
// was: a table bound to a form's object called the object through another class's table of methods, and the designer
// fell. Bound here to an attribute holding a structure: the table's value is never the structure, and its commands,
// asked of a table that resolves its model through the binding, are asked of no structure - the call is the assertion.
// The form answers with an application, as one opened from it does: a table given no model makes the one its type makes
// (CreateValue), and that asks the application.
struct TableForm : ReadableForm {
	const ibMetaData* m_metaData = nullptr;
	const ibMetaData* GetMetaData() const override { return m_metaData; }
};

TEST_F(FormRuntime, ATableTakesAModelOnlyIfItsBindingYieldsOne) {
	auto session = std::make_shared<FramedSession>(wxT("form-table-no-model"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	ibMetaDataApplicationFile cfg;
	ibValuePtr<TableForm> form(new TableForm());
	form->m_metaData = &cfg;
	ASSERT_TRUE(form->InitializeFormModule());

	ibValuePtr<ibValueStructure> object(new ibValueStructure());
	ibFormAttributeValue* attr = form->AddAttribute(wxT("Src"), g_valueStructureCLSID, ibValue());
	ASSERT_NE(attr, nullptr);
	attr->SetHeldValue(ibValue(static_cast<ibValue*>(static_cast<ibValueStructure*>(object))));

	ibValueModelTableBox* table = dynamic_cast<ibValueModelTableBox*>(form->CreateControl(ibT("Table"), form));
	ASSERT_NE(table, nullptr);
	ASSERT_TRUE(table->SetPropVal(table->FindProp(ibT("Source")), ibValue(ibString(ibT("Src")))));

	ibValue shown;
	table->GetControlValue(shown);
	ibValueStructure* held = nullptr;
	EXPECT_FALSE(shown.ConvertToValue(held));

	table->GetStandardCommands(form->GetTypeForm());
}

// A TABLE GIVEN TO THE ATTRIBUTE OF AN OPEN FORM IS THE ONE SHOWN - its rows and its Version; the box took the attribute's as
// the form opened and never again (2026-12-30). Its Value is written into the attribute, as a field's is.
TEST_F(FormRuntime, ATableGivenToTheAttributeOfAnOpenFormIsTheOneShown) {
	auto session = std::make_shared<FramedSession>(wxT("form-table-given"), ibSessionKind::Workspace);
	KeyFrame frame(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	ibMetaDataApplicationFile cfg;
	ibValuePtr<TableForm> form(new TableForm());
	form->m_metaData = &cfg;
	ASSERT_TRUE(form->InitializeFormModule());

	const auto tableOf = [](int rows) {
		const ibValuePtr<ibValueModelTable> made(new ibValueModelTable());
		made->GetColumnCollection()->AddColumn(ibT("Price"), ibTypeDescription(g_valueNumberCLSID), ibT("Price"), 100);
		for (int i = 0; i < rows; i++)
			made->AppendRow();
		return ibValue(static_cast<ibValue*>(static_cast<ibValueModelTable*>(made)));
	};
	ibFormAttributeValue* const prices = form->AddAttribute(ibT("Prices"), g_valueTableCLSID, tableOf(5));
	ASSERT_NE(prices, nullptr);
	ibValueModelTableBox* const table = dynamic_cast<ibValueModelTableBox*>(form->CreateControl(ibT("Table"), form));
	ASSERT_NE(table, nullptr);
	ASSERT_TRUE(table->SetPropVal(table->FindProp(ibT("Source")), ibValue(ibString(ibT("Prices")))));

	const auto rows = [table] {
		ibDataNode request, response;
		request.SetValue(ibProtocol::ibForm::ibTable::Count, static_cast<std::int32_t>(100));
		EXPECT_TRUE(table->Fetch(request, response));
		return response.Children().size();
	};
	EXPECT_EQ(rows(), 5u);

	ASSERT_TRUE(prices->SetValueByPath({}, tableOf(2)));
	EXPECT_EQ(rows(), 2u);

	const ibValue written = tableOf(3);
	ASSERT_TRUE(table->SetPropVal(table->FindProp(ibT("Value")), written));
	EXPECT_EQ(rows(), 3u);
	ibValue held;
	ASSERT_TRUE(prices->GetValueByPath({}, held));
	EXPECT_EQ(held.GetRef(), written.GetRef());
}

// SEVERAL ROWS PICKED OUT ARE THE TABLE'S SelectedRows, in the order the client said them, and what deletes a row deletes each
// of them. They hold while the rows are those the client was shown: once some are gone, the current row alone.
TEST_F(FormRuntime, ATableDeletesTheRowsPickedOut) {
	auto session = std::make_shared<FramedSession>(wxT("form-table-rows"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	ibMetaDataApplicationFile cfg;
	ibValuePtr<TableForm> form(new TableForm());
	form->m_metaData = &cfg;
	ASSERT_TRUE(form->InitializeFormModule());

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	const ibValue formValue(static_cast<ibValue*>(static_cast<ReadableForm*>(form)));
	cc.AddContextVariable(wxT("ThisForm"), formValue);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure Bind(Table)\n")
		wxT("  ThisForm.Attributes.Add(\"Prices\", New TypeDescription(\"ValueTable\"));\n")
		wxT("  ThisForm.Prices.Columns.AddColumn(\"Price\", New TypeDescription(\"Number\"));\n")
		wxT("  ThisForm.Prices.Columns.AddColumn(\"Kind\", New TypeDescription(\"Number, String\"));\n")
		wxT("  For I = 1 To 5 Do\n")
		wxT("    ThisForm.Prices.Add().Price = I;\n")
		wxT("  EndDo;\n")
		wxT("  Table.Source = \"Prices\";\n")
		wxT("EndProcedure\n")
		wxT("Function Picked(Table)\n")
		wxT("  Text = \"\";\n")
		wxT("  ForEach Row In Table.SelectedRows Do\n")
		wxT("    Text = Text + Row.Price + \";\";\n")
		wxT("  EndDo;\n")
		wxT("  Return Text;\n")
		wxT("EndFunction\n")
		wxT("Function Named(Name)\n")
		wxT("  Return ThisForm.Controls[Name];\n")
		wxT("EndFunction\n")
		wxT("Function Left()\n")
		wxT("  Text = \"\";\n")
		wxT("  ForEach Row In ThisForm.Prices Do\n")
		wxT("    Text = Text + Row.Price + \";\";\n")
		wxT("  EndDo;\n")
		wxT("  Return Text;\n")
		wxT("EndFunction\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	ibValueModelTableBox* table = dynamic_cast<ibValueModelTableBox*>(form->CreateControl(ibT("Table"), form));
	ASSERT_NE(table, nullptr);
	ibValue shown(static_cast<ibValue*>(table));
	ASSERT_TRUE(pu.CallAsProc(wxT("Bind"), shown));

	const auto picked = [&] {
		ibValue text;
		EXPECT_TRUE(pu.CallAsFunc(wxT("Picked"), text, shown));
		return text.GetString().ToStdString();
	};
	const auto rows = [&] {
		ibDataNode request, response;
		request.SetValue(ibProtocol::ibForm::ibTable::Count, static_cast<std::int32_t>(100));
		EXPECT_TRUE(table->Fetch(request, response));
		std::vector<std::int32_t> handles;
		for (const ibDataNode& row : response.Children())
			handles.push_back(static_cast<std::int32_t>(row.GetMetaId()));
		return handles;
	};
	const auto pick = [&](std::int32_t row, const std::vector<std::int32_t>& with) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibEvent::Row, row);
		std::vector<ibDataValue> list;
		for (const std::int32_t one : with)
			list.push_back(ibDataValue::Int(one));
		if (!list.empty())
			args.AddField(ibProtocol::ibEvent::Rows, ibDataValue::Array(list));
		EXPECT_TRUE(table->OnClientEvent(ibProtocol::ibEvent::ibKind::Row, args));
	};

	// The table by its name in a variable, as `Controls[Name]` - and one the form has not, named in the refusal.
	ibValue named(table->GetControlName()), byName, absent(ibT("Weight"));
	ASSERT_TRUE(pu.CallAsFunc(wxT("Named"), byName, named));
	EXPECT_EQ(byName.GetRef(), static_cast<ibValue*>(table));
	try {
		pu.CallAsFunc(wxT("Named"), byName, absent);
		ADD_FAILURE() << "there is no such control";
	}
	catch (const ibCoreException& err) {
		EXPECT_NE(err.GetErrorDescription().Find(ibT("Weight")), ibNOT_FOUND) << err.GetErrorDescription().ToStdString();
	}

	const std::vector<std::int32_t> handles = rows();
	ASSERT_EQ(handles.size(), 5u);
	pick(handles[1], {});
	EXPECT_EQ(picked(), "2;") << "none beside it: the current row alone";
	pick(handles[3], { handles[1], handles[2], handles[3] });
	EXPECT_EQ(picked(), "4;") << "a table of one row takes one, whatever its client names";
	ibProperty* const mode = table->GetProperty(ibString(ibT("SelectionMode")));   // the table's own word, and nobody's else
	ASSERT_TRUE(ibPropertyGate::SetValue(table, mode, ibDataValue::Int(ibTableSelectionMode_MultiRow)));
	pick(handles[3], { handles[1], handles[2], handles[3] });
	EXPECT_EQ(picked(), "2;3;4;");

	const auto actions = table->GetStandardCommands(form->GetTypeForm());
	ibActionId remove = ibNOT_FOUND;
	for (unsigned int idx = 0; idx < actions.GetCount(); idx++)
		if (actions.GetNameById(actions.GetId(idx)) == ibString(ibT("Delete")))
			remove = actions.GetId(idx);
	ASSERT_NE(remove, ibNOT_FOUND);

	// A CELL WITH NOTHING IN IT YET IS TYPED INTO AS ANY OTHER: its value goes to the client, by which a client knows a cell
	// it may edit - a column of several types stands undefined until the person says which. Without it an entry's analytics
	// could not be entered, and its editor opened in the row's first column (2027-01-02).
	ibDataNode whole, typed;
	whole.SetValue(ibProtocol::ibForm::ibTable::Count, static_cast<std::int32_t>(100));
	ASSERT_TRUE(table->Fetch(whole, typed));
	EXPECT_EQ(typed.Children().size(), 5u);
	for (const ibDataNode& row : typed.Children()) {
		EXPECT_GE(row.Children().size(), 2u);
		for (const ibDataNode& cell : row.Children())
			EXPECT_TRUE(cell.Has(ibProtocol::ibForm::ibTable::Value));
	}

	// SET READ-ONLY, the table takes no command that changes its rows, whatever its client asks, and no cell of it an edit -
	// the form beside it does.
	ibProperty* const readOnly = table->GetProperty(ibString(ibT("ReadOnly")));
	ASSERT_NE(readOnly, nullptr);
	ASSERT_TRUE(ibPropertyGate::SetValue(table, readOnly, ibVariant(true)));
	ibDataNode asked;
	asked.SetValue(ibProtocol::ibEvent::Id, static_cast<std::int32_t>(remove));
	EXPECT_FALSE(table->OnClientEvent(ibProtocol::ibEvent::ibKind::Action, asked));
	EXPECT_EQ(rows().size(), 5u);
	// …its cells are entered to be read: said so, with no value to edit.
	ibDataNode read, answered;
	read.SetValue(ibProtocol::ibForm::ibTable::Count, static_cast<std::int32_t>(100));
	ASSERT_TRUE(table->Fetch(read, answered));
	for (const ibDataNode& row : answered.Children())
		for (const ibDataNode& cell : row.Children()) {
			EXPECT_TRUE(cell.GetValue<bool>(ibProtocol::ibForm::ibTable::ReadOnly));
			EXPECT_FALSE(cell.Has(ibProtocol::ibForm::ibTable::Value));
		}
	for (unsigned int idx = 0; idx < table->GetChildCount(); idx++)
		if (const ibValueModelTableBoxColumn* const column = dynamic_cast<ibValueModelTableBoxColumn*>(table->GetChild(idx)))
			EXPECT_TRUE(column->IsReadOnly());
	// …but those of a column closed by its own word are not entered at all, neither read nor opened (Max, 2026-12-29).
	const auto close = [&](bool closed) {
		for (unsigned int idx = 0; idx < table->GetChildCount(); idx++)
			if (ibValueModelTableBoxColumn* const column = dynamic_cast<ibValueModelTableBoxColumn*>(table->GetChild(idx)))
				EXPECT_TRUE(ibPropertyGate::SetValue(column, column->GetProperty(ibString(ibT("ReadOnly"))), ibVariant(closed)));
	};
	close(true);
	ibDataNode shut;
	ASSERT_TRUE(table->Fetch(read, shut));
	EXPECT_EQ(shut.Children().size(), 5u);
	for (const ibDataNode& row : shut.Children())
		for (const ibDataNode& cell : row.Children())
			EXPECT_FALSE(cell.Has(ibProtocol::ibForm::ibTable::ReadOnly));
	close(false);
	EXPECT_FALSE(form->IsViewOnly());
	ASSERT_TRUE(ibPropertyGate::SetValue(table, readOnly, ibVariant(false)));

	// CHOSEN, THEY COME BACK AS AN ARRAY, for a table that takes several rows — and as the one value for a table that takes one
	// (Max, 2026-12-27).
	struct ChoosingForm : TableForm {
		void NotifyChoice(ibValue& selected) override { m_chosen = selected; }
		ibValue m_chosen;
	};
	ibValuePtr<ChoosingForm> chooser(new ChoosingForm());
	table->SetChoiceMode();
	const auto choices = table->GetStandardCommands(form->GetTypeForm());
	ibActionId choose = ibNOT_FOUND;
	for (unsigned int idx = 0; idx < choices.GetCount(); idx++)
		if (choices.GetNameById(choices.GetId(idx)) == ibString(ibT("Select")))
			choose = choices.GetId(idx);
	ASSERT_NE(choose, ibNOT_FOUND);
	ibValueArray* chosen = nullptr;
	table->CallAsAction(choose, chooser);
	ASSERT_TRUE(chooser->m_chosen.ConvertToValue(chosen));
	EXPECT_EQ(chosen->Count(), 3u);
	ASSERT_TRUE(ibPropertyGate::SetValue(table, mode, ibDataValue::Int(ibTableSelectionMode_SingleRow)));
	table->CallAsAction(choose, chooser);
	EXPECT_FALSE(chooser->m_chosen.ConvertToValue(chosen));
	table->SetChoiceMode(false);
	ASSERT_TRUE(ibPropertyGate::SetValue(table, mode, ibDataValue::Int(ibTableSelectionMode_MultiRow)));
	table->CallAsAction(remove, form);

	ibValue left;
	ASSERT_TRUE(pu.CallAsFunc(wxT("Left"), left));
	EXPECT_EQ(left.GetString().ToStdString(), "1;5;");
	EXPECT_EQ(picked().find("2;"), std::string::npos) << picked();

	// …AND ONE ROW ALONE GOES THE SAME ROAD: with nothing picked out beside it, the current row is the one the command gets
	// (Max, 2026-12-27: "a single choice has to land there too, as one value").
	const std::vector<std::int32_t> stayed = rows();
	ASSERT_EQ(stayed.size(), 2u);
	pick(stayed.front(), {});
	table->CallAsAction(remove, form);
	ASSERT_TRUE(pu.CallAsFunc(wxT("Left"), left));
	EXPECT_EQ(left.GetString().ToStdString(), "5;");
}

// ⭐ A PERSON'S ADDITION AND DELETION ARE ASKED ABOUT BEFORE THE ROWS CHANGE (#1068). A table over `model`, its events
// written down as they come - with the rows there were at that moment, which is what tells "before" from "after" - and
// refused when told to. Its commands are run by their names, by the road the bar, the context menu and the keys end in.
struct RowEventsForm : FormRuntime {
	std::shared_ptr<FramedSession> m_session;
	std::unique_ptr<KeyFrame>      m_frame;
	std::unique_ptr<ibSessionScope> m_scope;
	std::unique_ptr<ibMetaDataApplicationFile> m_cfg;
	ibValuePtr<TableForm> m_form;
	std::unique_ptr<ibCompileCode> m_code;
	std::shared_ptr<ibProcUnit> m_unit;
	ibValueModelTableBox* m_table = nullptr;
	const short m_savedStyle = ibCompileCode::GetCodeStyle();

	void SetUp() override {
		FormRuntime::SetUp();
		if (IsSkipped())
			return;
		m_session = std::make_shared<FramedSession>(wxT("form-row-events"), ibSessionKind::Workspace);
		m_frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(m_session));
		m_session->Attach(m_frame.get());
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		m_cfg = std::make_unique<ibMetaDataApplicationFile>();
	}

	void TearDown() override {
		m_table = nullptr;
		m_unit.reset();
		m_code.reset();
		m_form = ibValuePtr<TableForm>();
		if (m_cfg) m_cfg->CloseDatabase();
		m_cfg.reset();
		ibCompileCode::SetCodeStyle(m_savedStyle);
		m_scope.reset();
		m_frame.reset();
		m_session.reset();
		FormRuntime::TearDown();
	}

	// The form with the table over `model`, whose column Qty the rows are told apart by.
	void Show(const ibValue& model) {
		m_form = new TableForm();
		m_form->m_metaData = m_cfg.get();
		ASSERT_TRUE(m_form->InitializeFormModule());
		ibFormAttributeValue* const attribute = m_form->AddAttribute(ibT("Lines"), g_valueTableCLSID, ibValue());
		ASSERT_NE(attribute, nullptr);
		attribute->SetHeldValue(model);
		m_table = dynamic_cast<ibValueModelTableBox*>(m_form->CreateControl(ibT("Table"), m_form));
		ASSERT_NE(m_table, nullptr);
		ASSERT_TRUE(m_table->SetPropVal(m_table->FindProp(ibT("Source")), ibValue(ibString(ibT("Lines")))));

		ibCompileCode::SetCodeStyle(CODE_VES);
		m_code = std::make_unique<ibCompileCode>(wxT("caller"), wxT("memory"), false);
		m_code->AddContextVariable(wxT("Box"), ibValue(static_cast<ibValue*>(m_table)));
		m_code->AddContextVariable(wxT("Lines"), model);
		ASSERT_TRUE(TryCompile(*m_code,
			wxT("var Seen public;\n")
			wxT("var Refuse public;\n")
			wxT("var Itself public;\n")
			wxT("Function Rows()\n")
			wxT("  Text = \"\";\n")
			wxT("  ForEach Row In Lines Do\n")
			wxT("    Text = Text + Row.Qty + \" \";\n")
			wxT("  EndDo;\n")
			wxT("  Return Text;\n")
			wxT("EndFunction\n")
			wxT("Function Picked()\n")
			wxT("  Text = \"\";\n")
			wxT("  ForEach Row In Box.SelectedRows Do\n")
			wxT("    Text = Text + Row.Qty + \" \";\n")
			wxT("  EndDo;\n")
			wxT("  Return Text;\n")
			wxT("EndFunction\n")
			wxT("Procedure Listen()\n")
			wxT("  Seen = \"\"; Refuse = False; Itself = False;\n")
			wxT("  Box.Events.BeforeAddRow = Procedure(Control, Cancel, Clone, Folder)\n")
			wxT("    Seen = Seen + \"add\" + ?(Clone, \" copy\", \"\") + ?(Folder, \" folder\", \"\") + \" at \" + Lines.Count() + \";\";\n")
			wxT("    If Itself Then Lines.Add().Qty = 77; EndIf;\n")
			wxT("    Cancel = Refuse;\n")
			wxT("  EndProcedure;\n")
			wxT("  Box.Events.OnAddRow = Procedure(Control, RowAdded) Seen = Seen + \"added;\"; EndProcedure;\n")
			wxT("  Box.Events.BeforeDeleteRow = Procedure(Control, Cancel)\n")
			wxT("    Seen = Seen + \"delete \" + Control.CurrentRow.Qty + \" of \" + Picked() + \"at \" + Lines.Count() + \";\";\n")
			wxT("    If Itself Then Lines.Delete(Control.CurrentRow); EndIf;\n")
			wxT("    Cancel = Refuse;\n")
			wxT("  EndProcedure;\n")
			wxT("  Box.Events.OnDeleteRow = Procedure(Control, RowDeleted) Seen = Seen + \"deleted;\"; EndProcedure;\n")
			wxT("EndProcedure\n")
			// A handler written for three parameters, as the event had.
			wxT("Procedure ListenWithThree()\n")
			wxT("  Box.Events.BeforeAddRow = Procedure(Control, Cancel, Clone) Seen = Seen + \"three;\"; Cancel = True; EndProcedure;\n")
			wxT("EndProcedure\n")
			// …and one that gives the table other rows.
			wxT("var Other public;\n")
			wxT("Procedure ListenAndReplace()\n")
			wxT("  Box.Events.BeforeAddRow = Procedure(Control, Cancel, Clone, Folder) Other = New ValueTable; Control.Value = Other; EndProcedure;\n")
			wxT("EndProcedure\n")
			wxT("Function OtherCount() Return Other.Count(); EndFunction\n")
			wxT("Procedure RefuseAll() Refuse = True; EndProcedure\n")
			wxT("Procedure DoItself(Value) Itself = Value; EndProcedure\n")
			wxT("Procedure AddByCode() Lines.Add().Qty = 9; EndProcedure\n")
			wxT("Procedure DeleteByCode() Lines.Delete(Lines[0]); EndProcedure\n")
			wxT("Function Heard()\n")
			wxT("  Text = Seen; Seen = \"\"; Return Text;\n")
			wxT("EndFunction\n")));
		m_unit = std::make_shared<ibProcUnit>();
		ibString err;
		ASSERT_TRUE(RunBound(*m_code, *m_unit, err)) << err.ToStdString();
		Do(ibT("Listen"));
		Fetch();
	}

	void Do(const ibString& procedure) { ASSERT_TRUE(m_unit->CallAsProc(procedure)); }

	std::string Ask(const ibString& function) {
		ibValue text;
		EXPECT_TRUE(m_unit->CallAsFunc(function, text));
		return text.GetString().ToStdString();
	}

	std::vector<std::int32_t> Fetch() {
		ibDataNode request, response;
		request.SetValue(ibProtocol::ibForm::ibTable::Count, static_cast<std::int32_t>(100));
		EXPECT_TRUE(m_table->Fetch(request, response));
		std::vector<std::int32_t> handles;
		for (const ibDataNode& row : response.Children())
			handles.push_back(static_cast<std::int32_t>(row.GetMetaId()));
		return handles;
	}

	// The cursor put on the row at `at`, as the client says it, and the rows picked out with it.
	void Stand(size_t at, const std::vector<size_t>& with = {}) {
		const std::vector<std::int32_t> handles = Fetch();
		ASSERT_LT(at, handles.size());
		ibDataNode args;
		args.SetValue(ibProtocol::ibEvent::Row, handles[at]);
		std::vector<ibDataValue> list;
		for (const size_t one : with)
			list.push_back(ibDataValue::Int(handles[one]));
		if (!list.empty())
			args.AddField(ibProtocol::ibEvent::Rows, ibDataValue::Array(list));
		ASSERT_TRUE(m_table->OnClientEvent(ibProtocol::ibEvent::ibKind::Row, args));
	}

	// The command of the table with that name, pressed in its context menu or by its key (the client sends the same).
	void Press(const ibString& name) {
		const auto actions = m_table->GetStandardCommands(m_form->GetTypeForm());
		for (unsigned int idx = 0; idx < actions.GetCount(); idx++)
			if (actions.GetNameById(actions.GetId(idx)) == name) {
				ibDataNode args;
				args.SetValue(ibProtocol::ibEvent::Id, static_cast<std::int32_t>(actions.GetId(idx)));
				EXPECT_TRUE(m_table->OnClientEvent(ibProtocol::ibEvent::ibKind::Action, args));
				return;
			}
		ADD_FAILURE() << "the table has no command " << name.ToStdString();
	}

	// Whatever it is over - a value table, a tabular section - a table asks the same.
	void CheckRowEvents() {
		// ADDED - asked with the rows there were, and added after; a copy says so.
		Stand(1);
		Press(ibT("Add"));
		EXPECT_EQ(Ask(ibT("Heard")), "add at 4;added;");
		EXPECT_EQ(Ask(ibT("Rows")), "1 2 0 3 4 ");
		Press(ibT("Delete"));
		EXPECT_EQ(Ask(ibT("Heard")), "delete 0 of 0 at 5;deleted;");
		Stand(1);
		Press(ibT("Copy"));
		EXPECT_EQ(Ask(ibT("Heard")), "add copy at 4;added;");
		EXPECT_EQ(Ask(ibT("Rows")), "1 2 2 3 4 ");

		// DELETED - the current row is the one to be deleted, and not its neighbour.
		Stand(2);
		Press(ibT("Delete"));
		EXPECT_EQ(Ask(ibT("Heard")), "delete 2 of 2 at 5;deleted;");
		EXPECT_EQ(Ask(ibT("Rows")), "1 2 3 4 ");

		// BY CODE - nobody is asked; what happened is told as ever.
		Do(ibT("AddByCode"));
		EXPECT_EQ(Ask(ibT("Heard")), "added;");
		Do(ibT("DeleteByCode"));
		EXPECT_EQ(Ask(ibT("Heard")).find("delete "), std::string::npos);
		EXPECT_EQ(Ask(ibT("Rows")), "2 3 4 9 ");

		// SEVERAL ROWS - asked once for all of them.
		ASSERT_TRUE(ibPropertyGate::SetValue(m_table, m_table->GetProperty(ibString(ibT("SelectionMode"))),
			ibDataValue::Int(ibTableSelectionMode_MultiRow)));
		Stand(2, { 1, 2 });
		Press(ibT("Delete"));
		EXPECT_EQ(Ask(ibT("Heard")), "delete 4 of 3 4 at 4;deleted;deleted;");
		EXPECT_EQ(Ask(ibT("Rows")), "2 9 ");

		// A HANDLER THAT DOES IT ITSELF and does not refuse: the row beside it is not the one asked about.
		Do(ibT("DoItself"), ibValue(true));
		Stand(0);
		Press(ibT("Delete"));
		EXPECT_EQ(Ask(ibT("Rows")), "9 ");

		// REFUSED - the rows stay as they were, and nothing is told after. The handler's own row is added: it does not ask
		// about itself.
		Do(ibT("RefuseAll"));
		Ask(ibT("Heard"));
		Press(ibT("Add"));
		EXPECT_EQ(Ask(ibT("Heard")), "add at 1;added;") << "its own";
		EXPECT_EQ(Ask(ibT("Rows")), "9 77 ");
		Do(ibT("DoItself"), ibValue(false));
		Stand(0, { 0, 1 });
		Press(ibT("Add"));
		Press(ibT("Copy"));
		Press(ibT("Delete"));
		EXPECT_EQ(Ask(ibT("Heard")), "add at 2;add copy at 2;delete 9 of 9 77 at 2;");
		EXPECT_EQ(Ask(ibT("Rows")), "9 77 ");

		Do(ibT("ListenWithThree"));
		Press(ibT("Add"));
		EXPECT_EQ(Ask(ibT("Heard")), "three;");
		EXPECT_EQ(Ask(ibT("Rows")), "9 77 ");
	}

	void Do(const ibString& procedure, ibValue argument) { ASSERT_TRUE(m_unit->CallAsProc(procedure, argument)); }

	template <class Model>
	static void Fill(Model* model, ibModelId column) {
		for (int qty = 1; qty <= 4; qty++)
			ASSERT_TRUE(static_cast<ibValueModel*>(model)->SetValueByMetaId(model->GetItem(model->AppendRow()), column, ibValue(qty)));
	}
};

TEST_F(RowEventsForm, AValueTableAsksBeforeItsRowsChange) {
	const ibValuePtr<ibValueModelTable> table(new ibValueModelTable());
	const auto* const qty = table->GetColumnCollection()->AddColumn(ibT("Qty"), ibTypeDescription(g_valueNumberCLSID), ibT("Qty"));
	ASSERT_NE(qty, nullptr);
	Fill(static_cast<ibValueModelTable*>(table), qty->GetColumnId());
	ASSERT_NO_FATAL_FAILURE(Show(ibValue(static_cast<ibValue*>(static_cast<ibValueModelTable*>(table)))));
	CheckRowEvents();
}

TEST_F(RowEventsForm, ATabularSectionAsksBeforeItsRowsChange) {
	auto* const tool = dynamic_cast<ibValueMetaObjectRecordData*>(
		m_cfg->CreateMetaObject(g_metaDataToolCLSID, m_cfg->GetRootMetaObject(), false));
	ASSERT_NE(tool, nullptr);
	tool->SetName(wxT("Invoice"));
	ibValueMetaObject* const goods = m_cfg->CreateMetaObject(g_metaTableCLSID, tool, false);
	ASSERT_NE(goods, nullptr);
	goods->SetName(wxT("Goods"));
	auto* const qty = dynamic_cast<ibValueMetaObjectAttribute*>(m_cfg->CreateMetaObject(g_metaAttributeCLSID, goods, false));
	ASSERT_NE(qty, nullptr);
	qty->SetName(wxT("Qty"));
	qty->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
	ASSERT_TRUE(m_cfg->RunDatabase());

	const ibValuePtr<ibValueRecordDataObject> object = tool->CreateRecordDataObjectValue();
	auto* const lines = dynamic_cast<ibValueTabularSectionDataObjectBase*>(object->GetTableByMetaId(goods->GetAppMetaId()));
	ASSERT_NE(lines, nullptr);
	Fill(lines, qty->GetAppMetaId());
	ASSERT_NO_FATAL_FAILURE(Show(ibValue(static_cast<ibValue*>(lines))));
	CheckRowEvents();
}

// NO ROW TO COPY OR TO DELETE - nothing is asked: the handler would read a current row that is not there.
TEST_F(RowEventsForm, NothingIsAskedOfAnEmptyTable) {
	const ibValuePtr<ibValueModelTable> table(new ibValueModelTable());
	table->GetColumnCollection()->AddColumn(ibT("Qty"), ibTypeDescription(g_valueNumberCLSID), ibT("Qty"));
	ASSERT_NO_FATAL_FAILURE(Show(ibValue(static_cast<ibValue*>(static_cast<ibValueModelTable*>(table)))));
	Press(ibT("Copy"));
	Press(ibT("Delete"));
	EXPECT_EQ(Ask(ibT("Heard")), "");
	Press(ibT("Add"));
	EXPECT_EQ(Ask(ibT("Heard")), "add at 0;added;");
}

// A HANDLER THAT GIVES THE TABLE OTHER ROWS has answered: what was asked about is not in them, and nothing is added to them.
TEST_F(RowEventsForm, NothingIsDoneToATableItsHandlerReplaced) {
	const ibValuePtr<ibValueModelTable> table(new ibValueModelTable());
	table->GetColumnCollection()->AddColumn(ibT("Qty"), ibTypeDescription(g_valueNumberCLSID), ibT("Qty"));
	ASSERT_NO_FATAL_FAILURE(Show(ibValue(static_cast<ibValue*>(static_cast<ibValueModelTable*>(table)))));
	Do(ibT("ListenAndReplace"));
	Press(ibT("Add"));
	EXPECT_EQ(Ask(ibT("OtherCount")), "0");
	EXPECT_EQ(Ask(ibT("Rows")), "");
}

// A FORM'S ATTRIBUTE IS ITS MEMBER THROUGH THE DOT WHEN THE FORM HAS A MODULE - `ThisForm.Debt` in the form's own module
// and `Form.Debt` where the form is handed over as a parameter, read and written, the same cell the module's bare `Debt`
// is. The module binds each attribute as a local of its own, and that local is a row of the module's on the form's
// table, ahead of the form's own row of the attribute: the dot found the module's row, which the dot may not read, and
// the attribute was "not a member of ClientForm". The table is read step by step now - the module's row keeps to itself
// and covers no public row of its name further on - so the dot takes the form's. A form without a module (the tests
// above) has no such row, so it takes a compiled module to see it. The module's own variable that is not public stays
// out of the dot's reach. A method is read the same way: the module's own procedure covers no method of the form's.
TEST_F(FormRuntime, AFormsAttributeIsItsMemberThroughTheDotBesideItsModule) {
	auto session = std::make_shared<FramedSession>(wxT("form-attribute-member"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibMetaDataApplicationFile cfg;
	auto* const creator = dynamic_cast<ibValueMetaObjectFormBase*>(
		cfg.CreateMetaObject(g_metaSharedFormCLSID, cfg.GetRootMetaObject(), false));
	ASSERT_NE(creator, nullptr);
	creator->SetModuleText(
		wxT("Var Hidden;\n")
		wxT("Function ReadDebt() Public\n")
		wxT("  Return ThisForm.Debt;\n")
		wxT("EndFunction\n")
		wxT("Procedure WriteDebt(Value) Public\n")
		wxT("  ThisForm.Debt = Value;\n")
		wxT("EndProcedure\n")
		wxT("Function BareDebt() Public\n")
		wxT("  Return Debt;\n")
		wxT("EndFunction\n")
		wxT("Procedure Toggle() Public\n")
		wxT("  ThisForm.ContractAvailable = Not ThisForm.ContractAvailable;\n")
		wxT("EndProcedure\n")
		wxT("Function IsShown()\n")
		wxT("  Return True;\n")
		wxT("EndFunction\n")
		wxT("Function BareShown() Public\n")
		wxT("  Return IsShown();\n")
		wxT("EndFunction\n"));

	ibValuePtr<ibValueForm> form(new ibValueForm(ibFormRequest(), creator));
	ASSERT_NE(form->AddAttribute(wxT("Debt"), g_valueNumberCLSID, ibValue(ibNumber(5))), nullptr);
	ibFormAttributeValue* const available = form->AddAttribute(wxT("ContractAvailable"), g_valueBooleanCLSID, ibValue(false));
	ASSERT_NE(available, nullptr);
	ASSERT_TRUE(form->InitializeFormModule());

	// In the form's own module: read through the dot, written through it into the cell the bare name reads.
	ibValue debt;
	ASSERT_TRUE(form->ExecAsFunc(wxT("ReadDebt"), debt));
	EXPECT_EQ(debt.GetInteger(), 5);
	ibValue seven(7);
	ASSERT_TRUE(form->ExecAsProc(wxT("WriteDebt"), seven));
	ASSERT_TRUE(form->ExecAsFunc(wxT("BareDebt"), debt));
	EXPECT_EQ(debt.GetInteger(), 7);
	ASSERT_TRUE(form->ExecAsProc(wxT("Toggle")));
	ibValue held;
	ASSERT_TRUE(available->GetValue(held));
	EXPECT_TRUE(held.GetBoolean());

	// The form handed to another module, as a shared module receives it.
	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function DebtOf(Form)\n")
		wxT("  Return Form.Debt;\n")
		wxT("EndFunction\n")
		wxT("Procedure Allow(Form)\n")
		wxT("  Form.ContractAvailable = Form.ReadOnly;\n")
		wxT("EndProcedure\n")
		wxT("Function ShownOf(Form)\n")
		wxT("  Return Form.IsShown();\n")
		wxT("EndFunction\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();
	ibValue handed(static_cast<ibValue*>(static_cast<ibValueForm*>(form)));
	ASSERT_TRUE(pu.CallAsFunc(wxT("DebtOf"), debt, handed));
	EXPECT_EQ(debt.GetInteger(), 7);
	ASSERT_TRUE(pu.CallAsProc(wxT("Allow"), handed));
	ASSERT_TRUE(available->GetValue(held));
	EXPECT_FALSE(held.GetBoolean());

	// The attribute's row is not the module's to hide - a debugger's watch walks it as the dot does - and the module's
	// own variable that is not public stays hidden.
	const long attributeRow = form->FindProp(wxT("Debt"));
	ASSERT_GE(attributeRow, 0);
	EXPECT_FALSE(form->IsPropScoped(attributeRow));
	const long hiddenRow = form->FindProp(wxT("Hidden"));
	ASSERT_GE(hiddenRow, 0);
	EXPECT_TRUE(form->IsPropScoped(hiddenRow));

	// A method step by step the same: the module's own `IsShown`, not public, is what its bare name calls, and it covers
	// no row of the form's - through the dot the form answers that it has not been shown.
	ibValue shown;
	ASSERT_TRUE(form->ExecAsFunc(wxT("BareShown"), shown));
	EXPECT_TRUE(shown.GetBoolean());
	ASSERT_TRUE(pu.CallAsFunc(wxT("ShownOf"), shown, handed));
	EXPECT_FALSE(shown.GetBoolean());
	const long shownRow = form->FindMethod(wxT("IsShown"));
	ASSERT_GE(shownRow, 0);
	EXPECT_FALSE(form->IsMethodScoped(shownRow));
}

// A BUTTON AS A TILE - the representation a finger presses: the picture large over the caption and a note under
// them. What the server says of it: the member of the button's own Representation, the note saved with the button,
// and the state a client draws from - the note going with a tile alone. The buttons are made by a form born against
// the session's frame, with the metadata a form lives on - a shared form of an application is its creator - through
// the factory the studio's comes to (NewObject), and read through what every control answers; they stand on the
// form itself, with no sizer between - their state does not ask for one.
struct TileForm : FormRuntime {
	std::shared_ptr<FramedSession> m_session;
	std::unique_ptr<KeyFrame> m_frame;
	std::unique_ptr<ibSessionScope> m_scope;
	std::unique_ptr<ibMetaDataApplicationFile> m_application;
	ibValuePtr<ibValueForm> m_form;

	void SetUp() override {
		FormRuntime::SetUp();
		if (IsSkipped() || HasFatalFailure())
			return;
		m_session = std::make_shared<FramedSession>(wxT("tile"), ibSessionKind::Workspace);
		m_frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(m_session));
		m_session->Attach(m_frame.get());
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		m_application = std::make_unique<ibMetaDataApplicationFile>();
		const ibValueMetaObjectFormBase* const creator = dynamic_cast<const ibValueMetaObjectFormBase*>(
			m_application->CreateMetaObject(g_metaSharedFormCLSID, m_application->GetRootMetaObject(), false));
		ASSERT_NE(creator, nullptr);
		m_form = ibValuePtr<ibValueForm>(new ibValueForm(ibFormRequest(), creator));
		ASSERT_EQ(m_form->GetMetaData(), m_application.get());
	}
	void TearDown() override {
		m_form = ibValuePtr<ibValueForm>();
		m_application.reset();
		m_scope.reset();
		m_frame.reset();
		m_session.reset();
		FormRuntime::TearDown();
	}

	// A button given its title, its note and where its picture stands the way a saved form gives them: through its node.
	ibValueFrame* Button(const ibString& title, const ibString& note, ibPictureLocation location) {
		ibValueFrame* const button = m_form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(m_form));
		EXPECT_NE(button, nullptr);
		if (button == nullptr)
			return nullptr;
		ibDataNode saved;
		EXPECT_TRUE(button->WriteData(saved));
		saved.SetField(ibT("Title"), ibDataValue::String(title));   // replaces; SetProperty would add a second
		saved.SetField(ibT("Note"), ibDataValue::String(note));
		saved.SetField(ibT("PictureLocation"), ibDataValue::Int(static_cast<int>(location)));
		EXPECT_TRUE(button->ReadData(saved));
		return button;
	}

	static ibDataNode State(ibValueFrame& control) {
		ibDataNode state;
		control.OnUpdate(state, nullptr);
		return state;
	}
	static ibString Text(const ibDataNode& state, const char* name) {
		const auto value = state.FindField(name);
		return value ? value->AsString() : ibString();
	}
	static int Number(const ibDataNode& state, const char* name) {
		const auto value = state.FindField(name);
		return value ? static_cast<int>(value->AsInt()) : -1;
	}
};

// Where a button's picture stands: where the button puts it, on the left, on the right, or a tile - under the numbers
// the client reads them by.
TEST(ButtonTile, ThePictureLocationsAreUnderTheProtocolsNumbers) {
	ibValueEnumPictureLocation location;
	location.CreateEnumeration();
	ASSERT_EQ(location.GetEnumCount(), 4u);
	EXPECT_EQ(location.GetEnumName(3), ibString(ibT("Tile")));
	EXPECT_EQ(static_cast<int>(ibPictureLocation_Auto), static_cast<int>(ibProtocol::ibForm::ibProperty::ibPictureLocation::Auto));
	EXPECT_EQ(static_cast<int>(ibPictureLocation_Left), static_cast<int>(ibProtocol::ibForm::ibProperty::ibPictureLocation::Left));
	EXPECT_EQ(static_cast<int>(ibPictureLocation_Right), static_cast<int>(ibProtocol::ibForm::ibProperty::ibPictureLocation::Right));
	EXPECT_EQ(static_cast<int>(ibPictureLocation_Tile), static_cast<int>(ibProtocol::ibForm::ibProperty::ibPictureLocation::Tile));
}

// How a button is drawn: a button, or a hyperlink - under the numbers the client reads them by.
TEST(ButtonTile, TheButtonViewsAreUnderTheProtocolsNumbers) {
	ibValueEnumButtonView view;
	view.CreateEnumeration();
	ASSERT_EQ(view.GetEnumCount(), 2u);
	EXPECT_EQ(view.GetEnumName(1), ibString(ibT("Hyperlink")));
	EXPECT_EQ(static_cast<int>(ibButtonView_Button), static_cast<int>(ibProtocol::ibForm::ibProperty::ibButtonView::Button));
	EXPECT_EQ(static_cast<int>(ibButtonView_Hyperlink), static_cast<int>(ibProtocol::ibForm::ibProperty::ibButtonView::Hyperlink));
}

// Saved with the button, as its title is - the location and the view under the names the client reads them by - and
// read back by one the form makes anew.
TEST_F(TileForm, TheNoteIsSavedWithTheButtonAndReadBack) {
	ibValueFrame* const written = Button(ibT("Tea"), ibT("12 pcs"), ibPictureLocation_Tile);
	ASSERT_NE(written, nullptr);
	ibDataNode node;
	ASSERT_TRUE(written->WriteData(node));
	EXPECT_EQ(Number(node, ibProtocol::ibForm::ibProperty::PictureLocation),
		static_cast<int>(ibProtocol::ibForm::ibProperty::ibPictureLocation::Tile));
	EXPECT_EQ(Number(node, ibProtocol::ibForm::ibProperty::View), static_cast<int>(ibProtocol::ibForm::ibProperty::ibButtonView::Button));

	ibValueFrame* const read = m_form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(read, nullptr);
	ASSERT_TRUE(read->ReadData(node));
	const ibDataNode state = State(*read);
	EXPECT_EQ(Text(state, ibProtocol::ibForm::ibState::Caption), ibString(ibT("Tea")));
	EXPECT_EQ(Text(state, ibProtocol::ibForm::ibState::Note), ibString(ibT("12 pcs")));

	// A form saved before there was a note - its node has no Note field at all - reads back with none.
	ibDataNode older;
	for (const auto& [name, value] : node.Fields())
		if (name != ibT("Note"))
			older.AddField(name, value);
	ibValueFrame* const old = m_form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(old, nullptr);
	ASSERT_TRUE(old->ReadData(older));
	EXPECT_EQ(Text(State(*old), ibProtocol::ibForm::ibState::Note), ibString());
}

// A script reads where the picture stands as a PictureLocation member; what the button shows stays the Representation
// every control has.
TEST_F(TileForm, ThePictureLocationIsAPictureLocation) {
	ibValueFrame* const button = Button(ibT("Tea"), ibT("12 pcs"), ibPictureLocation_Tile);
	ASSERT_NE(button, nullptr);
	ibValue location, representation;
	ASSERT_TRUE(button->GetPropVal(button->FindProp(ibT("PictureLocation")), location));
	EXPECT_EQ(location.GetClassName(), ibString(ibT("PictureLocation")));
	ASSERT_TRUE(button->GetPropVal(button->FindProp(ibT("Representation")), representation));
	EXPECT_EQ(representation.GetClassName(), ibString(ibT("Representation")));
}

// The state a client draws from: a tile carries its note; a picture anywhere else draws none, so carries none.
TEST_F(TileForm, TheStateCarriesTheNoteForATileAlone) {
	ibValueFrame* const tile = Button(ibT("Tea"), ibT("12 pcs"), ibPictureLocation_Tile);
	ASSERT_NE(tile, nullptr);
	const ibDataNode tiled = State(*tile);
	EXPECT_EQ(Text(tiled, ibProtocol::ibForm::ibState::Caption), ibString(ibT("Tea")));
	EXPECT_EQ(Text(tiled, ibProtocol::ibForm::ibState::Note), ibString(ibT("12 pcs")));
	// What it shows is decided as it is for any button: nothing bound, picture and text.
	EXPECT_EQ(Number(tiled, ibProtocol::ibForm::ibState::Representation),
		static_cast<int>(ibProtocol::ibForm::ibState::ibRepresentation::PictureAndText));

	for (const ibPictureLocation location : { ibPictureLocation_Auto, ibPictureLocation_Left, ibPictureLocation_Right }) {
		ibValueFrame* const beside = Button(ibT("Tea"), ibT("12 pcs"), location);
		ASSERT_NE(beside, nullptr);
		EXPECT_FALSE(State(*beside).FindField(ibProtocol::ibForm::ibState::Note).has_value()) << "a note is a tile's";
	}
}

// A FORM TRIED OUT IN THE STUDIO IS NEVER MODIFIED (Max, 2026-11-24: "the demo form ignores any change of being
// modified" — a date typed into one asked, on close, to save what nothing saves). The demonstration's document refuses
// the mark, and the form, which holds it as its document says, holds none either; a running form's document takes it.
// The form is TileForm's: born against the session's frame, with the metadata a form lives on.
struct FormDocument : TileForm {};

TEST_F(FormDocument, ADemonstrationTakesNoModification) {
	ibFormVisualDocumentDemo demonstration(static_cast<ibValueForm*>(m_form));
	demonstration.Modify(true);
	EXPECT_FALSE(demonstration.IsModified());
	EXPECT_FALSE(m_form->IsModified());
}

TEST_F(FormDocument, ARunningFormsDocumentTakesIt) {
	ibFormVisualDocument document(static_cast<ibValueForm*>(m_form));
	document.Modify(true);
	EXPECT_TRUE(document.IsModified());
	EXPECT_TRUE(m_form->IsModified());
}

// A FRAME SAYS NOTHING BEFORE THE PERSON IS KNOWN. It is made on the host's connection thread, which works for no session
// yet (ibClientInstance::CreateSession): said there, "Ready" was in the process's language, and a Ukrainian publication on
// a server that speaks English drew every command in Ukrainian and "Ready" under them (#956). It is said at the start.
TEST(ClientFrame, SaysNothingBeforeThePersonIsKnown) {
	ibClientFrameWorkspace frame(ibSessionHolder(), nullptr);
	EXPECT_TRUE(frame.GetStatusText().IsEmpty()) << frame.GetStatusText().ToStdString();
}

// …AND A DOCUMENT'S KIND IS NAMED IN THE LANGUAGE OF WHOEVER READS IT. The manager registers its templates as the frame is
// made, before the login: "Text document" and "External report" stood in English in everybody's File menu.
namespace {
const ibDictionary* t_readersSet = nullptr;
const ibDictionary* ReadersSet() { return t_readersSet; }
}

namespace {
int g_documentsGone = 0;

struct ibNotShownView : public ibView {
	virtual void OnDraw(ibDataNode& /*frame*/) override {}
	virtual bool OnCreate(ibDocument* /*doc*/, long /*flags*/) override { return false; }
};

struct ibNotShownDocument : public ibDocument {
	virtual ~ibNotShownDocument() { ++g_documentsGone; }
	virtual ibView* DoCreateView() override { return new ibNotShownView; }
};
}

// Gone with the view that did not show, the document was deleted by its maker a second time: an application closed while
// its home page came up crashed (2026-12-27).
TEST(ClientFrame, ADocumentStaysItsMakersWhenItsViewIsNotShown) {
	g_documentsGone = 0;
	ibDocument* const document = new ibNotShownDocument;
	EXPECT_FALSE(document->OnCreate(ibEmptyString, 0));
	ASSERT_EQ(g_documentsGone, 0);
	EXPECT_TRUE(document->GetViews().empty());
	document->DeleteAllViews();
	EXPECT_EQ(g_documentsGone, 1);
}

TEST(ClientFrame, ADocumentsKindIsNamedInTheLanguageOfWhoeverReadsIt) {
	// A language of the test's own: the shipped catalogs, once named, are read by every test after this one.
	std::error_code error;
	const std::filesystem::path lang = std::filesystem::temp_directory_path(error)
		/ ("oes_kinds_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	ASSERT_TRUE(std::filesystem::create_directories(lang / "qk", error));
	std::ofstream(lang / "qk" / "open_es.po", std::ios::binary) << "msgid \"\"\nmsgstr \"Content-Type: text/plain; charset=UTF-8\\n\"\n\n"
		"msgid \"Text document\"\nmsgstr \"Textual\"\n";
	ibDictionary::AddCatalogLookupPathPrefix(ibString::FromUTF8(reinterpret_cast<const char*>(lang.u8string().c_str())));
	const ibDictionary* const readers = ibDictionary::ForLanguage(ibT("qk"));
	std::filesystem::remove_all(lang, error);
	ASSERT_NE(readers, nullptr);
	const ibString* const word = readers->GetTranslatedString(ibT("Text document"));
	ASSERT_NE(word, nullptr);

	const ibDictionary::Source source = ibDictionary::SetSource(&ReadersSet);
	const ibDocManagerWorkspace manager;   // made where nobody's language is spoken
	t_readersSet = readers;
	std::vector<ibString> named;
	for (const ibDocTemplate* const kind : manager.GetTemplatesVector())
		named.push_back(kind->GetDescription());
	t_readersSet = nullptr;
	ibDictionary::SetSource(source);

	EXPECT_NE(named.end(), std::find(named.begin(), named.end(), *word));
	EXPECT_EQ(named.end(), std::find(named.begin(), named.end(), ibString(ibT("Text document"))));
}

// A FORM IS ASKED ONCE WHETHER IT CLOSES, IN THE WORK OF THE CLOSE (#880). Its handlers ran a second time as the tab was
// taken down, with the client's frame being drawn: a question or an error window there waited for an answer the client
// could not send, and its call never came back. The frame is a client's own, so what is closed here goes the road a
// client's close goes: the form, its tab marked, the tab gone with the next frame (DrainPendingCloses).
struct ClosingForms : FormRuntime {
	// A question is answered as a client answers it: the frame is drawn first, and the tabs already closed go with it.
	struct AnsweringFrame : ibClientFrameWorkspace {
		using ibClientFrameWorkspace::ibClientFrameWorkspace;
		int DoShowModalMessage(const ibString&, const ibString&, int) override {
			++m_questions;
			DrainPendingCloses();
			return m_answer;
		}
		int m_questions = 0;
		int m_answer = ibProtocol::ibRequest::ibMessage::ibStyle::No;
	};
	const short m_savedStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibClientSession> m_session;
	std::unique_ptr<AnsweringFrame> m_frame;
	std::unique_ptr<ibSessionScope> m_scope;
	std::unique_ptr<ibMetaDataApplicationFile> m_application;
	ibValueMetaObjectFormBase* m_creator = nullptr;

	void SetUp() override {
		FormRuntime::SetUp();
		if (IsSkipped() || HasFatalFailure())
			return;
		ibCompileCode::SetCodeStyle(CODE_CES);
		m_session = std::make_shared<ibClientSession>(wxT("closing-forms"), ibSessionKind::Workspace);
		m_frame = std::make_unique<AnsweringFrame>(
			ibApplicationInstance::GetSessionRegistry()->MintUnlisted(m_session), nullptr);
		m_scope = std::make_unique<ibSessionScope>(m_session.get());
		m_application = std::make_unique<ibMetaDataApplicationFile>();
		m_creator = dynamic_cast<ibValueMetaObjectFormBase*>(
			m_application->CreateMetaObject(g_metaSharedFormCLSID, m_application->GetRootMetaObject(), false));
		ASSERT_NE(m_creator, nullptr);
		m_creator->SetModuleText(
			wxT("var asked public; var closed public; var keep public; var chained public; var owner public;\n")
			wxT("procedure beforeClose(cancel) { asked = asked + 1; cancel = keep; if (chained) { owner.Close(); } }\n")
			wxT("procedure onClose() { closed = closed + 1; }\n")
			wxT("var shown public; var shows public;\n")
			wxT("procedure onOpen() { if (shows) { shown.Show(); } }\n"));
	}
	void TearDown() override {
		if (m_frame != nullptr)
			m_frame->CloseDocuments();
		m_application.reset();
		m_scope.reset();
		m_frame.reset();
		m_session.reset();
		ibCompileCode::SetCodeStyle(m_savedStyle);
		FormRuntime::TearDown();
	}

	// A form not shown yet; `owner` is the form it is opened from.
	ibValuePtr<ibValueForm> Make(ibValueForm* owner = nullptr) {
		ibValuePtr<ibValueForm> form(new ibValueForm(ibFormRequest(), m_creator, owner));
		EXPECT_TRUE(form->InitializeFormModule());
		Set(form, wxT("asked"), ibValue(0));
		Set(form, wxT("closed"), ibValue(0));
		Set(form, wxT("keep"), ibValue(false));
		Set(form, wxT("chained"), ibValue(false));
		Set(form, wxT("shows"), ibValue(false));
		return form;
	}
	// …and shown in a tab of its own; opened from `owner`, it is that form's child and closes with it.
	ibValuePtr<ibValueForm> Open(ibValueForm* owner = nullptr) {
		const ibValuePtr<ibValueForm> form = Make(owner);
		form->ShowForm();
		EXPECT_NE(form->GetVisualDocument(), nullptr);
		return form;
	}
	static void Set(ibValueForm* form, const ibString& name, const ibValue& value) {
		EXPECT_TRUE(form->GetProcUnit()->SetPropVal(name, value));
	}
	static int Count(ibValueForm* form, const ibString& name) {
		ibValue count;
		EXPECT_TRUE(form->GetProcUnit()->GetPropVal(name, count));
		return count.GetInteger();
	}
};

TEST_F(ClosingForms, AFormsCloseRunsItsHandlersOnce) {
	const ibValuePtr<ibValueForm> form = Open();
	ASSERT_EQ(m_frame->TabCount(), 1u);

	EXPECT_TRUE(form->CloseForm());
	EXPECT_EQ(Count(form, wxT("asked")), 1);
	EXPECT_EQ(Count(form, wxT("closed")), 1);

	EXPECT_TRUE(form->CloseForm()) << "closed already, and waiting to go";
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u);
	EXPECT_EQ(Count(form, wxT("asked")), 1) << "nothing is asked as the tab goes";
	EXPECT_EQ(Count(form, wxT("closed")), 1);
}

TEST_F(ClosingForms, AFormThatRefusesStays) {
	const ibValuePtr<ibValueForm> form = Open();
	Set(form, wxT("keep"), ibValue(true));

	EXPECT_FALSE(form->CloseForm());
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 1u);
	EXPECT_EQ(Count(form, wxT("asked")), 1);
	EXPECT_EQ(Count(form, wxT("closed")), 0);
}

// WHAT STANDS BESIDE A FORM — a page is a child of its form: brought up again when it is picked, gone back from as it closes, gone
// with the form (2026-12-28).
TEST_F(ClosingForms, APageOfAFormIsBroughtUpAndGoesWithIt) {
	const ibValuePtr<ibValueForm> form = Open();
	const ibValuePtr<ibValueForm> page = Open(form);
	ibFormVisualDocument* const document = form->GetVisualDocument();
	const ibAppMetaId files(0, 1500);
	const auto active = [this]() { return m_frame->Tab(m_frame->ActiveTab())->GetDocument(); };
	EXPECT_EQ(page->GetVisualDocument()->GetDocParent(), document);
	EXPECT_FALSE(page->GetVisualDocument()->GetPage().IsOk()) << "opened from the form, and not as a page of it";
	EXPECT_FALSE(document->ShowPage(files)) << "a form of no object has no pages to open";
	page->GetVisualDocument()->SetPage(files);

	EXPECT_TRUE(document->ShowPage(ibAppMetaId()));
	EXPECT_EQ(active(), document) << "no page is the form itself";
	EXPECT_TRUE(document->ShowPage(files));
	EXPECT_EQ(active(), page->GetVisualDocument());
	EXPECT_EQ(m_frame->TabCount(), 2u) << "brought up, not opened again";

	EXPECT_TRUE(page->CloseForm());
	m_frame->DrainPendingCloses();
	EXPECT_EQ(active(), document) << "a page closed goes back to its form";

	Open(form)->GetVisualDocument()->SetPage(files);
	EXPECT_TRUE(form->CloseForm());
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u) << "the page goes with its form";
}

TEST_F(ClosingForms, AFormClosingWithItsOwnerIsAskedWithIt) {
	const ibValuePtr<ibValueForm> owner = Open();
	const ibValuePtr<ibValueForm> child = Open(owner);
	ASSERT_EQ(m_frame->TabCount(), 2u);

	Set(child, wxT("keep"), ibValue(true));
	EXPECT_FALSE(owner->CloseForm()) << "the child keeps its owner open";
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 2u);
	EXPECT_EQ(Count(owner, wxT("closed")), 0) << "onClose waits until all agreed";
	EXPECT_EQ(Count(child, wxT("closed")), 0);

	Set(child, wxT("keep"), ibValue(false));
	EXPECT_TRUE(owner->CloseForm());
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u);
	EXPECT_EQ(Count(owner, wxT("asked")), 2) << "once a close";
	EXPECT_EQ(Count(child, wxT("asked")), 2);
	EXPECT_EQ(Count(owner, wxT("closed")), 1);
	EXPECT_EQ(Count(child, wxT("closed")), 1);
}

// A form's handler closes the form it was opened from, which would close it too: neither is asked twice, and the owner
// waits for the child, whose question is still unanswered, before it is taken down.
TEST_F(ClosingForms, AFormsHandlerMayCloseItsOwner) {
	const ibValuePtr<ibValueForm> owner = Open();
	const ibValuePtr<ibValueForm> child = Open(owner);
	Set(child, wxT("owner"), ibValue(static_cast<ibValue*>(static_cast<ibValueForm*>(owner))));
	Set(child, wxT("chained"), ibValue(true));
	child->GetVisualDocument()->Modify(true);

	EXPECT_TRUE(child->CloseForm());
	EXPECT_EQ(m_frame->m_questions, 1);
	EXPECT_EQ(m_frame->TabCount(), 2u) << "nothing goes from under the handler";
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u);
	EXPECT_EQ(Count(owner, wxT("asked")), 1);
	EXPECT_EQ(Count(child, wxT("asked")), 1);
	EXPECT_EQ(Count(owner, wxT("closed")), 1);
	EXPECT_EQ(Count(child, wxT("closed")), 1);
}

// A SHARED FORM ASKED FOR BY THE KEY IT IS OPEN UNDER IS THAT ONE, as an object's form is; it was made anew each time, a
// second tab under one key (2026-12-30). Closed, or asked for by another key, it is a new form.
TEST_F(ClosingForms, ASharedFormAskedForByItsKeyIsTheOneOpen) {
	const ibGuid key = ibNewUniqueGuid;
	const ibFormPtr<ibBackendValueForm> first = m_creator->GetObjectForm(ibFormRequest(ibString(), key));
	ASSERT_TRUE(first);
	first->ShowForm();
	ASSERT_EQ(m_frame->TabCount(), 1u);

	EXPECT_EQ(m_creator->GetObjectForm(ibFormRequest(ibString(), key)).Get(), first.Get());
	EXPECT_NE(m_creator->GetObjectForm(ibFormRequest(ibString(), ibGuid(ibNewUniqueGuid))).Get(), first.Get());

	EXPECT_TRUE(first->CloseForm());
	m_frame->DrainPendingCloses();
	EXPECT_NE(m_creator->GetObjectForm(ibFormRequest(ibString(), key)).Get(), first.Get());
}

// A form its owner shows from onOpen is the owner's child as any other: the owner had no document while its onOpen ran,
// and the form stood on its own, left behind when the owner closed.
TEST_F(ClosingForms, AFormShownFromItsOwnersOnOpenClosesWithIt) {
	const ibValuePtr<ibValueForm> owner = Make();
	const ibValuePtr<ibValueForm> child = Make(owner);
	Set(owner, wxT("shown"), ibValue(static_cast<ibValue*>(static_cast<ibValueForm*>(child))));
	Set(owner, wxT("shows"), ibValue(true));
	owner->ShowForm();
	ASSERT_NE(owner->GetVisualDocument(), nullptr);
	ASSERT_NE(child->GetVisualDocument(), nullptr);
	EXPECT_EQ(child->GetVisualDocument()->GetDocParent(), owner->GetVisualDocument());
	ASSERT_EQ(m_frame->TabCount(), 2u);

	EXPECT_TRUE(owner->CloseForm());
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u);
	EXPECT_EQ(Count(child, wxT("asked")), 1);
	EXPECT_EQ(Count(child, wxT("closed")), 1);
	Set(owner, wxT("shown"), ibValue());   // each holds the other
}

// Every tab is asked, though those closed before it go while it asks: walked by their places, the third was passed over.
TEST_F(ClosingForms, CloseAllAsksEveryTabWhileTheClosedOnesGo) {
	const ibValuePtr<ibValueForm> first = Open();
	const ibValuePtr<ibValueForm> second = Open();
	const ibValuePtr<ibValueForm> third = Open();
	ASSERT_EQ(m_frame->TabCount(), 3u);
	second->GetVisualDocument()->Modify(true);

	EXPECT_TRUE(m_frame->CloseAll());
	EXPECT_EQ(m_frame->m_questions, 1) << "what is unsaved is asked about once";
	EXPECT_EQ(Count(third, wxT("asked")), 1);
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u);
	EXPECT_EQ(m_frame->m_questions, 1) << "and not as the tabs go";
}

TEST_F(ClosingForms, CloseAllStopsAtTheTabThePersonKeeps) {
	const ibValuePtr<ibValueForm> first = Open();
	const ibValuePtr<ibValueForm> second = Open();
	const ibValuePtr<ibValueForm> third = Open();
	second->GetVisualDocument()->Modify(true);
	m_frame->m_answer = ibProtocol::ibRequest::ibMessage::ibStyle::Cancel;

	EXPECT_FALSE(m_frame->CloseAll());
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 2u);
	EXPECT_EQ(Count(second, wxT("closed")), 0);
	EXPECT_EQ(Count(third, wxT("asked")), 0) << "the rest stay, unasked";
	second->GetVisualDocument()->Modify(false);   // nothing left to ask as the frame goes
}

// The documents are asked down the whole tree, but for one that outlives its owner; the taking down asks none.
TEST_F(ClosingForms, ADocumentIsAskedBeforeItGoesAndNotAsItGoes) {
	struct AskedDocument : ibMetaDocument {
		using ibMetaDocument::ibMetaDocument;
		bool OnSaveModified() override { ++m_asked; return m_agrees; }
		bool IsCloseOnOwnerClose() const override { return m_goesWithOwner; }
		int  m_asked = 0;
		bool m_agrees = true;
		bool m_goesWithOwner = true;
	};
	AskedDocument owner;
	AskedDocument child(&owner);
	AskedDocument grandchild(&child);

	grandchild.m_agrees = false;
	EXPECT_FALSE(owner.CanClose());
	EXPECT_EQ(grandchild.m_asked, 1);

	child.m_goesWithOwner = false;
	EXPECT_TRUE(owner.CanClose()) << "a document that stays has nothing to answer for";
	EXPECT_EQ(child.m_asked, 1);

	grandchild.Close();
	EXPECT_EQ(grandchild.m_asked, 1);
}

// WHETHER AN ELEMENT TAKES AN EVENT IS ASKED OF THE ELEMENT and of all it stands in.
TEST_F(ClosingForms, AnEventIsRefusedByWhatIsHiddenOrDisabled) {
	const ibValuePtr<ibValueForm> form = Open();
	ibValueFrame* const layout = form->CreateControl(ibT("Layout"), static_cast<ibValueForm*>(form));
	ASSERT_NE(layout, nullptr);
	ibValueFrame* const inner = form->CreateControl(ibT("Layout"), layout);   // shown whatever it holds, as a field or a button is not
	ASSERT_NE(inner, nullptr);
	const ibFormId there = inner->EnsureControlId();
	const auto set = [](ibValueFrame* control, const ibChar* name, bool value) {
		EXPECT_TRUE(ibPropertyGate::SetValue(control, control->GetProperty(ibString(name)), ibVariant(value)));
	};
	const auto taken = [&]() { return form->DispatchEvent(there, ibProtocol::ibEvent::ibKind::Focus, ibDataNode()); };

	EXPECT_TRUE(taken());
	for (ibValueFrame* const control : { inner, layout }) {
		for (const ibChar* const name : { ibT("Enabled"), ibT("Visible") }) {
			set(control, name, false);
			EXPECT_FALSE(taken()) << ibString(name).ToStdString();
			set(control, name, true);
			EXPECT_TRUE(taken()) << ibString(name).ToStdString();
		}
	}
}

// WHAT A PERSON DOES, DONE BY CODE (a scenario's Press and Enter) goes by the door their client's act comes in by: a bar's command
// by its name, a field's value with what it runs — and what they are not offered is refused.
TEST_F(ClosingForms, AControlIsPressedAndEnteredAsAPersonDoes) {
	const ibValuePtr<ibValueForm> form = Open();
	ibValueFrame* const field = form->CreateControl(ibT("Field"), static_cast<ibValueForm*>(form));
	ASSERT_NE(field, nullptr);
	EXPECT_FALSE(field->Enter(ibValue(ibString(ibT("Acme"))))) << "a field of nothing is not shown";
	ASSERT_NE(form->AddAttribute(ibT("Partner"), g_valueStringCLSID, ibValue(ibString())), nullptr);
	ASSERT_TRUE(field->SetPropVal(field->FindProp(ibT("Source")), ibValue(ibString(ibT("Partner")))));
	ASSERT_TRUE(form->HasCommandBar());
	const auto entered = [field]() {
		ibValue value;
		field->GetPropVal(field->FindProp(ibT("Value")), value);
		return value.GetString().ToStdString();
	};

	EXPECT_TRUE(field->Enter(ibValue(ibString(ibT("Acme")))));
	EXPECT_EQ(entered(), "Acme");
	EXPECT_TRUE(ibPropertyGate::SetValue(field, field->GetProperty(ibString(ibT("Enabled"))), ibVariant(false)));
	EXPECT_FALSE(field->Enter(ibValue(ibString(ibT("Apex"))))) << "disabled";
	EXPECT_EQ(entered(), "Acme");
	EXPECT_FALSE(form->Enter(ibValue(5))) << "a form holds no value";
	EXPECT_FALSE(field->Press(ibString())) << "a field is no button";

	EXPECT_THROW(form->Press(ibT("NoSuchCommand")), ibCoreException) << "and it says what there is";
	EXPECT_TRUE(form->Press(ibT("close")));
	m_frame->DrainPendingCloses();
	EXPECT_EQ(m_frame->TabCount(), 0u);
	EXPECT_FALSE(form->Press(ibT("Close"))) << "it is shown no more";
}

// A SHEET GIVEN TO THE ATTRIBUTE OF AN OPEN FORM IS THE ONE SHOWN: the box took the attribute's as the form opened and
// never again, so a window of several papers went on showing the first (2026-12-30). The same sheet is not read again.
TEST_F(TileForm, ASheetGivenToTheAttributeOfAnOpenFormIsTheOneShown) {
	const auto sheet = [] { return ibValue(ibValuePtr<ibValueSpreadsheetDocument>(new ibValueSpreadsheetDocument())); };
	const ibValue first = sheet(), second = sheet(), third = sheet();
	ibFormAttributeValue* const shown = m_form->AddAttribute(ibT("Shown"), g_valueSpreadsheetCLSID, first);
	ASSERT_NE(shown, nullptr);
	ibValueGridBox* const box = dynamic_cast<ibValueGridBox*>(m_form->NewObject(g_controlGridBoxCLSID, static_cast<ibValueForm*>(m_form)));
	ASSERT_NE(box, nullptr);
	ASSERT_TRUE(box->SetPropVal(box->FindProp(ibT("Source")), ibValue(ibString(ibT("Shown")))));

	const auto version = [&] { return Number(State(*box), ibProtocol::ibForm::ibSpreadsheet::Version); };
	const auto held = [&] { ibValue value; EXPECT_TRUE(box->GetControlValue(value)); return value; };
	const int opened = version();
	EXPECT_EQ(held().GetRef(), first.GetRef());
	EXPECT_EQ(version(), opened);

	ASSERT_TRUE(shown->SetValueByPath({}, second));
	EXPECT_NE(version(), opened);
	EXPECT_EQ(held().GetRef(), second.GetRef());

	ASSERT_TRUE(box->SetPropVal(box->FindProp(ibT("Value")), third));
	(void)version();
	EXPECT_EQ(held().GetRef(), third.GetRef()) << "written into the attribute, as a field's is";
}

// A SHEET THE MODULE COMPOSES FOR ITS PAPER WHILE IT IS ON SHOW: the box's State says the document's print parameters
// in every frame, so the sheet a client holds is printed as the module said with nothing fetched again.
TEST_F(TileForm, PrintParametersSetByTheModuleAreSaidInTheNextFrame) {
	ibValueFrame* const box = m_form->NewObject(g_controlGridBoxCLSID, static_cast<ibValueForm*>(m_form));
	ASSERT_NE(box, nullptr);
	ibValue sheet(ibValuePtr<ibValueSpreadsheetDocument>(new ibValueSpreadsheetDocument()));
	ASSERT_TRUE(box->SetPropVal(box->FindProp(ibT("Value")), sheet));

	const ibDataNode before = State(*box);
	const auto ordinary = before.FindField(ibProtocol::ibForm::ibSpreadsheet::PrintParameters);
	ASSERT_TRUE(ordinary.has_value());
	ibPrintParameters read;
	ASSERT_TRUE(ibPrintParametersMemory::ReadNode(*ordinary, read));
	EXPECT_TRUE(read == ibPrintParameters());

	ibValue shown;
	ASSERT_TRUE(box->GetPropVal(box->FindProp(ibT("Value")), shown));
	ASSERT_TRUE(shown.SetPropVal(shown.FindProp(ibT("PrintScale")),
		ibValue::CreateEnumObject<ibValueEnumSpreadsheetPrintScale>(ibPrintScale_FitWidth)));
	ASSERT_TRUE(shown.SetPropVal(shown.FindProp(ibT("PageSize")), ibValue(ibString(ibT("A5")))));
	const ibDataNode after = State(*box);
	const auto said = after.FindField(ibProtocol::ibForm::ibSpreadsheet::PrintParameters);
	ASSERT_TRUE(said.has_value());
	ASSERT_TRUE(ibPrintParametersMemory::ReadNode(*said, read));
	EXPECT_EQ(ibPrintScale_FitWidth, read.m_scale);
	EXPECT_EQ(148, read.m_pageWidth);
	EXPECT_EQ(210, read.m_pageHeight);
	EXPECT_EQ(after.FindField(ibProtocol::ibForm::ibSpreadsheet::Version)->AsInt(),
		before.FindField(ibProtocol::ibForm::ibSpreadsheet::Version)->AsInt()) << "the sheet is not read again";
}

// A FORM'S BAR TO ITS CODE (#804) — "view only", "goods only": the form's code shapes its bar as the mode changes. The
// module reaches an entry by its name through the form's CommandBar, at any depth of submenus, and writes Visible,
// Enabled, Caption as the inspector does; the frame a client is sent next says it. A table's bar is reached the same
// way, through the table. The form is TileForm's.
struct ScriptedBar : TileForm {
	ibValueCommandBarItem* m_viewOnly = nullptr;    // on the bar, bound to the form's command
	ibValueCommandBarSubmenu* m_submenu = nullptr;
	ibValueCommandBarItem* m_analogues = nullptr;   // in that submenu

	void SetUp() override {
		TileForm::SetUp();
		if (IsSkipped() || HasFatalFailure())
			return;
		ibFormCommandValue* const command = m_form->AddFormCommand(ibT("ViewOnly"), ibT("ViewOnlyAction"));
		ASSERT_NE(command, nullptr);
		ibValueCommandBar* const bar = m_form->GetCommandBar();
		ASSERT_NE(bar, nullptr);
		m_viewOnly = bar->AddCommandItem();
		m_viewOnly->SetCommandDesc(ibCommandDescription(command->GetId()), command->GetFullName());
		ASSERT_TRUE(Rename(m_viewOnly, ibT("ViewOnly")));
		m_submenu = bar->AddSubmenu();
		m_analogues = m_submenu->AddCommandItem();
		// …bound as well: an entry bound to nothing is drawn by the studio alone, and the frame here has no host to ask.
		ibFormCommandValue* const analogues = m_form->AddFormCommand(ibT("Analogues"), ibT("AnaloguesAction"));
		ASSERT_NE(analogues, nullptr);
		m_analogues->SetCommandDesc(ibCommandDescription(analogues->GetId()), analogues->GetFullName());
		ASSERT_TRUE(Rename(m_analogues, ibT("Analogues")));
	}

	static bool Rename(ibValueCommandBarItem* item, const ibChar* name) {
		return ibPropertyGate::SetValue(item, item->GetProperty(ibString(ibT("Name"))), ibVariant(ibString(name)));
	}

	// The entry of `item` in the frame the bar is sent in — found by its place among the bar's children.
	static std::optional<ibDataNode> EntryOf(ibValueCommandBar* bar, const ibValueCommandBarItem* item) {
		ibDataNode state;
		bar->Update(state, nullptr);
		for (const ibDataNode& entry : state.Children()) {
			const auto position = entry.FindField(ibProtocol::ibForm::ibCommandBar::Position);
			if (position && position->AsInt() == static_cast<std::int64_t>(item->GetParentPosition()))
				return entry;
		}
		return std::nullopt;
	}
};

// WHAT AN ENTRY RUNS IS BOUND BY THE PATH IT READS, as a field's source is (`BoundCommand`, a button's `Command`): the
// form's command by its name, the form's own action by its path. An empty text unbinds; a name nobody carries raises, says
// what there is and leaves the binding as it was.
TEST_F(ScriptedBar, AnEntryIsBoundToACommandByItsPath) {
	ibProperty* const binding = m_viewOnly->GetProperty(ibString(ibT("BoundCommand")));
	ASSERT_NE(binding, nullptr);
	const auto bind = [binding](const ibChar* path) {
		return ibPropertyGate::SetDataValue(nullptr, binding, ibValue(ibString(path)));
	};
	const auto read = [binding] {
		ibValue path;
		EXPECT_TRUE(binding->GetDataValue(path));
		return path.GetString();
	};
	const ibString viewOnly = read();
	EXPECT_FALSE(viewOnly.IsEmpty());

	ASSERT_TRUE(bind(ibT("analogues"))) << "the case aside, as the language compares names";
	EXPECT_TRUE(m_viewOnly->GetCommandDesc() == m_analogues->GetCommandDesc());

	try {
		bind(ibT("Nowhere"));
		ADD_FAILURE() << "a command nobody has was bound";
	}
	catch (const ibBackendException& refused) {
		EXPECT_TRUE(refused.GetErrorDescription().Contains(ibT("Nowhere"))) << refused.GetErrorDescription().ToStdString();
		EXPECT_TRUE(refused.GetErrorDescription().Contains(ibT("ViewOnly"))) << "…and what there is, is said";
	}
	EXPECT_TRUE(m_viewOnly->GetCommandDesc() == m_analogues->GetCommandDesc()) << "the binding stands as it was";

	ASSERT_TRUE(bind(ibT("")));
	EXPECT_TRUE(read().IsEmpty());
	ASSERT_TRUE(ibPropertyGate::SetDataValue(nullptr, binding, ibValue(viewOnly))) << "what was read binds again";
	EXPECT_EQ(read().ToStdString(), viewOnly.ToStdString());
}

TEST_F(ScriptedBar, TheModuleReachesEveryEntryByName) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	cc.AddContextVariable(wxT("ThisForm"), ibValue(static_cast<ibValue*>(static_cast<ibValueForm*>(m_form))));
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure ViewOnlyAction()\n")
		wxT("  ThisForm.CommandBar.ViewOnly.Enabled = Not ThisForm.CommandBar.ViewOnly.Enabled;\n")
		wxT("EndProcedure\n")
		wxT("Procedure Shape()\n")
		wxT("  ThisForm.CommandBar.Analogues.Visible = False;\n")
		wxT("  ThisForm.CommandBar.ViewOnly.Caption = \"Read only\";\n")
		wxT("  ThisForm.CommandBar.Submenu1.Enabled = False;\n")
		wxT("EndProcedure\n")
		wxT("Function Missing()\n")
		wxT("  Return ThisForm.CommandBar.Nowhere;\n")
		wxT("EndFunction\n")
		wxT("Procedure Clash()\n")
		wxT("  ThisForm.CommandBar.Analogues.Name = \"ViewOnly\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure ClashInCase()\n")
		wxT("  ThisForm.CommandBar.Analogues.Name = \"VIEWONLY\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure Unnamed()\n")
		wxT("  ThisForm.CommandBar.Analogues.Name = \"\";\n")
		wxT("EndProcedure\n")
		wxT("Procedure Renamed()\n")
		wxT("  ThisForm.CommandBar.Analogues.Name = \"Similar\";\n")
		wxT("  ThisForm.CommandBar.Similar.Visible = True;\n")
		wxT("EndProcedure\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	ibValueCommandBar* const bar = m_form->GetCommandBar();
	std::optional<ibDataNode> entry = EntryOf(bar, m_viewOnly);
	ASSERT_TRUE(entry.has_value());
	const auto enabledBefore = entry->FindField(ibProtocol::ibForm::ibCommandBar::Enabled);
	ASSERT_TRUE(enabledBefore.has_value());
	EXPECT_TRUE(enabledBefore->AsBool());

	ASSERT_TRUE(pu.CallAsProc(wxT("ViewOnlyAction")));
	EXPECT_FALSE(m_viewOnly->IsEnabled());
	entry = EntryOf(bar, m_viewOnly);
	ASSERT_TRUE(entry.has_value());
	const auto enabled = entry->FindField(ibProtocol::ibForm::ibCommandBar::Enabled);
	ASSERT_TRUE(enabled.has_value()) << "the next frame says it";
	EXPECT_FALSE(enabled->AsBool());

	ASSERT_TRUE(pu.CallAsProc(wxT("ViewOnlyAction")));
	EXPECT_TRUE(m_viewOnly->IsEnabled());

	ASSERT_TRUE(pu.CallAsProc(wxT("Shape")));
	EXPECT_FALSE(m_analogues->IsVisible());
	EXPECT_EQ(m_viewOnly->GetCaption(), ibString(ibT("Read only")));
	EXPECT_FALSE(m_submenu->IsEnabled());

	// An entry that is not there is said, as any member that is not; a name taken on the bar is refused.
	ibValue missing;
	EXPECT_ANY_THROW(pu.CallAsFunc(wxT("Missing"), missing));
	EXPECT_ANY_THROW(pu.CallAsProc(wxT("Clash")));
	// …in any case, as the member is found by it; and a name is not taken away.
	EXPECT_ANY_THROW(pu.CallAsProc(wxT("ClashInCase")));
	EXPECT_ANY_THROW(pu.CallAsProc(wxT("Unnamed")));
	EXPECT_EQ(m_analogues->GetName(), ibString(ibT("Analogues")));

	// A name it takes is its member's name from then on.
	ASSERT_TRUE(pu.CallAsProc(wxT("Renamed")));
	EXPECT_EQ(m_analogues->GetName(), ibString(ibT("Similar")));
	EXPECT_TRUE(m_analogues->IsVisible());
}

// …and in the form's module, where the form's members are names of their own (as ReadOnly is), bare.
TEST_F(ScriptedBar, InTheModuleTheBarIsABareName) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("module"), wxT("memory"), false);
	cc.AddContextVariable(wxT("ThisForm"), ibValue(static_cast<ibValue*>(static_cast<ibValueForm*>(m_form))), true);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure ViewOnlyAction()\n")
		wxT("  CommandBar.ViewOnly.Enabled = Not CommandBar.ViewOnly.Enabled;\n")
		wxT("EndProcedure\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();
	ASSERT_TRUE(pu.CallAsProc(wxT("ViewOnlyAction")));
	EXPECT_FALSE(m_viewOnly->IsEnabled());
}

// …AND A TOGGLE SHOWN PRESSED: the form's command turns a mode on and off, and its code draws the bar's entry pressed
// (Checked); the frame a client is sent next says Checked, as it says Enabled.
TEST_F(ScriptedBar, TheModuleDrawsItsCommandPressed) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	cc.AddContextVariable(wxT("ThisForm"), ibValue(static_cast<ibValue*>(static_cast<ibValueForm*>(m_form))));
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure ViewOnlyAction()\n")
		wxT("  ThisForm.CommandBar.ViewOnly.Checked = Not ThisForm.CommandBar.ViewOnly.Checked;\n")
		wxT("EndProcedure\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	ibValueCommandBar* const bar = m_form->GetCommandBar();
	std::optional<ibDataNode> entry = EntryOf(bar, m_viewOnly);
	ASSERT_TRUE(entry.has_value());
	const auto checkedBefore = entry->FindField(ibProtocol::ibForm::ibCommandBar::Checked);
	ASSERT_TRUE(checkedBefore.has_value());
	EXPECT_FALSE(checkedBefore->AsBool()) << "born not pressed";

	ASSERT_TRUE(pu.CallAsProc(wxT("ViewOnlyAction")));
	EXPECT_TRUE(m_viewOnly->IsChecked());
	entry = EntryOf(bar, m_viewOnly);
	ASSERT_TRUE(entry.has_value());
	const auto checked = entry->FindField(ibProtocol::ibForm::ibCommandBar::Checked);
	ASSERT_TRUE(checked.has_value()) << "the next frame says it pressed";
	EXPECT_TRUE(checked->AsBool());

	ASSERT_TRUE(pu.CallAsProc(wxT("ViewOnlyAction")));
	EXPECT_FALSE(m_viewOnly->IsChecked());
	entry = EntryOf(bar, m_viewOnly);
	ASSERT_TRUE(entry.has_value());
	const auto checkedAfter = entry->FindField(ibProtocol::ibForm::ibCommandBar::Checked);
	ASSERT_TRUE(checkedAfter.has_value());
	EXPECT_FALSE(checkedAfter->AsBool());
}

// …AND A BUTTON OF THE LAYOUT, THE SAME WAY (#810, #784): its state pressed set by code and said in the next frame, the main one
// said beside it; both saved with the form.
TEST_F(ScriptedBar, AButtonIsDrawnPressedAndIsTheFormsMainOne) {
	ibValueFrame* const button = m_form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(button, nullptr);
	const auto said = [button](const char* key) {
		ibDataNode state;
		button->OnUpdate(state, nullptr);
		const auto field = state.FindField(key);
		return field && field->AsBool();
	};
	EXPECT_FALSE(said(ibProtocol::ibForm::ibButton::Checked));
	EXPECT_FALSE(said(ibProtocol::ibForm::ibButton::Default));

	ASSERT_TRUE(button->SetPropVal(button->FindProp(ibT("Checked")), ibValue(true)));
	ASSERT_TRUE(button->SetPropVal(button->FindProp(ibT("Default")), ibValue(true)));
	EXPECT_TRUE(said(ibProtocol::ibForm::ibButton::Checked));
	EXPECT_TRUE(said(ibProtocol::ibForm::ibButton::Default));

	ibDataNode saved;
	ASSERT_TRUE(button->WriteData(saved));
	ibValueFrame* const read = m_form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(read, nullptr);
	ASSERT_TRUE(read->ReadData(saved));
	ibValue checked;
	ASSERT_TRUE(read->GetPropVal(read->FindProp(ibT("Checked")), checked));
	EXPECT_TRUE(checked.GetBoolean());
}

TEST_F(ScriptedBar, ATablesBarIsReachedThroughTheTable) {
	ibValueFrame* const table = m_form->CreateControl(ibT("Table"), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(table, nullptr);
	ASSERT_NE(table->GetCommandBar(), nullptr);
	ibValue bar;
	ASSERT_TRUE(table->GetPropVal(table->FindProp(ibT("CommandBar")), bar));
	EXPECT_EQ(bar.GetRef(), static_cast<ibValue*>(table->GetCommandBar()));

	// A control with no bar has no such member.
	ibValueFrame* const button = m_form->NewObject(ibString(ibT("Button")), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(button, nullptr);
	EXPECT_EQ(button->FindProp(ibT("CommandBar")), wxNOT_FOUND);
}

// A CONTROL KNOWS WHERE IT STANDS (#922): code handed a control (an event's Control, passed on to a shared module) walks
// up through Parent to its form - a field in a layout on a page gives the layout, the page, the pages, then the form; a
// table's column gives its table. What stands on a command bar knows it too: a command its submenu, the submenu its bar,
// the bar its table or its form. The form has no Parent - who opened it is its FormOwner - and Parent is read only.
TEST_F(TileForm, AControlWalksUpToItsFormThroughParent) {
	ibValueForm* const form = m_form;
	ibValueFrame* const pages = form->CreateControl(ibT("Pages"), form);
	ASSERT_NE(pages, nullptr);
	ibValueFrame* const page = form->CreateControl(ibT("Page"), pages);
	ASSERT_NE(page, nullptr);
	ibValueFrame* const layout = form->CreateControl(ibT("Layout"), page);
	ASSERT_NE(layout, nullptr);
	ibValueFrame* const field = form->CreateControl(ibT("Field"), layout);
	ASSERT_NE(field, nullptr);
	ibValueFrame* const table = form->CreateControl(ibT("Table"), form);
	ASSERT_NE(table, nullptr);
	ibValueFrame* const column = form->CreateControl(ibT("TableColumn"), table);
	ASSERT_NE(column, nullptr);

	const auto parentOf = [](ibValue* value) {
		ibValue parent;
		EXPECT_TRUE(value->GetPropVal(value->FindProp(ibT("Parent")), parent));
		return parent;
	};
	EXPECT_EQ(parentOf(field).GetRef(), static_cast<ibValue*>(layout));
	EXPECT_EQ(parentOf(layout).GetRef(), static_cast<ibValue*>(page));
	EXPECT_EQ(parentOf(page).GetRef(), static_cast<ibValue*>(pages));
	EXPECT_EQ(parentOf(pages).GetRef(), static_cast<ibValue*>(form));
	EXPECT_EQ(parentOf(column).GetRef(), static_cast<ibValue*>(table));
	EXPECT_EQ(parentOf(table).GetRef(), static_cast<ibValue*>(form));

	EXPECT_EQ(form->FindProp(ibT("Parent")), ibNOT_FOUND) << "the form stands in nothing";
	EXPECT_NE(form->FindProp(ibT("FormOwner")), ibNOT_FOUND);

	ibValueCommandBar* const bar = table->GetCommandBar();
	ASSERT_NE(bar, nullptr);
	ibValueCommandBarSubmenu* const submenu = bar->AddSubmenu();
	ibValueCommandBarItem* const item = submenu->AddCommandItem();
	EXPECT_EQ(parentOf(item).GetRef(), static_cast<ibValue*>(submenu));
	EXPECT_EQ(parentOf(submenu).GetRef(), static_cast<ibValue*>(bar));
	EXPECT_EQ(parentOf(bar).GetRef(), static_cast<ibValue*>(table));
	ASSERT_NE(form->GetCommandBar(), nullptr);
	EXPECT_EQ(parentOf(form->GetCommandBar()).GetRef(), static_cast<ibValue*>(form));
	// An entry its author called Parent is still what the bar gives by its name.
	ibValueCommandBarItem* const named = bar->AddCommandItem();
	named->SetName(ibT("Parent"));
	bar->InvalidateNames();
	EXPECT_EQ(parentOf(bar).GetRef(), static_cast<ibValue*>(named));

	// The road a shared module takes: up from the control it was handed until it meets the form, known by its type.
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	cc.AddContextVariable(wxT("Handed"), ibValue(static_cast<ibValue*>(field)));
	cc.AddContextVariable(wxT("Column"), ibValue(static_cast<ibValue*>(column)));
	ASSERT_TRUE(TryCompile(cc,
		wxT("Function Above(Control)\n")
		wxT("  Return Control.Parent;\n")
		wxT("EndFunction\n")
		wxT("Function ColumnsTable()\n")
		wxT("  Return Column.Parent;\n")
		wxT("EndFunction\n")
		wxT("Procedure Move()\n")
		wxT("  Handed.Parent = Column;\n")
		wxT("EndProcedure\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	// What Type("ClientForm") gives; asked of the form's application, for here none is the active one.
	const ibClassId formType = m_application->GetIdObjectFromString(ibT("ClientForm"));
	ibValue above(static_cast<ibValue*>(field));
	for (int step = 0; above.GetClassType() != formType; step++) {
		ASSERT_LT(step, 4) << "the layout, the page, the pages, the form";
		ibValue next;
		ASSERT_TRUE(pu.CallAsFunc(wxT("Above"), next, above));
		above = next;
	}
	EXPECT_EQ(above.GetRef(), static_cast<ibValue*>(form));
	ibValue found;
	ASSERT_TRUE(pu.CallAsFunc(wxT("ColumnsTable"), found));
	EXPECT_EQ(found.GetRef(), static_cast<ibValue*>(table));

	// Read only: a control is moved in the designer, or made where it belongs.
	EXPECT_ANY_THROW(pu.CallAsProc(wxT("Move")));
	EXPECT_EQ(parentOf(field).GetRef(), static_cast<ibValue*>(layout));
}

// A COMMAND THE AUTHOR PUT ON THE BAR IS HIS TO PLACE (#918): the bar does not fill it in beside his, in a submenu as on the
// bar itself, and hidden there it is on the bar no more - so a form leaves a standard command out, and its code brings it back.
TEST_F(ScriptedBar, ACommandTheAuthorPutIsNotFilledInBesideHis) {
	ibCommandDescription close;
	for (const ibCommandSourceEntry& one : GatherFormCommands(m_form))
		if (one.fullName == ibString(ibT("Form.Close")))
			close = one.desc;
	ASSERT_TRUE(close.IsOk());

	ibValueCommandBar* const bar = m_form->GetCommandBar();
	ASSERT_TRUE(bar->IsAutoFill());
	// How often the bar offers it: filled in, its id the action's own; the author's, by what it is bound to.
	const std::function<int(const std::vector<ibCommandEntry>&)> offered = [&](const std::vector<ibCommandEntry>& entries) {
		int count = 0;
		for (const ibCommandEntry& entry : entries)
			count += (entry.item == nullptr ? entry.id == close.GetLeaf() : entry.command == close) + offered(entry.members);
		return count;
	};
	EXPECT_EQ(offered(bar->BuildCommands()), 1) << "the form's own, filled in";

	ibValueCommandBarItem* const placed = m_submenu->AddCommandItem();
	placed->SetCommandDesc(close);
	EXPECT_EQ(offered(bar->BuildCommands()), 1) << "the author's, and no second one";

	ASSERT_TRUE(ibPropertyGate::SetValue(placed, placed->GetProperty(ibString(ibT("Visible"))), ibVariant(false)));
	const std::vector<ibCommandEntry>& left = bar->BuildCommands();
	EXPECT_EQ(offered(left), 0) << "hidden, it is left out";
	EXPECT_FALSE(left.empty()) << "the others are filled in as before";
	for (size_t i = 0; i < left.size(); ++i)
		EXPECT_FALSE(left[i].id == ibNOT_FOUND && (i == 0 || left[i - 1].id == ibNOT_FOUND)) << "a rule with nothing before it, at " << i;
}

// WHAT IT FILLS ITSELF WITH ON THE RIGHT, the author's command stands first on the bar, a rule between - and on the left, where
// it stood before the bar could say so, last. The same commands either way.
TEST_F(ScriptedBar, TheBarFillsItselfOnTheRightOfTheAuthorsCommands) {
	ibValueCommandBar* const bar = m_form->GetCommandBar();
	const auto authors = [](const ibCommandEntry& entry) { return entry.item != nullptr; };
	const std::vector<ibCommandEntry> left = bar->BuildCommands();
	const size_t own = std::count_if(left.begin(), left.end(), authors);
	ASSERT_GT(own, 0u);
	ASSERT_FALSE(authors(left.front()));
	EXPECT_TRUE(authors(left.back()));

	ibProperty* const location = bar->GetProperty(ibString(ibT("AutoFillLocation")));
	ASSERT_TRUE(ibPropertyGate::SetValue(bar, location, ibDataValue::Int(ibAutoFillLocation_Right)));
	const std::vector<ibCommandEntry> right = bar->BuildCommands();
	ASSERT_EQ(right.size(), left.size() + 1) << "and the rule between them";
	EXPECT_TRUE(std::all_of(right.begin(), right.begin() + own, authors));
	EXPECT_EQ(right[own].id, ibNOT_FOUND);
	EXPECT_FALSE(authors(right[own + 1]));

	// …kept with the form, and a bar written before there was such a word fills itself on the left.
	ibDataNode saved;
	ASSERT_TRUE(bar->WriteData(saved));
	ASSERT_TRUE(bar->ReadData(saved));
	EXPECT_EQ(bar->GetAutoFillLocation(), ibAutoFillLocation_Right);
}

// A FORM COMMAND SAYS WHETHER IT CHANGES DATA (#919): one that does is greyed where the form is only viewed. Off until it is
// said (Max, 2026-12-29: what changes nothing is not to be closed), in one saved before the property was too.
TEST_F(ScriptedBar, AFormCommandThatChangesNothingStaysLiveInAFormOnlyViewed) {
	ibFormCommandValue* command = nullptr;
	for (const ibValuePtr<ibFormCommandValue>& one : m_form->GetFormCommands())
		if (one->GetName() == ibString(ibT("ViewOnly")))
			command = one;
	ASSERT_NE(command, nullptr);
	const auto enabled = [this]() {
		const std::optional<ibDataNode> entry = EntryOf(m_form->GetCommandBar(), m_viewOnly);
		const auto said = entry ? entry->FindField(ibProtocol::ibForm::ibCommandBar::Enabled) : std::nullopt;
		return said && said->AsBool();
	};

	ibDataNode saved;
	ASSERT_TRUE(command->WriteProperty(saved));
	saved.RemoveField(ibT("ModifiesData"));
	ASSERT_TRUE(command->ReadProperty(saved));
	EXPECT_FALSE(command->GetModifiesData());

	EXPECT_TRUE(enabled());
	m_form->SetViewOnly(true);
	EXPECT_TRUE(enabled());
	ASSERT_TRUE(ibPropertyGate::SetValue(command, command->GetProperty(ibString(ibT("ModifiesData"))), ibVariant(true)));
	EXPECT_FALSE(enabled());

	// …and an application's command, as it is made: its author says it, nobody for them.
	ibMetaDataApplicationFile application;
	const ibValueMetaObjectCommand* const made = dynamic_cast<ibValueMetaObjectCommand*>(
		application.CreateMetaObject(g_metaSharedCommandCLSID, application.GetRootMetaObject(), false));
	ASSERT_NE(made, nullptr);
	EXPECT_FALSE(made->GetModifiesData());
}

// A VALUE LIST SAYS WHAT ITS VALUES ARE MEANT TO BE (#852): the type of its Value column, a String until it is said,
// picked among the primitives and the references; what is added is taken whatever it is, and a copy keeps the type.
TEST_F(TileForm, AValueListHasATypeOfItsValues) {
	ibValuePtr<ibValueValueList> list(new ibValueValueList());
	const long valueType = list->FindProp(ibT("ValueType"));
	ASSERT_NE(valueType, wxNOT_FOUND);
	EXPECT_TRUE(list->GetValueType().ContainType(g_valueStringCLSID));
	EXPECT_EQ(list->GetValueType().GetLength(), 10);
	EXPECT_EQ(list->GetFilterDataType(), ibSelectorDataType::ibSelectorDataType_reference);

	ASSERT_TRUE(list->SetPropVal(valueType, ibValue::CreateObjectValue<ibValueTypeDescription>(ibTypeDescription(g_valueNumberCLSID))));
	EXPECT_TRUE(list->GetColumnCollection()->GetColumnType(ibValueValueList::eValue).ContainType(g_valueNumberCLSID));
	list->Add(ibValue(ibString(ibT("text"))), ibString(), false, ibValue());
	EXPECT_EQ(list->Get(0).IsEmpty(), false);

	const ibValue copied = list->Copy();
	ibValueValueList* copy = nullptr;
	ASSERT_TRUE(copied.ConvertToValue(copy));
	EXPECT_TRUE(copy->GetValueType().ContainType(g_valueNumberCLSID));
	EXPECT_THROW(list->SetPropVal(valueType, ibValue(1.0)), ibCoreException);
}

// A VALUE LIST AS A MENU (#917): its items by what they show, a checked one ticked; the item picked comes back, and nothing
// from a menu dismissed or with nobody to ask.
TEST_F(TileForm, AValueListIsChosenFromAsAMenu) {
	struct MenuFrame : KeyFrame {
		using KeyFrame::KeyFrame;
		bool DoRequest(const ibDataNode& request, ibDataNode& response) override {
			m_shown.clear();
			for (const ibDataNode& item : request.Children()) {
				m_shown += item.GetValue<ibString>(ibProtocol::ibRequest::ibMenu::Caption);
				m_shown += item.FindField(ibProtocol::ibRequest::ibMenu::Checked) ? ibT("*;") : ibT(";");
			}
			if (m_answer >= 0)
				response.SetValue(ibProtocol::ibRequest::ibMenu::Id, m_answer);
			return m_answer >= 0;
		}
		ibString m_shown;
		std::int32_t m_answer = -1;
	};

	ibValuePtr<ibValueValueList> list(new ibValueValueList());
	list->Add(ibValue(ibString(ibT("Card"))), ibT("Open the card"), false, ibValue());
	list->Add(ibValue(7.0), ibString(), true, ibValue());
	EXPECT_TRUE(list->ChooseFromMenu().IsEmpty()) << "nobody to ask";

	const auto session = std::make_shared<FramedSession>(wxT("menu"), ibSessionKind::Workspace);
	MenuFrame frame(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
	session->Attach(&frame);
	const ibSessionScope scope(session.get());
	EXPECT_TRUE(list->ChooseFromMenu().IsEmpty()) << "dismissed";
	EXPECT_EQ(frame.m_shown, ibString(ibT("Open the card;7*;")));

	frame.m_answer = 1;
	ibValue chosen = list->ChooseFromMenu();
	ASSERT_FALSE(chosen.IsEmpty());
	ibValue value;
	ASSERT_TRUE(chosen.GetPropVal(chosen.FindProp(ibT("Value")), value));
	EXPECT_EQ(value.GetNumber().ToInt(), 7);
}

// A SHEET MADE READ-ONLY BY THE MODULE WHILE IT IS ON SHOW — a print form's "view only": the box's State says
// ReadOnly in every frame, from the document as it is then, so a client turns its editor off or on with the sheet it
// holds; the sheet's Version stays — nothing is fetched again.
TEST_F(TileForm, ASheetMadeReadOnlyByTheModuleIsSaidInTheNextFrame) {
	ibValueFrame* const box = m_form->NewObject(g_controlGridBoxCLSID, static_cast<ibValueForm*>(m_form));
	ASSERT_NE(box, nullptr);
	ASSERT_TRUE(box->SetPropVal(box->FindProp(ibT("Value")),
		ibValue(ibValuePtr<ibValueSpreadsheetDocument>(new ibValueSpreadsheetDocument()))));

	const ibDataNode before = State(*box);
	const auto version = before.FindField(ibProtocol::ibForm::ibSpreadsheet::Version);
	ASSERT_TRUE(version.has_value());
	const auto editable = before.FindField(ibProtocol::ibForm::ibSpreadsheet::ReadOnly);
	ASSERT_TRUE(editable.has_value());
	EXPECT_FALSE(editable->AsBool()) << "a new sheet takes edits";

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	cc.AddContextVariable(wxT("Box"), box);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure Toggle()\n")
		wxT("  Box.Value.ReadOnly = Not Box.Value.ReadOnly;\n")
		wxT("EndProcedure\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	ASSERT_TRUE(pu.CallAsProc(wxT("Toggle")));
	const ibDataNode readOnly = State(*box);
	const auto now = readOnly.FindField(ibProtocol::ibForm::ibSpreadsheet::ReadOnly);
	ASSERT_TRUE(now.has_value());
	EXPECT_TRUE(now->AsBool());
	EXPECT_EQ(readOnly.FindField(ibProtocol::ibForm::ibSpreadsheet::Version)->AsInt(), version->AsInt())
		<< "the sheet is not read again";

	ASSERT_TRUE(pu.CallAsProc(wxT("Toggle")));
	EXPECT_FALSE(State(*box).FindField(ibProtocol::ibForm::ibSpreadsheet::ReadOnly)->AsBool());
}

// A TABLE HEARS A VALUE HANDED BACK TO IT (#759): a form opened with the table as its owner hands back what was picked in
// it, one value at a time, and the table's ChoiceProcessing gets the table and the value - the handler is the whole of
// it, the table adds no row of its own. A handler written with a third parameter runs too. The event is kept with the form.
TEST_F(TileForm, ATableHearsAValueHandedBackToIt) {
	ibValueForm* const form = m_form;
	ibValueFrame* const table = form->CreateControl(ibT("Table"), form);
	ASSERT_NE(table, nullptr);
	ASSERT_NE(table->GetEvent(ibString(ibT("ChoiceProcessing"))), nullptr);

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	cc.AddContextVariable(wxT("Goods"), ibValue(static_cast<ibValue*>(table)));
	ASSERT_TRUE(TryCompile(cc,
		wxT("var Seen public;\n")
		wxT("Procedure Listen()\n")
		wxT("  Seen = New Array;\n")
		wxT("  Goods.Events.ChoiceProcessing = Function(Control, ValueSelected) Seen.Add(Control); Seen.Add(ValueSelected); EndFunction;\n")
		wxT("EndProcedure\n")
		wxT("Procedure ListenWithThree()\n")
		wxT("  Seen = New Array;\n")
		wxT("  Goods.Events.ChoiceProcessing = Function(Control, ValueSelected, StandardProcessing) StandardProcessing = False; Seen.Add(ValueSelected); EndFunction;\n")
		wxT("EndProcedure\n")
		wxT("Function SeenCount()\n")
		wxT("  Return Seen.Count();\n")
		wxT("EndFunction\n")
		wxT("Function SeenFirst()\n")
		wxT("  Return Seen[0];\n")
		wxT("EndFunction\n")
		wxT("Function SeenLast()\n")
		wxT("  Return Seen[Seen.Count() - 1];\n")
		wxT("EndFunction\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();
	ASSERT_TRUE(pu.CallAsProc(wxT("Listen")));

	// The picker: a form whose owner is the table, left open after a choice as a picker of several is.
	ibValuePtr<ibValueForm> picker(new ibValueForm(ibFormRequest(), nullptr, table));
	ASSERT_TRUE(picker->SetPropVal(picker->FindProp(ibT("CloseOnChoice")), ibValue(false)));
	ibValue first(ibString(ibT("Bolt")));
	picker->NotifyChoice(first);
	ibValue second(ibString(ibT("Nut")));
	picker->NotifyChoice(second);

	ibValue answer;
	ASSERT_TRUE(pu.CallAsFunc(wxT("SeenCount"), answer));
	EXPECT_EQ(answer.GetInteger(), 4) << "each value, with the table, once";
	ASSERT_TRUE(pu.CallAsFunc(wxT("SeenFirst"), answer));
	EXPECT_EQ(answer.GetRef(), static_cast<ibValue*>(table)) << "Control is the table";
	ASSERT_TRUE(pu.CallAsFunc(wxT("SeenLast"), answer));
	EXPECT_EQ(answer.GetString(), ibString(ibT("Nut")));

	// A handler written as a column's is, with StandardProcessing, runs as well.
	ASSERT_TRUE(pu.CallAsProc(wxT("ListenWithThree")));
	ibValue third(ibString(ibT("Washer")));
	picker->NotifyChoice(third);
	ASSERT_TRUE(pu.CallAsFunc(wxT("SeenLast"), answer));
	EXPECT_EQ(answer.GetString(), ibString(ibT("Washer")));

	// Kept with the form, as the table's other events are.
	ibEvent* const event = table->GetEvent(ibString(ibT("ChoiceProcessing")));
	event->SetValue(ibVariant(ibString(ibT("GoodsChoiceProcessing"))));
	ibDataNode written;
	ASSERT_TRUE(table->WriteData(written));
	ibValuePtr<ibValueForm> other(new ibValueForm());   // a form of its own: the node carries the table's id and name
	ibValueFrame* const read = other->CreateControl(ibT("Table"), static_cast<ibValueForm*>(other));
	ASSERT_NE(read, nullptr);
	ASSERT_TRUE(read->ReadData(written));
	EXPECT_EQ(read->GetEvent(ibString(ibT("ChoiceProcessing")))->GetValue().GetString(), ibString(ibT("GoodsChoiceProcessing")));
}

// THE TEXT TYPED IS THE FORM'S TO ANSWER FIRST (#757): a list to take the value from, a refusal, or nothing said - and the text is
// read as ever.
TEST_F(TileForm, TheFormAnswersATypedText) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibValueFrame* const field = m_form->CreateControl(ibT("Field"), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(field, nullptr);
	ibCompileCode cc(ibT("caller"), ibT("memory"), false);
	cc.AddContextVariable(ibT("Box"), field);
	ASSERT_TRUE(TryCompile(cc,
		ibT("Box.Events.TextEditEnd = Procedure(Control, Text, ChoiceData, StandardProcessing)\n")
		ibT("  If Text = \"a\" Then ChoiceData = New ValueList; ChoiceData.Add(\"Acme\", \"The one\"); EndIf;\n")
		ibT("  If Text = \"bad\" Then ChoiceData = 12; EndIf;\n")
		ibT("  StandardProcessing = (Text <> \"no\");\n")
		ibT("EndProcedure;\n")));
	const auto unit = std::make_shared<ibProcUnit>();
	ibString err;
	ASSERT_TRUE(RunBound(cc, *unit, err)) << err.ToStdString();

	const auto type = [field](const ibChar* text) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibEvent::Text, ibString(text));
		field->OnClientEvent(ibProtocol::ibEvent::ibKind::Change, args);
		ibValue value;
		field->GetPropVal(field->FindProp(ibT("Value")), value);
		return value.GetString().ToStdString();
	};
	EXPECT_EQ(type(ibT("a")), "Acme") << "the list's one value";
	EXPECT_EQ(type(ibT("no")), "Acme") << "refused";
	EXPECT_EQ(type(ibT("plain")), "plain");
	EXPECT_THROW(type(ibT("bad")), ibCoreException) << "ChoiceData takes a value list";
}

// A CHOICE FORM WHOSE TABLE TAKES SEVERAL ROWS ANSWERS WITH AN ARRAY, and a field holds one value: the array's one is taken as a value
// chosen is. Written as it came, the array was brought to the field's type - and the field was emptied without a word.
TEST_F(TileForm, AFieldTakesTheOneValueOfAnArrayChosen) {
	ibValueFrame* const field = m_form->CreateControl(ibT("Field"), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(field, nullptr);
	ibValue chosen(ibValuePtr<ibValueArray>(new ibValueArray(std::vector<ibValue>{ ibValue(ibString(ibT("Acme"))) })));
	field->ChoiceProcessing(chosen);
	ibValue value;
	ASSERT_TRUE(field->GetPropVal(field->FindProp(ibT("Value")), value));
	EXPECT_EQ(value.GetString().ToStdString(), "Acme");
}

// …AND WHILE IT IS TYPED THE FORM SAYS WHAT IT MAY BE (#758): the values offered for that very text are in the State, one picked is
// handed back by its place, and one picked for a text typed over since is not taken.
TEST_F(TileForm, TheFormOffersWhatATypedTextMayBe) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibValueFrame* const field = m_form->CreateControl(ibT("Field"), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(field, nullptr);
	EXPECT_FALSE(field->IsSubscribed(ibProtocol::ibEvent::ibKind::AutoComplete)) << "no handler - nobody is told";
	ibCompileCode cc(ibT("caller"), ibT("memory"), false);
	cc.AddContextVariable(ibT("Box"), field);
	ASSERT_TRUE(TryCompile(cc,
		ibT("Box.Events.AutoComplete = Procedure(Control, Text, ChoiceData, Wait, StandardProcessing)\n")
		ibT("  If Text = \"a\" Then ChoiceData = New ValueList; ChoiceData.Add(\"Acme\", \"The one\"); ChoiceData.Add(\"Apex\"); EndIf;\n")
		ibT("  Wait = 0.5;\n")
		ibT("EndProcedure;\n")));
	const auto unit = std::make_shared<ibProcUnit>();
	ibString err;
	ASSERT_TRUE(RunBound(cc, *unit, err)) << err.ToStdString();
	EXPECT_TRUE(field->IsSubscribed(ibProtocol::ibEvent::ibKind::AutoComplete));

	const auto say = [field](ibProtocol::ibEvent::ibKind event, const ibChar* text, int place = -1) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibEvent::Text, ibString(text));
		if (place >= 0)
			args.SetValue(ibProtocol::ibEvent::Member, place);
		field->OnClientEvent(event, args);
		ibValue value;
		field->GetPropVal(field->FindProp(ibT("Value")), value);
		return value.GetString().ToStdString();
	};
	const auto offered = [field]() {
		ibDataNode state;
		field->OnUpdate(state, nullptr);
		return state.FindChild(ibProtocol::ibForm::ibState::AutoComplete);
	};
	EXPECT_EQ(say(ibProtocol::ibEvent::ibKind::AutoComplete, ibT("a")), "") << "nothing is committed";
	const auto complete = offered();
	ASSERT_TRUE(complete.has_value());
	EXPECT_EQ(complete->GetValue<ibString>(ibProtocol::ibForm::ibState::Text), ibString(ibT("a")));
	EXPECT_EQ(complete->GetValue<std::int32_t>(ibProtocol::ibForm::ibState::Wait), 500);
	ASSERT_EQ(complete->Children().size(), 2u);
	EXPECT_EQ(complete->Children()[0].GetValue<ibString>(ibProtocol::ibForm::ibState::Caption), ibString(ibT("The one")));

	EXPECT_EQ(say(ibProtocol::ibEvent::ibKind::Change, ibT("a"), 1), "Apex");
	EXPECT_FALSE(offered().has_value()) << "committed, nothing is offered";

	say(ibProtocol::ibEvent::ibKind::AutoComplete, ibT("a"));
	EXPECT_EQ(say(ibProtocol::ibEvent::ibKind::Change, ibT("ab"), 0), "ab") << "picked for another text: the text is what was typed";
	say(ibProtocol::ibEvent::ibKind::AutoComplete, ibT("zz"));
	ASSERT_TRUE(offered().has_value());
	EXPECT_EQ(offered()->Children().size(), 0u) << "a string is what is typed: the platform offers none of its own";
}

// A PAGE PICKED IS THE PERSON'S OWN AND NO NEWS TO THEM; one the server shows instead is told by another Version, the same
// page as before the pick too. And it is asked for at once only where something runs on it (2026-12-26).
TEST_F(TileForm, APageTheServerShowsGoesOverTheOnePicked) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibValueFrame* const pages = m_form->CreateControl(ibT("Pages"), static_cast<ibValueForm*>(m_form));
	ASSERT_NE(pages, nullptr);
	ibValueFrame* const first = m_form->CreateControl(ibT("Page"), pages);
	ibValueFrame* const second = m_form->CreateControl(ibT("Page"), pages);
	ASSERT_NE(first, nullptr);
	ASSERT_NE(second, nullptr);
	const ibFormId firstId = first->EnsureControlId(), secondId = second->EnsureControlId();

	struct Said {
		ibFormId     page;
		std::int32_t version = 0;
	};
	const auto said = [pages] {
		ibDataNode state;
		pages->OnUpdate(state, nullptr);
		return Said{ state.GetValue<ibFormId>(ibProtocol::ibForm::ibNotebook::ActivePage),
			state.GetValue<std::int32_t>(ibProtocol::ibForm::ibNotebook::Version) };
	};
	const auto pick = [pages](const ibFormId& page) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibEvent::Page, page);
		pages->OnClientEvent(ibProtocol::ibEvent::ibKind::Page, args);
	};
	const auto run = [&](const ibString& code) {
		ibCompileCode cc(ibT("caller"), ibT("memory"), false);
		cc.AddContextVariable(ibT("Box"), pages);
		cc.AddContextVariable(ibT("First"), first);
		ibString err;
		const auto unit = std::make_shared<ibProcUnit>();
		ASSERT_TRUE(TryCompile(cc, code));
		ASSERT_TRUE(RunBound(cc, *unit, err)) << err.ToStdString();
	};

	const Said opened = said();
	EXPECT_EQ(opened.page, firstId);
	EXPECT_EQ(said().version, opened.version) << "drawn again, nothing is chosen";

	pick(secondId);
	EXPECT_EQ(said().page, secondId);
	EXPECT_EQ(said().version, opened.version) << "the person's own";

	run(ibT("Box.SetActivePage(First);\n"));
	const Said shown = said();
	EXPECT_EQ(shown.page, firstId);
	EXPECT_NE(shown.version, opened.version) << "the page the frame before named - told all the same";

	EXPECT_FALSE(pages->IsSubscribed(ibProtocol::ibEvent::ibKind::Page)) << "nothing runs on it";
	run(ibT("Box.Events.OnPageChanged = Procedure(Page)\nEndProcedure;\n"));
	EXPECT_TRUE(pages->IsSubscribed(ibProtocol::ibEvent::ibKind::Page));
}

// A SHEET FILLED IN PLACE IS READ AGAIN — the document stays the one the box was given, so nothing replaced it; its
// Version moves all the same, in the State and in what a fetch answers, and stays while nobody writes (#862).
struct SheetVersion : TileForm {
	ibValueFrame*                          m_box = nullptr;
	std::shared_ptr<ibSpreadsheetObject>   m_sheet;

	void SetUp() override {
		TileForm::SetUp();
		m_box = m_form->NewObject(g_controlGridBoxCLSID, static_cast<ibValueForm*>(m_form));
		ASSERT_NE(m_box, nullptr);
		const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
		ASSERT_TRUE(m_box->SetPropVal(m_box->FindProp(ibT("Value")), ibValue(document)));
		m_sheet = document->GetSpreadsheetDocument();
		ASSERT_NE(m_sheet, nullptr);
	}

	int Shown() { return Number(State(*m_box), ibProtocol::ibForm::ibSpreadsheet::Version); }
	int Fetched() {
		ibDataNode response;
		EXPECT_TRUE(m_box->Fetch(ibDataNode(), response));
		return Number(response, ibProtocol::ibForm::ibSpreadsheet::Version);
	}
};

TEST_F(SheetVersion, ASheetFilledInPlaceByTheModuleMovesIt) {
	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	const ibValuePtr<ibValueSpreadsheetDocument> area(new ibValueSpreadsheetDocument());
	area->GetSpreadsheetDocument()->SetCellValue(0, 0, ibT("Tea"));

	ibCompileCode cc(wxT("caller"), wxT("memory"), false);
	cc.AddContextVariable(wxT("Box"), m_box);
	cc.AddContextVariable(wxT("Area"), area);
	ASSERT_TRUE(TryCompile(cc,
		wxT("Procedure Fill()\n")
		wxT("  Box.Value.Clear();\n")
		wxT("  Box.Value.Put(Area);\n")
		wxT("EndProcedure\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString err;
	ASSERT_TRUE(RunBound(cc, pu, err)) << err.ToStdString();

	const int opened = Shown();
	EXPECT_EQ(Shown(), opened) << "nobody wrote: the sheet is not read again";

	ASSERT_TRUE(pu.CallAsProc(wxT("Fill")));
	ASSERT_EQ(m_sheet->GetCellValue(0, 0), ibString(ibT("Tea")));
	const int filled = Shown();
	EXPECT_NE(filled, opened);
	EXPECT_EQ(Shown(), filled) << "said once";
	EXPECT_EQ(Fetched(), filled);
}

// What a cell shows is more than its value: a look, a size, a parameter's value, a drawing, the language - each is the sheet's.
TEST_F(SheetVersion, EachChangeOfWhatItShowsMovesIt) {
	int version = Shown();
	const auto moved = [&]() {
		const int now = Shown();
		const bool other = now != version;
		version = now;
		return other;
	};
	m_sheet->SetCellValue(1, 1, ibT("Cost"));
	EXPECT_TRUE(moved()) << "a cell's value";
	m_sheet->SetCellFillType(1, 1, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	EXPECT_TRUE(moved()) << "what fills a cell";
	m_sheet->SetParameter(ibT("Cost"), ibValue(ibNumber(12)));
	EXPECT_TRUE(moved()) << "a parameter's value";
	m_sheet->SetCellBackgroundColour(1, 1, ibColour(255, 0, 0));
	EXPECT_TRUE(moved()) << "a cell's look";
	m_sheet->SetColSize(1, 120);
	EXPECT_TRUE(moved()) << "a column's width";
	m_sheet->SetRowFreeze(1);
	EXPECT_TRUE(moved()) << "the rows frozen";
	m_sheet->AddDrawing(ibSpreadsheetDrawingDescription());
	EXPECT_TRUE(moved()) << "a drawing";
	m_sheet->SetLangCode(ibT("en"));
	EXPECT_TRUE(moved()) << "the language it is read in";
	m_sheet->ClearSpreadsheet();
	EXPECT_TRUE(moved()) << "cleared";
	EXPECT_FALSE(moved()) << "and nothing since";
}

// A change made between a frame and the fetch it asked for: the rows handed over are the sheet as it is now, so they
// are named by the version it has now, and the next frame says the same one.
TEST_F(SheetVersion, AFetchNamesTheSheetItHandsOver) {
	const int opened = Shown();
	m_sheet->SetCellValue(0, 0, ibT("Tea"));
	const int fetched = Fetched();
	EXPECT_NE(fetched, opened);
	EXPECT_EQ(Shown(), fetched);
}

// The person's own edit leaves it: their client holds that sheet already.
TEST_F(SheetVersion, APersonsEditLeavesIt) {
	const int mine = Shown();

	ibSpreadsheetObject edited;
	edited.SetCellValue(0, 0, ibT("Tea"));
	ibDataValue written;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(written, edited.GetSpreadsheetDesc()));
	ibDataNode args;
	args.AddField(ibProtocol::ibForm::ibSpreadsheet::Sheet, written);
	ASSERT_TRUE(m_box->OnClientEvent(ibProtocol::ibEvent::ibKind::Change, args));
	ASSERT_EQ(m_sheet->GetCellValue(0, 0), ibString(ibT("Tea")));

	EXPECT_EQ(Shown(), mine);
}

// A SHEET IN A TAB OF ITS OWN (Show) is the script's as well: a write after it was shown moves the Version the tab's view
// says and its parts name — the box over the same sheet hears it too.
TEST_F(SheetVersion, ATabSaysItAsTheBoxDoes) {
	m_sheet->EnableEditing(false);   // a sheet to read: its first part offers no pictures to choose from
	ibSheetGridBoxDocument document;  // a document in no manager's list, so its view going leaves it be
	ibSheetView view;                 // …and the tab's view
	view.SetDocument(&document);
	document.SetSpreadsheetDocument(m_sheet);
	const auto said = [&view]() {
		ibDataNode frame;
		view.OnDraw(frame);
		return Number(frame.Child(ibProtocol::ibView::State), ibProtocol::ibForm::ibSpreadsheet::Version);
	};

	const int opened = said();
	const int boxed = Shown();
	m_sheet->SetCellValue(0, 0, ibT("Tea"));
	const int written = said();
	EXPECT_NE(written, opened);
	EXPECT_EQ(said(), written) << "said once";
	EXPECT_NE(Shown(), boxed) << "the box over the same sheet";

	ibDataNode part;
	ASSERT_TRUE(view.Fetch(ibDataNode(), part));
	EXPECT_EQ(Number(part, ibProtocol::ibForm::ibSpreadsheet::Version), written);
}

// ⭐ A SHEET COMPOSED WHILE IT IS SHOWN (2026-12-23): its tab says so until the sheet takes what was composed — whole, with the
// values its cells were composed from and how it is shown — and is the sheet it was: the same guid, the same watchers.
TEST_F(SheetVersion, ATabShowsASheetWhileItIsComposed) {
	ibSheetGridBoxDocument document;
	ibSheetView view;
	view.SetDocument(&document);
	const auto sheet = std::make_shared<ibSpreadsheetObject>();
	document.SetSpreadsheetDocument(sheet);
	const auto said = [&view](const char* name) {
		ibDataNode frame;
		view.OnDraw(frame);
		return Number(frame.Child(ibProtocol::ibView::State), name);
	};
	using ibComposeState = ibProtocol::ibForm::ibSpreadsheet::ibComposeState;

	const ibGuid guid = sheet->GetDocGuid();
	const int opened = said(ibProtocol::ibForm::ibSpreadsheet::Version);
	EXPECT_EQ(said(ibProtocol::ibForm::ibSpreadsheet::ComposeState), static_cast<int>(ibComposeState::Composed));
	sheet->SetComposing(std::make_shared<bool>(true));
	EXPECT_EQ(said(ibProtocol::ibForm::ibSpreadsheet::ComposeState), static_cast<int>(ibComposeState::Composing));

	// …or why it was not, till it is composed again (2026-12-29).
	const auto why = [&view] {
		ibDataNode frame;
		view.OnDraw(frame);
		return frame.Child(ibProtocol::ibView::State).GetValue<ibString>(ibProtocol::ibForm::ibSpreadsheet::Error);
	};
	sheet->SetComposeError(ibT("no rights"));
	EXPECT_FALSE(sheet->IsComposing());
	EXPECT_EQ(said(ibProtocol::ibForm::ibSpreadsheet::ComposeState), static_cast<int>(ibComposeState::Refused));
	EXPECT_EQ(why(), ibString(ibT("no rights")));
	sheet->SetComposing(std::make_shared<bool>(true));
	EXPECT_EQ(said(ibProtocol::ibForm::ibSpreadsheet::ComposeState), static_cast<int>(ibComposeState::Composing));
	EXPECT_TRUE(why().IsEmpty());

	ibSpreadsheetObject composed;
	composed.SetCellValue(1, 0, ibT("Tea"));
	composed.SetCellDetailsParameter(1, 0, ibT("Goods"));
	composed.SetParameter(ibT("Goods"), ibValue(ibNumber(12)));
	composed.EnableEditing(false);
	composed.EnableGridLines(false);
	*sheet = std::move(composed);

	EXPECT_FALSE(sheet->IsComposing());
	EXPECT_EQ(said(ibProtocol::ibForm::ibSpreadsheet::ComposeState), static_cast<int>(ibComposeState::Composed));
	EXPECT_NE(said(ibProtocol::ibForm::ibSpreadsheet::Version), opened);
	EXPECT_TRUE(sheet->GetDocGuid() == guid);
	EXPECT_EQ(sheet->GetCellValue(1, 0), ibString(ibT("Tea")));
	ibVariant behind;
	EXPECT_TRUE(sheet->GetCellDetails(1, 0, behind));
	EXPECT_FALSE(sheet->IsEditable());
	EXPECT_FALSE(sheet->GridLinesEnabled());
}

// …and the work that fills it goes with the sheet: its last holder gone — a tab closed over it — whoever made it hears it.
TEST_F(SheetVersion, WhatComposesASheetGoesWithIt) {
	bool stopped = false;
	{
		const auto sheet = std::make_shared<ibSpreadsheetObject>();
		sheet->SetComposing(std::shared_ptr<void>(&stopped, [](void* work) { *static_cast<bool*>(work) = true; }));
		ibSheetFileDocument document(sheet);
		EXPECT_FALSE(stopped);
	}
	EXPECT_TRUE(stopped);
}

// The sheet outlives a document that showed it — the script holds it — and tells it nothing once it is gone.
TEST_F(SheetVersion, ADocumentGoneHearsNoMore) {
	{
		ibSheetFileDocument document(m_sheet);   // a tab's, as Show makes it (ibClientFrame::ShowSpreadsheetDocument)
		const int shown = document.GetVersion();
		m_sheet->SetCellValue(0, 0, ibT("Tea"));
		EXPECT_NE(document.GetVersion(), shown);
	}
	m_sheet->SetCellValue(0, 0, ibT("Milk"));   // a listener left behind would be called on a document gone
	EXPECT_EQ(m_sheet->GetCellValue(0, 0), ibString(ibT("Milk")));
}

// A list form's DataSource is a dynamic list. It already knows its source
// metaobject; the script could not ask, because FillMembers was never bound
// and named no such method. An empty list (no source) answers empty.
TEST_F(BuiltInRuntime, DynamicList_GetMetadataIsCallable) {
	ibValueDynamicList list;
	const long method = list.FindMethod(wxT("GetMetadata"));
	ASSERT_GE(method, 0);
	ibValue result(1);
	ASSERT_TRUE(list.CallAsFunc(method, result, nullptr, 0));
	EXPECT_TRUE(result.IsEmpty());

	const long refresh = list.FindMethod(wxT("Refresh"));
	EXPECT_GE(refresh, 0);
	EXPECT_NE(refresh, method);
}

// #724: the form gives the list's query a parameter. A name the query mentions takes the value, kept by the composer
// the read goes through, under the query's own spelling; any other name — and every name, while the list has no query
// of its own — is refused.
TEST_F(BuiltInRuntime, DynamicList_AParameterOfItsQueryIsGivenByTheForm) {
	ibValueDynamicList list;
	const long setParameter = list.FindMethod(wxT("SetParameter"));
	ASSERT_GE(setParameter, 0);

	ibValue name(ibString(ibT("CurrentItem"))), value(42);
	ibValue* args[] = { &name, &value };
	EXPECT_THROW(list.CallAsProc(setParameter, args, 2), ibBackendRuntimeException);

	list.GetCompositionDesc().m_arbitraryQuery = true;
	list.GetCompositionDesc().SetQuery(ibT("SELECT 1 AS One WHERE 1 = &CurrentItem"));
	name = ibValue(ibString(ibT("currentitem")));
	ASSERT_TRUE(list.CallAsProc(setParameter, args, 2));
	ibValue held;
	ASSERT_TRUE(list.GetModelComposer().GetParameter(ibT("CurrentItem"), held));
	EXPECT_EQ(held.GetInteger(), 42);

	name = ibValue(ibString(ibT("Other")));
	EXPECT_THROW(list.CallAsProc(setParameter, args, 2), ibBackendRuntimeException);
}

TEST_F(BuiltInRuntime, BegOfHourFloorsToTheHour) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var hour public; var minute public; var second public; var day public;\n")
		wxT("var keptHour public; var keptMinute public;\n")
		wxT("var floored; floored = BegOfHour(Date(2024, 3, 15, 14, 40, 7));\n")
		wxT("hour = GetHour(floored); minute = GetMinute(floored);\n")
		wxT("second = GetSecond(floored); day = GetDay(floored);\n")
		wxT("var exact; exact = BegOfHour(Date(2024, 3, 15, 14, 0, 0));\n")
		wxT("keptHour = GetHour(exact); keptMinute = GetMinute(exact);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("hour"), v));
	EXPECT_EQ(v.GetInteger(), 14);
	ASSERT_TRUE(pu.GetPropVal(wxT("minute"), v));
	EXPECT_EQ(v.GetInteger(), 0);
	ASSERT_TRUE(pu.GetPropVal(wxT("second"), v));
	EXPECT_EQ(v.GetInteger(), 0);
	ASSERT_TRUE(pu.GetPropVal(wxT("day"), v));
	EXPECT_EQ(v.GetInteger(), 15);
	ASSERT_TRUE(pu.GetPropVal(wxT("keptHour"), v));
	EXPECT_EQ(v.GetInteger(), 14);
	ASSERT_TRUE(pu.GetPropVal(wxT("keptMinute"), v));
	EXPECT_EQ(v.GetInteger(), 0);
}

// EndOfHour is BegOfHour's pair, as EndOfDay is BegOfDay's: the same hour at :59:59, the day kept.
TEST_F(BuiltInRuntime, EndOfHourIsTheHoursLastSecond) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var hour public; var minute public; var second public; var day public;\n")
		wxT("var last; last = EndOfHour(Date(2024, 3, 15, 14, 40, 7));\n")
		wxT("hour = GetHour(last); minute = GetMinute(last);\n")
		wxT("second = GetSecond(last); day = GetDay(last);\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("hour"), v));
	EXPECT_EQ(v.GetInteger(), 14);
	ASSERT_TRUE(pu.GetPropVal(wxT("minute"), v));
	EXPECT_EQ(v.GetInteger(), 59);
	ASSERT_TRUE(pu.GetPropVal(wxT("second"), v));
	EXPECT_EQ(v.GetInteger(), 59);
	ASSERT_TRUE(pu.GetPropVal(wxT("day"), v));
	EXPECT_EQ(v.GetInteger(), 15);
}

// GetMillisecond is the date's own count, not divided into seconds as a date taken as a number is: two
// of them apart are the time between, to the millisecond, and a date's milliseconds are kept.
TEST_F(BuiltInRuntime, GetMillisecondIsTheDatesOwnCount) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());
	cc.AddContextVariable(wxT("System"), valueSystem, true);

	ASSERT_TRUE(TryCompile(cc,
		wxT("var count public; var between public;\n")
		wxT("count = GetMillisecond(Date(2024, 3, 15, 14, 40, 7));\n")
		wxT("between = GetMillisecond(Date(2024, 3, 15, 14, 40, 8)) - count;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	long long count = 0;
	ASSERT_TRUE(pu.GetPropVal(wxT("count"), v));
	ASSERT_EQ(v.GetNumber().ToInt(count), 0);
	EXPECT_EQ(count, ibDateTime(2024, 3, 15, 14, 40, 7).GetValue());
	long long between = 0;
	ASSERT_TRUE(pu.GetPropVal(wxT("between"), v));
	ASSERT_EQ(v.GetNumber().ToInt(between), 0);
	EXPECT_EQ(between, 1000);

	// …and the milliseconds a date holds come out with it.
	long long withMilliseconds = 0;
	const ibNumber counted = ibValueSystemFunction::GetMillisecond(ibValue(ibDateTime(2024, 3, 15, 14, 40, 7, 250)));
	ASSERT_EQ(counted.ToInt(withMilliseconds), 0);
	EXPECT_EQ(withMilliseconds - count, 250);
}

TEST(RuntimeTest, ValueListHoldsItemsAndWalksThem) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var n public; var held public; var shown public; var mark public; var bare public;\n")
		wxT("var found public; var missing public; var walked public; var left public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(1, \"one\", true);\n")
		wxT("list.Add(2);\n")
		wxT("n = list.Count();\n")
		wxT("var item; item = list.Get(0);\n")
		wxT("held = item.Value;\n")
		wxT("shown = item.Presentation;\n")
		wxT("mark = item.Check;\n")
		wxT("bare = list.Get(1).Presentation;\n")
		wxT("found = list.FindByValue(2);\n")
		wxT("missing = list.FindByValue(9);\n")
		wxT("walked = 0;\n")
		wxT("Foreach it In list Do\n")
		wxT("  walked = walked + it.Value;\n")
		wxT("EndDo;\n")
		wxT("list.Delete(0);\n")
		wxT("left = list.Count();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("n"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("held"), v));
	EXPECT_EQ(1, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("shown"), v));
	EXPECT_EQ(wxT("one"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("mark"), v));
	EXPECT_TRUE(v.GetBoolean());
	// Given none, an item takes its value's text as its presentation.
	ASSERT_TRUE(pu.GetPropVal(wxT("bare"), v));
	EXPECT_EQ(wxT("2"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("found"), v));
	EXPECT_FALSE(v.IsEmpty());
	ASSERT_TRUE(pu.GetPropVal(wxT("missing"), v));
	EXPECT_TRUE(v.IsEmpty());
	ASSERT_TRUE(pu.GetPropVal(wxT("walked"), v));
	EXPECT_EQ(3, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("left"), v));
	EXPECT_EQ(1, v.GetInteger());
}

// String() of a list said its type's name: a label's shelf cell read "ValueList" (#826). It is the items now, by their
// presentation — the value where an item has none — and a string joined with the list reads the same.
TEST_F(BuiltInRuntime, AValueListReadsAsItsItems)
{
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // String(), as a host binds it
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	cc.AddContextVariable(wxT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var empty public; var items public; var joined public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("empty = String(list);\n")
		wxT("list.Add(\"A-01\"); list.Add(\"B-12\", \"Shelf B\"); list.Add(3);\n")
		wxT("items = String(list);\n")
		wxT("joined = \"\" + list;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("empty"), v));
	EXPECT_EQ(wxT(""), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("items"), v));
	EXPECT_EQ(wxT("A-01; Shelf B; 3"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("joined"), v));
	EXPECT_EQ(wxT("A-01; Shelf B; 3"), v.GetString());
}

// Delete(item) used to read the item as an index, and that read is 0, so the first
// element went and the one that was passed stayed.
TEST(RuntimeTest, ValueListDeleteRemovesTheItemThatWasPassed)
{
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var first public; var second public; var n public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(\"a\"); list.Add(\"b\"); list.Add(\"c\");\n")
		wxT("var item; item = list.Get(1);\n")
		wxT("list.Delete(item);\n")
		wxT("first = list.Get(0).Value;\n")
		wxT("second = list.Get(1).Value;\n")
		wxT("n = list.Count();\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("first"), v));
	EXPECT_EQ(wxT("a"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("second"), v));
	EXPECT_EQ(wxT("c"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("n"), v));
	EXPECT_EQ(2, v.GetInteger());

	ibCompileCode byIndex(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(byIndex,
		wxT("var first public; var second public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(\"a\"); list.Add(\"b\"); list.Add(\"c\");\n")
		wxT("list.Delete(1);\n")
		wxT("first = list.Get(0).Value;\n")
		wxT("second = list.Get(1).Value;\n")));
	const auto indexUnitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& indexUnit = *indexUnitHolder;
	ASSERT_TRUE(RunBound(byIndex, indexUnit, strError)) << strError.ToStdString();
	ASSERT_TRUE(indexUnit.GetPropVal(wxT("first"), v));
	EXPECT_EQ(wxT("a"), v.GetString());
	ASSERT_TRUE(indexUnit.GetPropVal(wxT("second"), v));
	EXPECT_EQ(wxT("c"), v.GetString());

	ibCompileCode missing(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(missing,
		wxT("var one; one = New ValueList();\n")
		wxT("var other; other = New ValueList();\n")
		wxT("one.Add(\"a\");\n")
		wxT("other.Delete(one.Get(0));\n")));
	const auto missingUnitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& missingUnit = *missingUnitHolder;
	EXPECT_FALSE(RunBound(missing, missingUnit, strError));
	EXPECT_TRUE(strError.Contains(wxT("not in the list")));

	// A value, or Undefined, is neither an item nor an index. Reading either as
	// a number answered 0 and removed the first element.
	ibCompileCode byValue(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(byValue,
		wxT("var n public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(\"a\"); list.Add(\"b\");\n")
		wxT("list.Delete(\"b\");\n")
		wxT("n = list.Count();\n")));
	const auto valueUnitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& valueUnit = *valueUnitHolder;
	EXPECT_FALSE(RunBound(byValue, valueUnit, strError));
	EXPECT_TRUE(strError.Contains(wxT("item or an index")));

	ibCompileCode byEmpty(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(byEmpty,
		wxT("var n public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(\"a\");\n")
		wxT("list.Delete(Undefined);\n")
		wxT("n = list.Count();\n")));
	const auto emptyUnitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& emptyUnit = *emptyUnitHolder;
	EXPECT_FALSE(RunBound(byEmpty, emptyUnit, strError));
	EXPECT_TRUE(strError.Contains(wxT("item or an index")));
}

// The rest of what ported code asks of a value list: a copy that does not share items, the two sorts,
// marking every item, moving one, list[i] as the item at i, and Index(item) as Table.Index answers it.
TEST(RuntimeTest, ValueListCopiesSortsMovesAndIndexes) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var copied public; var kept public; var byValue public; var byValueDown public;\n")
		wxT("var byShown public; var marked public; var moved public; var indexed public; var at public; var away public;\n")
		wxT("Function Spell(l)\n")
		wxT("  var s; s = \"\";\n")
		wxT("  Foreach it In l Do s = s + it.Value; EndDo;\n")
		wxT("  Return s;\n")
		wxT("EndFunction\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(\"b\", \"2\"); list.Add(\"c\", \"1\"); list.Add(\"a\", \"3\");\n")
		wxT("var copy; copy = list.Copy();\n")
		wxT("copy.Get(0).Value = \"z\";\n")
		wxT("copied = Spell(copy); kept = Spell(list);\n")
		wxT("list.SortByValue(); byValue = Spell(list);\n")
		wxT("list.SortByValue(false); byValueDown = Spell(list);\n")
		wxT("list.SortByPresentation(); byShown = Spell(list);\n")
		wxT("list.FillChecks(true);\n")
		wxT("marked = list.Get(0).Check and list.Get(1).Check and list.Get(2).Check;\n")
		wxT("list.Move(list.Get(0), 2); list.Move(1, -1); moved = Spell(list);\n")
		wxT("indexed = list[2].Value;\n")
		wxT("at = list.Index(list[1]); away = list.Index(copy.Get(0));\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("copied"), v));
	EXPECT_EQ(wxT("zca"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("kept"), v));
	EXPECT_EQ(wxT("bca"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("byValue"), v));
	EXPECT_EQ(wxT("abc"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("byValueDown"), v));
	EXPECT_EQ(wxT("cba"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("byShown"), v));
	EXPECT_EQ(wxT("cba"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("marked"), v));
	EXPECT_TRUE(v.GetBoolean());
	// c b a -> Move(c, 2) -> b a c -> Move(1, -1) -> a b c
	ASSERT_TRUE(pu.GetPropVal(wxT("moved"), v));
	EXPECT_EQ(wxT("abc"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("indexed"), v));
	EXPECT_EQ(wxT("c"), v.GetString());
	ASSERT_TRUE(pu.GetPropVal(wxT("at"), v));
	EXPECT_EQ(1, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("away"), v));
	EXPECT_EQ(-1, v.GetInteger());

	// A move past either end, and a value that is neither an item nor an index, are refused.
	const wxChar* const refusals[] = {
		wxT("var l; l = New ValueList(); l.Add(1); l.Add(2); l.Move(0, 2);\n"),
		wxT("var l; l = New ValueList(); l.Add(1); l.Add(2); l.Move(l.Get(0), -1);\n"),
		wxT("var l; l = New ValueList(); l.Add(1); l.Move(\"1\", 0);\n"),
		wxT("var l; l = New ValueList(); l.Add(1); var x; x = l[1];\n"),
	};
	for (const wxChar* const code : refusals) {
		ibCompileCode refused(wxT("test"), wxT("memory"), false);
		ASSERT_TRUE(TryCompile(refused, code));
		const auto refusedUnitHolder = std::make_shared<ibProcUnit>();
		ibProcUnit& refusedUnit = *refusedUnitHolder;
		ibString refusedError;
		EXPECT_FALSE(RunBound(refused, refusedUnit, refusedError)) << code;
	}
}

TEST(RuntimeTest, ValueListUnloadsAndLoadsValues) {
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(cc,
		wxT("var n public; var first public; var second public;\n")
		wxT("var left public; var held public; var shown public; var mark public;\n")
		wxT("var list; list = New ValueList();\n")
		wxT("list.Add(1, \"one\", true);\n")
		wxT("list.Add(2);\n")
		wxT("var values; values = list.UnloadValues();\n")
		wxT("n = values.Count();\n")
		wxT("first = values.Get(0);\n")
		wxT("second = values.Get(1);\n")
		wxT("list.Add(9, \"nine\", true);\n")
		wxT("list.LoadValues(values);\n")
		wxT("left = list.Count();\n")
		wxT("var item; item = list.Get(0);\n")
		wxT("held = item.Value;\n")
		wxT("shown = item.Presentation;\n")
		wxT("mark = item.Check;\n")));

	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString strError;
	ASSERT_TRUE(RunBound(cc, pu, strError)) << strError.ToStdString();

	ibValue v;
	ASSERT_TRUE(pu.GetPropVal(wxT("n"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("first"), v));
	EXPECT_EQ(1, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("second"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("left"), v));
	EXPECT_EQ(2, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("held"), v));
	EXPECT_EQ(1, v.GetInteger());
	ASSERT_TRUE(pu.GetPropVal(wxT("shown"), v));
	EXPECT_EQ(wxT("1"), v.GetString());   // loaded with no presentation: the value's text is taken as one
	ASSERT_TRUE(pu.GetPropVal(wxT("mark"), v));
	EXPECT_FALSE(v.GetBoolean());

	ibCompileCode refused(wxT("test"), wxT("memory"), false);
	ASSERT_TRUE(TryCompile(refused,
		wxT("var list; list = New ValueList();\n")
		wxT("list.LoadValues(1);\n")));
	const auto refusedUnitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& refusedUnit = *refusedUnitHolder;
	ibString refusedError;
	EXPECT_FALSE(RunBound(refused, refusedUnit, refusedError));
	EXPECT_TRUE(refusedError.Contains(wxT("array")));
}


// A value list is a form's data source as a table is: its explorer is a table, so an attribute of that type drops
// as a table box, and the columns are the kind's own. Only the value is shown; the other three are there to add.
TEST(RuntimeTest, ValueListIsATableSourceWithTheKindsColumns) {
	ibValuePtr<ibValueValueList> list(new ibValueValueList());
	const ibSourceDataObject::ibSourceExplorer* explorer = list->GetSourceExplorer();
	ASSERT_NE(explorer, nullptr);
	EXPECT_TRUE(explorer->IsTableSection());
	ASSERT_EQ(4u, explorer->GetHelperCount());
	EXPECT_EQ(wxT("Value"), explorer->GetHelper(0)->GetSourceName());
	EXPECT_TRUE(explorer->GetHelper(0)->IsVisible());
	EXPECT_EQ(wxT("Presentation"), explorer->GetHelper(1)->GetSourceName());
	EXPECT_FALSE(explorer->GetHelper(1)->IsVisible());
	EXPECT_EQ(wxT("Check"), explorer->GetHelper(2)->GetSourceName());
	EXPECT_FALSE(explorer->GetHelper(2)->IsVisible());
	EXPECT_EQ(wxT("Picture"), explorer->GetHelper(3)->GetSourceName());
	EXPECT_FALSE(explorer->GetHelper(3)->IsVisible());

	// The value is what the list's ValueType says, a string until it is set; the presentation is a string, the check a
	// boolean, the picture a picture.
	const ibValueModel::ibValueModelColumnCollection* const columns = list->GetColumnCollection();
	EXPECT_EQ(1u, columns->GetColumnInfo(0)->GetColumnType().GetClsidCount());
	EXPECT_TRUE(columns->GetColumnInfo(0)->GetColumnType().ContainType(ibValueTypes::TYPE_STRING));
	EXPECT_TRUE(columns->GetColumnInfo(1)->GetColumnType().ContainType(ibValueTypes::TYPE_STRING));
	EXPECT_TRUE(columns->GetColumnInfo(2)->GetColumnType().ContainType(ibValueTypes::TYPE_BOOLEAN));
	EXPECT_TRUE(columns->GetColumnInfo(3)->GetColumnType().ContainType(g_valuePictureCLSID));

	// A row shows its presentation, and its value when it has none.
	list->Add(ibValue(7), ibString(), false, ibValue());
	list->Add(ibValue(8), ibString(wxT("eight")), true, ibValue());
	ibValue shown;
	list->GetValueByRow(shown, list->GetItem(0), ibValueValueList::ePresentation);
	EXPECT_EQ(wxT("7"), shown.GetString());
	list->GetValueByRow(shown, list->GetItem(1), ibValueValueList::ePresentation);
	EXPECT_EQ(wxT("eight"), shown.GetString());
	list->GetValueByRow(shown, list->GetItem(1), ibValueValueList::eCheck);
	EXPECT_TRUE(shown.GetBoolean());
	// An item given no picture holds an empty one, not Undefined.
	ibValue picture;
	ASSERT_TRUE(list->GetValueByMetaId(list->GetItem(0), static_cast<std::int64_t>(ibValueValueList::ePicture), picture));
	EXPECT_EQ(g_valuePictureCLSID, picture.GetClassType());
	EXPECT_TRUE(picture.IsEmpty());
}

// NumberInWords — the number spelled by its language's rules (ICU, core/localization/numberInWords.h), the noun after it
// in the form named for its plural category, the fraction as digits when the subject names it.
TEST_F(BuiltInRuntime, NumberInWordsSpellsTheSubject) {
	const ibString rubles = ibT("one=рубль; few=рубля; many=рублей; gender=m");
	const ibString kopecks = rubles + ibT("; fractionOne=копейка; fractionFew=копейки; fractionMany=копеек");
	const auto spelled = [](const ibNumber& number, const ibChar* format, const ibString& subject) {
		return ibValueSystemFunction::NumberInWords(ibValue(number), format, subject);
	};
	const auto exact = [](const ibChar* text) {
		ibNumber number;
		EXPECT_TRUE(number.FromString(text)) << ibString(text).ToStdString();
		return number;
	};

	// ru: one, few, many - 21 is "one", 123 "few", 11 and 0 "many"; the gender the number agrees with
	EXPECT_EQ(spelled(21, ibT("L=ru"), rubles), ibString(ibT("Двадцать один рубль")));
	EXPECT_EQ(spelled(11, ibT("L=ru"), rubles), ibString(ibT("Одиннадцать рублей")));
	EXPECT_EQ(spelled(2, ibT("L=ru"), ibT("one=тысяча; few=тысячи; many=тысяч; gender=f")), ibString(ibT("Две тысячи")));
	EXPECT_EQ(spelled(exact(ibT("123.45")), ibT("L = ru_RU"), kopecks), ibString(ibT("Сто двадцать три рубля 45 копеек")));
	EXPECT_EQ(spelled(exact(ibT("21.05")), ibT("L=ru"), kopecks), ibString(ibT("Двадцать один рубль 05 копеек")));
	EXPECT_EQ(spelled(exact(ibT("-0.5")), ibT("L=ru"), rubles + ibT("; digits=2")), ibString(ibT("Минус ноль рублей 50")));
	// uk, en: their own categories - the same keys
	EXPECT_EQ(spelled(22, ibT("L=uk"), ibT("one=гривня; few=гривні; many=гривень; gender=f")), ibString(ibT("Двадцять дві гривні")));
	EXPECT_EQ(spelled(21, ibT("L=en"), ibT("one=dollar; other=dollars")), ibString(ibT("Twenty-one dollars")));
	EXPECT_EQ(spelled(1, ibT("L=en"), ibT("one=dollar; other=dollars")), ibString(ibT("One dollar")));
	// no subject: the number alone, its sign in words
	EXPECT_EQ(spelled(-1, ibT("L=en"), ibString()), ibString(ibT("Minus one")));
	EXPECT_EQ(spelled(0, ibT("L=uk"), ibString()), ibString(ibT("Нуль")));
	// FS - the fraction in words, in its noun's gender; AU - the verbose form, where the language has one
	EXPECT_EQ(spelled(exact(ibT("2341.56")), ibT("L=ru; FS"),
		ibT("one=доллар; few=доллара; many=долларов; gender=m; fractionOne=цент; fractionFew=цента; fractionMany=центов; fractionGender=m")),
		ibString(ibT("Две тысячи триста сорок один доллар пятьдесят шесть центов")));
	EXPECT_EQ(spelled(123, ibT("L=en; AU=true"), ibT("one=dollar; other=dollars")), ibString(ibT("One hundred and twenty-three dollars")));
	EXPECT_EQ(spelled(123, ibT("L=en; AU=false"), ibT("one=dollar; other=dollars")), ibString(ibT("One hundred twenty-three dollars")));
	// digits=0 - a currency with no fraction (the yen): the amount rounded and said whole
	EXPECT_EQ(spelled(exact(ibT("1234.56")), ibT("L=en"), ibT("one=yen; other=yen; digits=0")),
		ibString(ibT("One thousand two hundred thirty-five yen")));
	EXPECT_EQ(spelled(2, ibT("L=uk"), ibT("one=єна; few=єни; many=єн; other=єни; gender=f; digits=0")), ibString(ibT("Дві єни")));

	// refused, not guessed: a language ICU does not know, a key the subject has not, a gender it has not, digits that
	// are none, a fraction's forms with no fraction, a category given no form (21 is "other" in en; 1.5 is "other" in
	// ru), a gender the language has not
	EXPECT_THROW(spelled(21, ibT("L=xx"), ibString()), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=ru"), ibT("plural=рублей")), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=ru"), ibT("one=рубль; gender=x")), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=ru"), rubles + ibT("; digits=-1")), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=ru"), kopecks + ibT("; digits=0")), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=en"), ibT("one=dollar")), ibCoreException);
	EXPECT_THROW(spelled(exact(ibT("1.5")), ibT("L=ru"), rubles), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=fr"), ibT("one=euro; many=euros; other=euros; gender=n")), ibCoreException);
	// …and in the format: a verbose form the language has not, a flag that is neither, a code with no meaning here
	EXPECT_THROW(spelled(21, ibT("L=ru; AU"), rubles), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=ru; FS=yes"), rubles), ibCoreException);
	EXPECT_THROW(spelled(21, ibT("L=ru; NFD=2"), rubles), ibCoreException);

	ibCompileCode cc(ibT("test"), ibT("memory"), false);
	ibValuePtr<ibValueSystemFunction> valueSystem(new ibValueSystemFunction());   // the global API, as a host binds it
	cc.AddContextVariable(ibT("System"), valueSystem, true);
	ASSERT_TRUE(TryCompile(cc,
		ibT("var words public;\n")
		ibT("words = NumberInWords(21, \"L=ru\", \"one=рубль; few=рубля; many=рублей; gender=m\");\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString error;
	ASSERT_TRUE(RunBound(cc, pu, error)) << error.ToStdString();
	ibValue words;
	ASSERT_TRUE(pu.GetPropVal(ibT("words"), words));
	EXPECT_EQ(words.GetString(), ibString(ibT("Двадцать один рубль")));
}

// PictureLib (the engine's pictures) and PictureApplicationLib (the application's) are the application's exports, as
// Metadata and Data are: its module manager makes them and binds the names. A property is a picture.
TEST(RuntimeTest, PictureLibNamesTheEnginesPicturesAndPictureApplicationLibTheApplications) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	auto* logo = dynamic_cast<ibValueMetaObjectPicture*>(cfg.CreateMetaObject(g_metaPictureCLSID, root, false));
	ASSERT_NE(logo, nullptr);
	logo->SetName(ibT("Logo"));

	ibValueModuleManagerStudio manager(&cfg, root);
	ibCompileCode cc(ibT("test"), ibT("memory"), false);
	for (const ibString& name : { ibString(ibT("PictureLib")), ibString(ibT("PictureApplicationLib")) }) {
		const auto bound = manager.GetGlobalVariables().find(name);
		ASSERT_NE(bound, manager.GetGlobalVariables().end()) << name.ToStdString();
		ASSERT_NE(bound->second, nullptr);
		// The compiler asks every global for its type; one not registered asserts there.
		EXPECT_NE(bound->second->GetClassType(), static_cast<ibClassId>(0)) << name.ToStdString();
		cc.AddContextVariable(name, bound->second, false);
	}
	ASSERT_TRUE(TryCompile(cc,
		ibT("var own public;\n")
		ibT("var engine public;\n")
		ibT("own = PictureApplicationLib.Logo;\n")
		ibT("engine = PictureLib.Error;\n")));
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	ibString error;
	ASSERT_TRUE(RunBound(cc, pu, error)) << error.ToStdString();

	ibValue own;
	ASSERT_TRUE(pu.GetPropVal(ibT("own"), own));
	ibValuePicture* ownPicture = own.ConvertToType<ibValuePicture>();
	ASSERT_NE(ownPicture, nullptr);
	EXPECT_TRUE(ownPicture->GetPictureDesc() == ibPictureDescription(logo->GetGuid()));

	ibValue engine;
	ASSERT_TRUE(pu.GetPropVal(ibT("engine"), engine));
	ibValuePicture* enginePicture = engine.ConvertToType<ibValuePicture>();
	ASSERT_NE(enginePicture, nullptr);
	EXPECT_TRUE(enginePicture->GetPictureDesc() == ibPictureDescription(g_picErrorCLSID));
}

// The two libraries do not mix: an application picture named like an engine one is PictureApplicationLib's only, and
// PictureLib still answers with the engine's; the application's library lists its own pictures and nothing else.
TEST(RuntimeTest, PictureLibAndPictureApplicationLibDoNotMix) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	auto* own = dynamic_cast<ibValueMetaObjectPicture*>(cfg.CreateMetaObject(g_metaPictureCLSID, root, false));
	ASSERT_NE(own, nullptr);
	own->SetName(ibT("Error"));

	const ibValue applicationHolder(new ibValueModuleManager::ibValuePictureApplicationLibUnit(&cfg));
	ibValue* const application = applicationHolder.GetRef();
	ASSERT_EQ(application->GetNProps(), 1);
	ibValue picture;
	ASSERT_TRUE(application->GetPropVal(application->FindProp(ibT("Error")), picture));
	ibValuePicture* got = picture.ConvertToType<ibValuePicture>();
	ASSERT_NE(got, nullptr);
	EXPECT_TRUE(got->GetPictureDesc() == ibPictureDescription(own->GetGuid()));

	const ibValue engineHolder(new ibValueModuleManager::ibValuePictureLibUnit());
	ibValue* const engine = engineHolder.GetRef();
	ASSERT_TRUE(engine->GetPropVal(engine->FindProp(ibT("Error")), picture));
	got = picture.ConvertToType<ibValuePicture>();
	ASSERT_NE(got, nullptr);
	EXPECT_TRUE(got->GetPictureDesc() == ibPictureDescription(g_picErrorCLSID));
	// A picture reads as a picture, whichever it is.
	EXPECT_EQ(picture.GetString(), ibString(ibT("Picture")));
}

// PictureApplicationLib reads the application's pictures at every ask: one added after the names were read is a name
// at once — the editor's completion lists it, the code reaches it. It kept the list it read first and missed it.
TEST(RuntimeTest, PictureApplicationLibSeesAPictureAddedAfterItWasRead) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	auto* logo = dynamic_cast<ibValueMetaObjectPicture*>(cfg.CreateMetaObject(g_metaPictureCLSID, root, false));
	ASSERT_NE(logo, nullptr);
	logo->SetName(ibT("Logo"));

	const ibValue holder(new ibValueModuleManager::ibValuePictureApplicationLibUnit(&cfg));
	ibValue* const application = holder.GetRef();
	ASSERT_EQ(application->GetNProps(), 1);
	EXPECT_EQ(application->FindProp(ibT("Banner")), ibNOT_FOUND);

	auto* banner = dynamic_cast<ibValueMetaObjectPicture*>(cfg.CreateMetaObject(g_metaPictureCLSID, root, false));
	ASSERT_NE(banner, nullptr);
	banner->SetName(ibT("Banner"));

	ASSERT_EQ(application->GetNProps(), 2);
	const long at = application->FindProp(ibT("banner"));   // a name: case does not matter
	ASSERT_NE(at, ibNOT_FOUND);
	EXPECT_EQ(application->GetPropName(at), ibString(ibT("Banner")));
	ibValue picture;
	ASSERT_TRUE(application->GetPropVal(at, picture));
	ibValuePicture* got = picture.ConvertToType<ibValuePicture>();
	ASSERT_NE(got, nullptr);
	EXPECT_TRUE(got->GetPictureDesc() == ibPictureDescription(banner->GetGuid()));
}

// PictureLib is the engine's registered pictures and nothing else: a class's icon is its class's — taken with them,
// `Report` and `Table` were two pictures each and the second was out of every name's reach.
TEST(RuntimeTest, PictureLibHoldsTheRegisteredPicturesAlone) {
	const ibValue holder(new ibValueModuleManager::ibValuePictureLibUnit());
	ibValue* const engine = holder.GetRef();
	EXPECT_EQ(engine->GetNProps(), static_cast<long>(ibPictureRegistry::GetArrayPicture().size()));
	EXPECT_EQ(engine->FindProp(ibT("Catalog")), ibNOT_FOUND);
	// Every name reaches its own place: none stands twice.
	for (long at = 0; at < engine->GetNProps(); ++at)
		EXPECT_EQ(engine->FindProp(engine->GetPropName(at)), at) << engine->GetPropName(at).ToStdString();
}

// AN IDLE HANDLER'S INTERVAL IS SECONDS WITH THE FRACTION (#928): read as a whole number, "0.5" was 0 - a script's "right after
// this event, once" attached nothing, and nothing said so. What would never run is refused. The handler stands FIRST in the
// module: its code begins at 0 there, and that was taken for no such procedure.
TEST_F(FormRuntime, AnIdleHandlerOfAFractionOfASecondRuns) {
	auto session = std::make_shared<FramedSession>(wxT("form-idle-fraction"), ibSessionKind::Workspace);
	ibSessionHolder holder = ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session);
	KeyFrame frame(std::move(holder));
	session->Attach(&frame);
	ibSessionScope scope(session.get());

	const short savedStyle = ibCompileCode::GetCodeStyle();
	ibCompileCode::SetCodeStyle(CODE_VES);
	struct StyleRestore {
		short saved;
		~StyleRestore() { ibCompileCode::SetCodeStyle(saved); }
	} styleRestore{ savedStyle };

	ibMetaDataApplicationFile cfg;
	auto* const meta = dynamic_cast<ibValueMetaObjectFormBase*>(
		cfg.CreateMetaObject(g_metaSharedFormCLSID, cfg.GetRootMetaObject(), false));
	ASSERT_NE(meta, nullptr);
	meta->SetModuleText(
		wxT("Procedure Tick()\n")
		wxT("  ThisForm.Modified = True;\n")
		wxT("EndProcedure\n")
		wxT("Procedure Attach(Name, Seconds) Public\n")
		wxT("  ThisForm.AttachIdleHandler(Name, Seconds, True);\n")
		wxT("EndProcedure\n"));
	ibValuePtr<ibValueForm> form(new ibValueForm(ibFormRequest(), meta));
	ASSERT_TRUE(form->InitializeFormModule());

	const auto attach = [&form](const wchar_t* name, const wchar_t* seconds) {
		ibValue procedure{ ibString(name) }, interval{ ibNumber(seconds) };
		form->ExecAsProc(wxT("Attach"), procedure, interval);
	};
	attach(wxT("Tick"), wxT("0.3"));
	form->RunIdleHandlers();
	EXPECT_FALSE(form->IsModified()) << "not due yet";
	std::this_thread::sleep_for(std::chrono::milliseconds(350));
	form->RunIdleHandlers();
	EXPECT_TRUE(form->IsModified()) << "due once its fraction has passed";

	form->Modify(false);
	std::this_thread::sleep_for(std::chrono::milliseconds(350));
	form->RunIdleHandlers();
	EXPECT_FALSE(form->IsModified()) << "a once-only handler went after its run";

	const auto refusal = [&attach](const wchar_t* name, const wchar_t* seconds) {
		try {
			attach(name, seconds);
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription();
		}
		return ibString();
	};
	EXPECT_TRUE(refusal(wxT("Tick"), wxT("0")).Contains(ibT("Tick")));
	EXPECT_TRUE(refusal(wxT("Tick"), wxT("-1")).Contains(ibT("Tick")));
	EXPECT_TRUE(refusal(wxT("Tock"), wxT("1")).Contains(ibT("Tock")));
}
