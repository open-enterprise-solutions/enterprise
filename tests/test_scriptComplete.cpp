// =============================================================================
// OES Enterprise — what the editor is told at a caret (compiler/scriptComplete)
//
// The three doors read ONE artefact — the bytecode the compiler just produced —
// and until this file there was no test of any of them. The battery that drove
// the work was a live one (a running studio answering over MCP), which is the
// right instrument for measuring coverage over real modules and the wrong one
// for CI: it needs a running application and a database.
//
// These need none of the three. `moduleObject` is passed rather than reached
// for, and null answers about the bare language (scriptComplete.h) — so a text,
// a caret and an expectation is the whole fixture.
//
// ⚠ THE BINARY IS FORCED TO VES for the whole run (test_compiler.cpp's global
// environment), so the sources here are written Function…EndFunction.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/compiler/compileCode.h"
#include "backend/compiler/scriptComplete.h"

namespace {

// The caret is written INTO the source as `$` and removed before compiling. A
// position counted by hand is a number that drifts the moment a line above it
// is edited, and then the test measures a different caret than it reads as.
std::vector<ibCaretName> NamesAt(const ibString& marked)
{
	const size_t at = marked.find(wxT('$'));
	EXPECT_NE(at, ibString::npos) << "the source carries no $ caret marker";

	ibString text = marked;
	text.Remove(at, 1);

	std::vector<ibCaretName> names;
	ibNamesAtCaret(text, (unsigned int)at, nullptr, names);
	return names;
}

bool Offers(const std::vector<ibCaretName>& names, const ibString& name)
{
	for (const ibCaretName& entry : names)
		if (entry.m_name.IsSameAs(name, false))
			return true;
	return false;
}

// Names its failure: a bare EXPECT_FALSE(Offers(...)) prints "Actual: true" and
// leaves the list — the one thing worth reading — out of the report.
::testing::AssertionResult DoesNotOffer(const std::vector<ibCaretName>& names, const ibString& name)
{
	if (!Offers(names, name))
		return ::testing::AssertionSuccess();

	ibString all;
	for (const ibCaretName& entry : names)
		all << entry.m_name << wxT(" ");
	return ::testing::AssertionFailure()
		<< "offered `" << name.ToStdString() << "`; the list was: " << all.ToStdString();
}

// The same `$` marker, asked where the name at it is declared: the line, or 0 when there is nowhere to go.
unsigned int DefinitionLineAt(const ibString& marked)
{
	const size_t at = marked.find(wxT('$'));
	EXPECT_NE(at, ibString::npos) << "the source carries no $ caret marker";

	ibString text = marked;
	text.Remove(at, 1);

	ibCaretDefinition definition;
	return ibDefinitionAtCaret(text, (unsigned int)at, nullptr, definition) ? definition.m_line : 0;
}

} // namespace

// ===========================================================================
// The order gate — a name written below the caret cannot be written here
// ===========================================================================

// ⭐⭐ THE DEFECT THIS FILE WAS OPENED FOR. `a = X;` with no `var` is an implicit
// local, and the compiler writes NO tape declarator for one — so the gate had no
// position to compare and the name was offered at every caret in the body,
// twelve lines above the statement that creates it (Max, screenshot 2026-09-09).
TEST(NamesAtCaret, AnImplicitVariableIsNotOfferedAboveItsOwnCreation)
{
	const std::vector<ibCaretName> names = NamesAt(
		wxT("Function Handler() Public\n")
		wxT("  var records;\n")
		wxT("  records = 1;\n")
		wxT("  $\n")
		wxT("  a = 2;\n")
		wxT("  Return records;\n")
		wxT("EndFunction\n"));

	EXPECT_TRUE(DoesNotOffer(names, wxT("a")));
	// The control: a name written ABOVE is exactly as visible as it ever was, so
	// a green first line cannot mean "the list came back empty".
	EXPECT_TRUE(Offers(names, wxT("records")));
}

// The other half of the same rule, and the one that says the gate did not simply
// become "hide every implicit variable": below its creation it is an ordinary
// name.
TEST(NamesAtCaret, AnImplicitVariableIsOfferedBelowItsCreation)
{
	const std::vector<ibCaretName> names = NamesAt(
		wxT("Function Handler() Public\n")
		wxT("  total = 1;\n")
		wxT("  $\n")
		wxT("  Return total;\n")
		wxT("EndFunction\n"));

	EXPECT_TRUE(Offers(names, wxT("total")));
}

// A `var` carries its declarator's position on the tape, so this half of the
// gate predates the implicit-variable work — pinned here because both halves now
// answer through the same lambda and a change to one can silently move the other.
TEST(NamesAtCaret, ADeclaredVariableIsNotOfferedAboveItsDeclaration)
{
	const std::vector<ibCaretName> names = NamesAt(
		wxT("Function Handler() Public\n")
		wxT("  $\n")
		wxT("  var later;\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n"));

	EXPECT_TRUE(DoesNotOffer(names, wxT("later")));
}

// 🛑 A PARAMETER IS EXEMPT FROM THE ORDER QUESTION — it is visible throughout its
// body by the language's own rule. It reaches the gate at all only because the
// frame's locals table holds the parameters too, and it has no declarator
// either, so without the exemption it would be dated by its FIRST USE and hidden
// from every caret above that.
TEST(NamesAtCaret, AParameterIsOfferedAboveItsFirstUse)
{
	const std::vector<ibCaretName> names = NamesAt(
		wxT("Function Handler(Amount) Public\n")
		wxT("  $\n")
		wxT("  Return Amount;\n")
		wxT("EndFunction\n"));

	EXPECT_TRUE(Offers(names, wxT("Amount")));
}

// A name is not a candidate for its own completion: typing `cat` compiles as a
// name this text declares, and the dropdown listed `cat` above `Catalogs`.
TEST(NamesAtCaret, TheWordBeingTypedIsNotOfferedAsItsOwnCompletion)
{
	const std::vector<ibCaretName> names = NamesAt(
		wxT("Function Handler() Public\n")
		wxT("  cat$\n")
		wxT("EndFunction\n"));

	EXPECT_TRUE(DoesNotOffer(names, wxT("cat")));
}

// ===========================================================================
// Go to definition — where the procedure or function at the caret is declared
// ===========================================================================

// A function written BELOW its call is found where the call finds it: the text is compiled whole, not cut at the
// caret. The line is the header's, counted from 1 as a message counts.
TEST(DefinitionAtCaret, ACallFindsAFunctionDeclaredBelowIt)
{
	EXPECT_EQ(DefinitionLineAt(
		wxT("Function Handler() Public\n")
		wxT("  Hel$per();\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n")
		wxT("\n")
		wxT("Procedure Helper()\n")
		wxT("EndProcedure\n")), 6u);
}

// The caret on the name's FIRST letter is on the name. The stream answers for the token begun before the caret, which
// there is the one in front of it — the name is reached only by taking the caret to its end.
TEST(DefinitionAtCaret, TheCaretOnTheFirstLetterIsOnTheName)
{
	EXPECT_EQ(DefinitionLineAt(
		wxT("Function Handler() Public\n")
		wxT("  $Helper();\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n")
		wxT("\n")
		wxT("Procedure Helper()\n")
		wxT("EndProcedure\n")), 6u);
}

// Nowhere to go is an answer: a name the text does not declare, and with no module nothing above it does either.
TEST(DefinitionAtCaret, ANameNothingDeclaresGoesNowhere)
{
	EXPECT_EQ(DefinitionLineAt(
		wxT("Function Handler() Public\n")
		wxT("  Miss$ing();\n")
		wxT("  Return 1;\n")
		wxT("EndFunction\n")), 0u);
}

// Only a procedure or a function is declared where a person can be sent: a variable is not looked for.
TEST(DefinitionAtCaret, AVariableGoesNowhere)
{
	EXPECT_EQ(DefinitionLineAt(
		wxT("Function Handler() Public\n")
		wxT("  var total;\n")
		wxT("  total = 1;\n")
		wxT("  Return to$tal;\n")
		wxT("EndFunction\n")), 0u);
}

// ===========================================================================
// The query outline — what the compiler understood about a query it read
// ===========================================================================

TEST(ScriptQueryOutline, AQueryReportsItsBindingAndItsColumns)
{
	const std::vector<ibQueryOutline> queries = ibOutlineScriptQueries(
		wxT("Function Handler() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  q = from r in rows select { A = r.A };\n")
		wxT("  Return q;\n")
		wxT("EndFunction\n"));

	ASSERT_EQ(queries.size(), 1u);
	EXPECT_FALSE(queries[0].m_isRestrict);
	ASSERT_EQ(queries[0].m_bindings.size(), 1u);
	EXPECT_EQ(queries[0].m_bindings[0].m_name, wxT("r"));
	EXPECT_EQ(queries[0].m_bindings[0].m_origin, wxT("from"));
	ASSERT_EQ(queries[0].m_columns.size(), 1u);
	EXPECT_EQ(queries[0].m_columns[0], wxT("A"));
}

// Several ordering keys are still ONE ordering, so the outline says "it orders"
// once — the shape a reader asks about, not the number of KEEP instructions
// underneath it.
TEST(ScriptQueryOutline, AMultiKeyOrderByIsReportedAsAnOrdering)
{
	const std::vector<ibQueryOutline> queries = ibOutlineScriptQueries(
		wxT("Function Handler() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  q = from r in rows orderby r.A, r.B descending select { A = r.A };\n")
		wxT("  Return q;\n")
		wxT("EndFunction\n"));

	ASSERT_EQ(queries.size(), 1u);
	EXPECT_TRUE(queries[0].m_orders);
	// `descending` is the key's it follows.
	EXPECT_EQ(queries[0].m_orderKeysDescending, (std::vector<bool>{ false, true }));
}

// Each key its own way, the middle one included: the outline says which way EACH
// key runs, because one flag for the query could only have said one of them.
TEST(ScriptQueryOutline, EachOrderingKeyReportsItsOwnWay)
{
	const std::vector<ibQueryOutline> queries = ibOutlineScriptQueries(
		wxT("Function Handler() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  q = from r in rows orderby r.A, r.B descending, r.C select { A = r.A };\n")
		wxT("  Return q;\n")
		wxT("EndFunction\n"));

	ASSERT_EQ(queries.size(), 1u);
	EXPECT_TRUE(queries[0].m_orders);
	EXPECT_EQ(queries[0].m_orderKeysDescending, (std::vector<bool>{ false, true, false }));
}

// The text a query was read from is HANDED BACK rather than regenerated — the
// two positions bracket the stretch the compiler actually read, and that is what
// makes editing a query and re-reading its shape one loop instead of two
// representations to keep in step.
TEST(ScriptQueryOutline, AQueryCarriesTheTextItWasReadFrom)
{
	const std::vector<ibQueryOutline> queries = ibOutlineScriptQueries(
		wxT("Function Handler() Public\n")
		wxT("  var rows; var q;\n")
		wxT("  rows = New Array;\n")
		wxT("  q = from r in rows where r.A > 1 select { A = r.A };\n")
		wxT("  Return q;\n")
		wxT("EndFunction\n"));

	ASSERT_EQ(queries.size(), 1u);
	EXPECT_LT(queries[0].m_textFrom, queries[0].m_textTo);
	EXPECT_TRUE(queries[0].m_text.StartsWith(wxT("from r in rows")));   // its own first word — not the `=` before it

	// …and a restriction's, from its `restrict` (it began at the `=` it is assigned by, 2026-12-17).
	const std::vector<ibQueryOutline> restricts = ibOutlineScriptQueries(
		wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
		wxT("  Source = restrict s in Source where s.Code = \"13\";\n")
		wxT("  Allowed = True;\n")
		wxT("EndProcedure\n"));
	ASSERT_EQ(restricts.size(), 1u);
	EXPECT_TRUE(restricts[0].m_text.StartsWith(wxT("restrict s in Source"))) << restricts[0].m_text.ToStdString();
}
