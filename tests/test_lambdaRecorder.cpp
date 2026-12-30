// L4-2 — lambda expression recorder tests (compiler/lambdaQueryAST.{h,cpp}).
//
// "lambda body -> compiled instructions -> L4 query AST": the snippet is wrapped
// in a real one-parameter lambda, compiled, and the recorder is pointed at the
// lambda's own entry — no metadata, no database. It used to be a LEXEME read
// with no compiler run at all; lambdaRecordFix.h says why that reader is gone.
//
// Two families: (1) the translatable subset produces the expected ibQueryAstExpr
// shape (both CES and VES spellings); (2) anything outside the subset returns null
// (the conservative bail-out — a false "translatable" would mean wrong rows).

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/compiler/compileCode.h"
#include "backend/compiler/lambdaQueryAST.h"
#include "core/query/queryAST.h"

#include "lambdaRecordFix.h"

namespace {

// ⚠ THE SPELLINGS BELOW ARE THE LANGUAGE'S, each dialect its own: CES compares with `==` / `!=` and
// joins with `&&` / `||` / `!`, VES with `=` / `<>` and the words And / Or / Not, and each refuses the
// other's by name (2026-11-19). That is not a detail of style. The reader these tests were first written
// for had a grammar of its OWN, WIDER than the language, so it accepted operators the compiler did not
// have; recording a predicate the program does not contain is exactly why it was replaced
// (compileCode.cpp, at the recorder callsite), and compiling the bodies for real holds them to the language.
std::shared_ptr<ibQueryAstExpr> Record(const ibString& body, const ibString& rowParam = wxT("x"),
	const ibString& outerNames = wxEmptyString)
{
	return ibTestRecordLambda(body, rowParam, outerNames);
}

class LambdaRecorderCES : public ::testing::Test {
protected:
	ibTestCodeStyle m_style{ CODE_CES };
};
class LambdaRecorderVES : public ::testing::Test {
protected:
	ibTestCodeStyle m_style{ CODE_VES };
};

} // namespace

// ===========================================================================
// Translatable subset — CES spelling
// ===========================================================================

TEST_F(LambdaRecorderCES, MemberCompareLiteral)
{
	auto e = Record(wxT("{ return x.Price > 100; }"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(e->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(e->m_cmp, ibQueryCompareOp::Gt);
	ASSERT_EQ(e->m_lhs->m_kind, ibQueryAstExprKind::Column);
	ASSERT_EQ(e->m_lhs->m_path.size(), 1u);
	EXPECT_EQ(e->m_lhs->m_path[0], wxT("Price"));
	EXPECT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Literal);
}

TEST_F(LambdaRecorderCES, DotWalkChain_DropsParamSegment)
{
	auto e = Record(wxT("{ return x.Producer.Region.Name == \"South\"; }"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(e->m_cmp, ibQueryCompareOp::Eq);
	ASSERT_EQ(e->m_lhs->m_path.size(), 3u);
	EXPECT_EQ(e->m_lhs->m_path[0], wxT("Producer"));
	EXPECT_EQ(e->m_lhs->m_path[2], wxT("Name"));
}

TEST_F(LambdaRecorderCES, CapturedIdentifierBecomesParam)
{
	// `minPrice` has to EXIST to be captured — the compiler refuses a body that reads a name nothing
	// declared, so a test about capturing that declares nothing tests the refusal instead.
	auto e = Record(wxT("{ return x.Price > minPrice; }"), wxT("x"), wxT("minPrice"));
	ASSERT_TRUE(e != nullptr);
	ASSERT_TRUE(e->m_rhs != nullptr);
	ASSERT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Param);
	EXPECT_EQ(e->m_rhs->m_paramName, wxT("minPrice"));
}

TEST_F(LambdaRecorderCES, BooleanLogic_PairedOperators)
{
	// CES joins conditions with C's `&&` / `||` and compares with `==` / `!=` - each a pair of
	// characters the lexer reads as one operator; the words And / Or / Not are the VES spelling.
	auto e = Record(wxT("{ return x.Price >= 10 && (x.Kind != 3 || x.Posted); }"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(e->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_FALSE(e->m_isOr);                                  // top = AND
	EXPECT_EQ(e->m_lhs->m_cmp, ibQueryCompareOp::Ge);         // '>' '=' paired
	ASSERT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Logical); // ( ... Or ... )
	EXPECT_TRUE(e->m_rhs->m_isOr);
	EXPECT_EQ(e->m_rhs->m_lhs->m_cmp, ibQueryCompareOp::Ne);  // '!' '=' paired
	EXPECT_EQ(e->m_rhs->m_rhs->m_kind, ibQueryAstExprKind::Column);  // bare truthy member
}

TEST_F(LambdaRecorderCES, ArithmeticPrecedence)
{
	auto e = Record(wxT("{ return x.Price * x.Qty - 5 > 100; }"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(e->m_kind, ibQueryAstExprKind::Compare);
	ASSERT_EQ(e->m_lhs->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(e->m_lhs->m_arith, ibQueryArithOp::Sub);        // (P*Q) - 5
	EXPECT_EQ(e->m_lhs->m_lhs->m_arith, ibQueryArithOp::Mul);
}

// ⭐ UNARY `!` / `Not` IS TIGHTER THAN And / Or AND LOOSER THAN A COMPARISON — decided 2026-09-17, the
// third of the three readings this test used to pin as an open question:
//   until then        `!a And b` -> NOT (a AND b)   · `Not x = 5` -> NOT (x = 5)
//   the table's 50    `!a And b` -> (NOT a) AND b   · `Not x = 5` -> (NOT x) = 5   ← would break
//                                                     the ordinary `If Not x = 5 Then`
//   decided           `!a And b` -> (NOT a) AND b   · `Not x = 5` -> NOT (x = 5)
// — the way the query language already reads NOT (queryParser.cpp).
TEST_F(LambdaRecorderCES, UnaryNotBindsTighterThanAnd)
{
	auto e = Record(wxT("{ return !x.Posted && x.Delta >= -5; }"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(ibDescribeQueryAst(e).ToStdString(), "(NOT Posted AND (Delta >= -5))");
}

TEST_F(LambdaRecorderCES, UnaryNotTakesTheWholeComparison)
{
	auto e = Record(wxT("{ return !x.Delta == 5 || x.Posted; }"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(ibDescribeQueryAst(e).ToStdString(), "(NOT (Delta = 5) OR Posted)");
}

// ===========================================================================
// Translatable subset — VES spelling
// ===========================================================================

TEST_F(LambdaRecorderVES, KeywordLogic_SingleEquals_EndFunction)
{
	auto e = Record(wxT("Return x.Price = 100 Or Not x.Posted; EndFunction"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(e->m_kind, ibQueryAstExprKind::Logical);
	EXPECT_TRUE(e->m_isOr);
	EXPECT_EQ(e->m_lhs->m_cmp, ibQueryCompareOp::Eq);
	EXPECT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Not);
}

TEST_F(LambdaRecorderVES, DiamondNotEqual)
{
	auto e = Record(wxT("Return x.Kind <> 3;"));
	ASSERT_TRUE(e != nullptr);
	EXPECT_EQ(e->m_cmp, ibQueryCompareOp::Ne);
}

// ===========================================================================
// Bail-out — anything outside the subset must return null
// ===========================================================================

TEST_F(LambdaRecorderCES, Bail_MethodCallOnChain)
{
	EXPECT_TRUE(Record(wxT("{ return x.Name.Trim() == \"a\"; }")) == nullptr);
}

// ⭐ A MEMBER OF A CAPTURED VALUE IS ONE PARAMETER, read off the value at the capture's address when the query is
// folded (valueQueryable.cpp, CollectCaptured) — as `SessionParameters.Company` is in a role's restriction. It was
// refused, and a role written as the guides write it read nothing (2026-12-17).
TEST_F(LambdaRecorderCES, ACapturedValuesMemberIsOneParameter)
{
	auto e = Record(wxT("{ return x.Price > settings.Min; }"), wxT("x"), wxT("settings"));
	ASSERT_TRUE(e != nullptr);
	ASSERT_TRUE(e->m_rhs != nullptr);
	ASSERT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Param);
	EXPECT_EQ(e->m_rhs->m_paramName, wxT("settings.Min"));
	ASSERT_EQ(e->m_rhs->m_path.size(), 1u);
	EXPECT_EQ(e->m_rhs->m_path[0], wxT("Min"));
	EXPECT_GT(e->m_rhs->m_capturedFrame, 0) << "a chain of members is read at its address, never by its name";
}

TEST_F(LambdaRecorderCES, Bail_BareRowParam)
{
	EXPECT_TRUE(Record(wxT("{ return x; }")) == nullptr);
}

// ⭐⭐ THE INSTRUCTION READER IS STRONGER HERE, AND THIS TEST SAYS HOW STRONG. The lexeme reader
// refused any body that was more than one `return`, because a second statement was a shape it could
// not see through. The instruction reader does not read shapes, it follows the RETURN's slot back
// through the def-use chain — so `t` is not an obstacle, it is a value it can look up.
//
// 🛑 AND THE DIFFERENCE MATTERS FOR CORRECTNESS, not tidiness. `t` is a LOCAL of the lambda, not a
// captured outer, so recording it as a Param would hand the pushdown a name to resolve at runtime
// out of the captured frames (valueQueryable.cpp, ResolveCapturedByName) — a name that is not
// there. The only right answers are the folded literal or a refusal; a Param is wrong rows.
TEST_F(LambdaRecorderCES, ALocalComputedBeforeTheReturnIsNotMistakenForACapture)
{
	auto e = Record(wxT("{ var t = 1; return x.Price > t; }"));
	if (e == nullptr)
		return;   // refusing is the other acceptable answer — see above

	ASSERT_TRUE(e->m_rhs != nullptr);
	EXPECT_EQ(e->m_rhs->m_kind, ibQueryAstExprKind::Literal)
		<< "a local of the lambda was recorded as `" << e->m_rhs->m_paramName.ToStdString()
		<< "`, which the pushdown would look for among the CAPTURED values, where it is not";
}

// 🛑 WHAT THE READER DOES NOT KNOW IS REFUSED, NEVER STEPPED OVER (2026-12-30): a choice read by its last answer let a role's
// restriction give the rows it forbids. A choice and a sign are the query's own CASE and minus; any other jump, a second
// return, a write to a value from outside is answered in memory.
TEST_F(LambdaRecorderCES, AChoiceIsACaseAndASignIsASubtraction)
{
	auto e = Record(wxT("{ return -x.Qty < -10; }"));
	ASSERT_TRUE(e != nullptr);
	ASSERT_EQ(e->m_lhs->m_kind, ibQueryAstExprKind::Arith);
	EXPECT_EQ(e->m_lhs->m_arith, ibQueryArithOp::Sub);
	EXPECT_EQ(e->m_lhs->m_rhs->m_kind, ibQueryAstExprKind::Column);

	e = Record(wxT("{ return ?(x.Qty > 10, x.Price, 0) > 100 && x.Code == \"A\"; }"));
	ASSERT_TRUE(e != nullptr);
	ASSERT_EQ(e->m_kind, ibQueryAstExprKind::Logical);
	const ibQueryAstExprPtr choice = e->m_lhs->m_lhs;
	ASSERT_EQ(choice->m_kind, ibQueryAstExprKind::Case);
	ASSERT_EQ(choice->m_cases.size(), 1u);
	EXPECT_EQ(choice->m_cases.front().first->m_kind, ibQueryAstExprKind::Compare);
	EXPECT_EQ(choice->m_cases.front().second->m_kind, ibQueryAstExprKind::Column);
	ASSERT_TRUE(choice->m_else != nullptr);
	EXPECT_EQ(choice->m_else->m_kind, ibQueryAstExprKind::Literal);
	EXPECT_TRUE(Record(wxT("{ return ?(x.Qty > 10, ?(x.Qty > 20, 1, 2), 3) == 2 || x.Qty == 1; }")) != nullptr);
}

TEST_F(LambdaRecorderCES, ABodyThatBranchesOrWritesOutsideIsNoQuery)
{
	EXPECT_TRUE(Record(wxT("{ if (x.Qty > 10) { return true; } return false; }")) == nullptr);
	EXPECT_TRUE(Record(wxT("{ var t = false; if (x.Qty > 10) { t = true; } return t; }")) == nullptr);
	EXPECT_TRUE(Record(wxT("{ limit = limit + 1; return x.Qty > 10; }"), wxT("x"), wxT("limit")) == nullptr);
}

TEST_F(LambdaRecorderCES, Bail_NoReturn)
{
	EXPECT_TRUE(Record(wxT("{ x.Price > 100; }")) == nullptr);
}

// ⚠ WHERE THIS RULE NOW LIVES, AND THAT IT IS LOOSER THAN IT WAS. `<` and `=` written apart used to
// be refused: the lexeme reader paired operators by ADJACENCY IN THE TEXT, so a space between them
// meant two operators and no comparison. The compiler pairs them on the LEXEM SEQUENCE, where a
// space is nothing at all — so `x.Price < = 100` compiles, and compiles as `<=`.
//
// Recorded rather than asserted away, because it is the COMPILER's reading and not the recorder's
// to tighten: the place to change it, if it should be changed, is where delimiter pairs are formed
// (translateCode.cpp), and that would be a change to the language for everyone.
TEST_F(LambdaRecorderCES, ASpacedOperatorPairIsFusedByTheCompiler)
{
	auto e = Record(wxT("{ return x.Price < = 100; }"));
	ASSERT_TRUE(e != nullptr) << "the compiler no longer fuses `< =`; this test records that it did";
	EXPECT_EQ(e->m_cmp, ibQueryCompareOp::Le);
}

TEST_F(LambdaRecorderCES, Bail_FunctionCall)
{
	EXPECT_TRUE(Record(wxT("{ return Round(x.Price) > 100; }")) == nullptr);
}

TEST_F(LambdaRecorderCES, Bail_EmptySpan)
{
	EXPECT_TRUE(Record(wxT("")) == nullptr);
}
