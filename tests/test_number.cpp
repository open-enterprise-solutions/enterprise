// =============================================================================
// OES Enterprise — ibNumber tests
//
// Tests the lazy-grow exact-decimal ibNumber class from
// src/engine/backend/number.h. Covers layout, parser, ToString round-trips,
// arithmetic, comparisons across tiers, rounding/truncation, conversions,
// math compat (Pow/Sqrt/Abs/IsSign), buffer (Get/SetBuffer) round-trips,
// 128-bit raw integer round-trips, and stream operators.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include "core/fnumber.h"
#include "core/fstring.h"   // ibString — what FromString reads

#include <climits>
#include <sstream>
#include <string>

// ===========================================================================
// Layout
// ===========================================================================

TEST(NumberLayout, SizeofIs8) {
    EXPECT_EQ(sizeof(ibNumber), 8u);
}

TEST(NumberLayout, AlignofIs8) {
    EXPECT_EQ(alignof(ibNumber), 8u);
}

// All-zero bits are the number 0 — what lets ibValue keep a number in its union.
TEST(NumberLayout, ZeroBitsAreZero) {
    alignas(ibNumber) unsigned char word[sizeof(ibNumber)] = {};
    const ibNumber& zero = *reinterpret_cast<const ibNumber*>(word);
    EXPECT_TRUE(zero.IsZero());
    EXPECT_EQ(zero.ToString(), wxT("0"));
}

// ===========================================================================
// The heap tier is shared — a copy is one more owner, a write gets its own
// ===========================================================================

TEST(NumberShared, WriteToACopyLeavesTheOriginal) {
    const ibNumber original(ibString(wxT("765.3456754567765443343")));   // 22 digits → heap
    ibNumber copy(original);
    copy += ibNumber(1);
    EXPECT_EQ(original.ToString(), wxT("765.3456754567765443343"));
    EXPECT_EQ(copy.ToString(), wxT("766.3456754567765443343"));

    ibNumber assigned;
    assigned = original;
    assigned = ibNumber(0);                                              // back to immediate
    EXPECT_EQ(original.ToString(), wxT("765.3456754567765443343"));
}

TEST(NumberShared, ItselfOnBothSides) {
    ibNumber n(ibString(wxT("765.3456754567765443343")));
    n = n;
    n += n;
    EXPECT_EQ(n.ToString(), wxT("1530.6913509135530886686"));
}

// The heap tier is one block from the pool, with room for a few limbs more than asked (fnumber.cpp, SharedBig): a
// number held alone is written in place while its limbs fit, and takes a larger block when they do not — up and back.
TEST(NumberShared, AWriteThatOutgrowsTheBlockTakesALargerOne) {
    ibNumber n(ibString(wxT("1000000000000000")));   // 10^15 — past the immediate tier
    ASSERT_TRUE(n.IsHeap());
    std::string expected = "1000000000000000";
    for (int i = 0; i < 40; ++i) {
        n *= ibNumber(1000000000);
        expected += "000000000";
    }
    EXPECT_EQ(n.ToString(), ibString::FromUTF8(expected.c_str()));
    for (int i = 0; i < 40; ++i)
        n /= ibNumber(1000000000);
    EXPECT_EQ(n.ToString(), wxT("1000000000000000"));
}

// A result of zero keeps the block it is held in (no free and make on a sum that passes through zero), and reads as the
// zero it is: not negative, no digits — and grows from there again.
TEST(NumberShared, AZeroKeptInItsBlockIsZero) {
    ibNumber n(ibString(wxT("-765.3456754567765443343")));
    n -= ibNumber(ibString(wxT("-765.3456754567765443343")));
    EXPECT_TRUE(n.IsZero());
    EXPECT_FALSE(n.IsSign());
    EXPECT_EQ(n.ToString(), wxT("0"));
    EXPECT_EQ(n, ibNumber(0));
    n += ibNumber(ibString(wxT("12345678901234567890")));
    EXPECT_EQ(n.ToString(), wxT("12345678901234567890"));
}

// A number past the pool's largest block (4096 bytes — a thousand limbs) is made by the CRT instead, and shared and
// written all the same.
TEST(NumberShared, ANumberPastThePoolsLargestBlock) {
    const std::string digits(10000, '7');                // ~1040 limbs
    const ibNumber original(ibString::FromUTF8(digits.c_str()));
    ibNumber copy(original);
    copy += ibNumber(1);
    EXPECT_EQ(original.ToString(), ibString::FromUTF8(digits.c_str()));
    EXPECT_EQ(copy.ToString(), ibString::FromUTF8((std::string(9999, '7') + "8").c_str()));
}

// A class id is an integer wider than the immediate tier — a heap number, read back where it lies (ToUnsigned64), as
// the bytecode's pool and the reference type of a cell read it.
TEST(NumberShared, AClassIdReadsBackWhereItLies) {
    const unsigned long long clsid = 0x17000000000ABCDEULL;
    const ibNumber n(clsid);
    ASSERT_TRUE(n.IsHeap());
    const ibNumber held(n);
    unsigned long long out = 0;
    EXPECT_EQ(held.ToInt(out), 0);
    EXPECT_EQ(out, clsid);
    EXPECT_EQ(ibNumber(static_cast<long long>(INT64_MIN)).ToInt(out), 1) << "negative: no unsigned value";
}

// ===========================================================================
// Constructors and immediate/heap split
// ===========================================================================

TEST(NumberCtor, DefaultIsZero) {
    ibNumber z;
    EXPECT_TRUE(z.IsZero());
    EXPECT_FALSE(z.IsHeap());
}

TEST(NumberCtor, IntPositiveImmediate) {
    ibNumber n(456);
    EXPECT_FALSE(n.IsHeap());
    EXPECT_EQ(n.ToString(), wxT("456"));
}

TEST(NumberCtor, IntNegative) {
    ibNumber n(-1234567);
    EXPECT_EQ(n.ToString(), wxT("-1234567"));
    EXPECT_TRUE(n.IsSign());
}

TEST(NumberCtor, UnsignedIntMax) {
    ibNumber n(static_cast<unsigned int>(4294967295u));
    EXPECT_EQ(n.ToString(), wxT("4294967295"));
}

TEST(NumberCtor, Int64Min) {
    ibNumber n(static_cast<int64_t>(INT64_MIN));
    EXPECT_EQ(n.ToString(), wxT("-9223372036854775808"));
    EXPECT_TRUE(n.IsHeap());
}

TEST(NumberCtor, Int64Max) {
    ibNumber n(static_cast<int64_t>(INT64_MAX));
    EXPECT_EQ(n.ToString(), wxT("9223372036854775807"));
    EXPECT_TRUE(n.IsHeap());
}

TEST(NumberCtor, Uint64Max) {
    ibNumber n(static_cast<uint64_t>(0xFFFFFFFFFFFFFFFFULL));
    EXPECT_EQ(n.ToString(), wxT("18446744073709551615"));
}

TEST(NumberCtor, ImmediateBoundaries) {
    const int64_t kImmMax = (1LL << 46) - 1;
    const int64_t kImmMin = -(1LL << 46);
    EXPECT_FALSE(ibNumber(kImmMax).IsHeap());
    EXPECT_FALSE(ibNumber(kImmMin).IsHeap());

    ibNumber overflowed(kImmMax + 1);
    EXPECT_TRUE(overflowed.IsHeap());
    EXPECT_EQ(overflowed.ToString(), wxT("70368744177664"));
}

// ===========================================================================
// Parser edge cases
// ===========================================================================

TEST(NumberParser, EmptyStringFails) {
    ibNumber n;
    EXPECT_FALSE(n.FromString(wxEmptyString));
    EXPECT_TRUE(n.IsZero());
}

TEST(NumberParser, MinusOnlyFails) {
    ibNumber n;
    EXPECT_FALSE(n.FromString(ibString(wxT("-"))));
}

TEST(NumberParser, DotOnlyFails) {
    ibNumber n;
    EXPECT_FALSE(n.FromString(ibString(wxT("."))));
}

TEST(NumberParser, GarbageFails) {
    ibNumber n;
    EXPECT_FALSE(n.FromString(ibString(wxT("abc"))));
}

TEST(NumberParser, PlusPrefixOk) {
    ibNumber n;
    EXPECT_TRUE(n.FromString(ibString(wxT("+5"))));
    EXPECT_EQ(n, ibNumber(5));
}

TEST(NumberParser, WhitespaceTolerated) {
    ibNumber n;
    EXPECT_TRUE(n.FromString(ibString(wxT("  42 "))));
    EXPECT_EQ(n, ibNumber(42));
}

TEST(NumberParser, ScientificPositive) {
    ibNumber a(ibString(wxT("1.5e2")));
    EXPECT_EQ(a, ibNumber(150));
}

TEST(NumberParser, ScientificNegativeExp) {
    ibNumber b(ibString(wxT("1.5e-2")));
    EXPECT_EQ(b, ibNumber(ibString(wxT("0.015"))));
}

TEST(NumberParser, GarbageTailStopsAtDigits) {
    ibNumber n;
    EXPECT_TRUE(n.FromString(ibString(wxT("12x"))));
    EXPECT_EQ(n, ibNumber(12));
}

// A DIGIT GROUP'S SPACE IS THE NUMBER'S — a plain one, a no-break one (a number's presentation), a narrow one — between
// a digit and three more, before the point; any other space ends the number where it stands.
TEST(NumberParser, DigitGroupsReadBack) {
    ibNumber n;
    size_t length = 0;
    const ibString plain(wxT("-1 234 567.891"));
    ASSERT_TRUE(n.FromString(plain, length));
    EXPECT_EQ(n, ibNumber(ibString(wxT("-1234567.891"))));
    EXPECT_EQ(length, plain.length());

    ibString noBreak(wxT("450"));
    noBreak.append(1, static_cast<ibChar>(0x00A0)).append(wxT("000.00"));
    ASSERT_TRUE(n.FromString(noBreak, length));
    EXPECT_EQ(n, ibNumber(450000));
    EXPECT_EQ(length, noBreak.length());

    ibString narrow(wxT("12"));
    narrow.append(1, static_cast<ibChar>(0x202F)).append(wxT("500"));
    ASSERT_TRUE(n.FromString(narrow, length));
    EXPECT_EQ(n, ibNumber(12500));

    for (const wxChar* text : { wxT("1 2"), wxT("12 3456"), wxT("1 23"), wxT("1.234 567") }) {
        ASSERT_TRUE(n.FromString(ibString(text), length)) << text;
        EXPECT_LT(length, ibString(text).length()) << text << ": the space ends the number";
    }
}

// ===========================================================================
// ToString / round-trip
// ===========================================================================

TEST(NumberToString, Zero) {
    EXPECT_EQ(ibNumber(0).ToString(), wxT("0"));
}

TEST(NumberToString, SmallFraction) {
    EXPECT_EQ(ibNumber(ibString(wxT("0.01"))).ToString(), wxT("0.01"));
}

TEST(NumberToString, NegativeFraction) {
    EXPECT_EQ(ibNumber(ibString(wxT("-0.0001"))).ToString(), wxT("-0.0001"));
}

TEST(NumberToString, TenToEighteen) {
    ibNumber n(ibString(wxT("1000000000000000000")));
    EXPECT_EQ(n.ToString(), wxT("1000000000000000000"));
}

TEST(NumberToString, HeapTier22Digits) {
    const ibString s = wxT("765.3456754567765443343");
    ibNumber n(s);
    EXPECT_TRUE(n.IsHeap());
    EXPECT_EQ(n.ToString(), s);
}

TEST(NumberToString, TwoHundredDigitsRoundTrip) {
    ibString s; s.reserve(202);
    for (int i = 0; i < 100; ++i) s += wxChar(wxT('1') + (i % 9));
    s += wxT('.');
    for (int i = 0; i < 100; ++i) s += wxChar(wxT('0') + ((i + 3) % 10));
    ibNumber n(s);
    EXPECT_TRUE(n.IsHeap());
    EXPECT_EQ(n.ToString(), s);
}

TEST(NumberToString, NegZeroCanonical) {
    ibNumber n(ibString(wxT("-0")));
    EXPECT_EQ(n.ToString(), wxT("0"));
    EXPECT_FALSE(n.IsSign());
}

TEST(NumberToString, LeadingZerosDropped) {
    ibNumber n(ibString(wxT("00123")));
    EXPECT_EQ(n.ToString(), wxT("123"));
}

// ===========================================================================
// Arithmetic
// ===========================================================================

TEST(NumberArith, ExactDecimalAdd) {
    ibNumber a(ibString(wxT("0.1")));
    ibNumber b(ibString(wxT("0.2")));
    EXPECT_EQ(a + b, ibNumber(ibString(wxT("0.3"))));
}

TEST(NumberArith, ZeroAdd) {
    EXPECT_TRUE((ibNumber(0) + ibNumber(0)).IsZero());
    EXPECT_TRUE((ibNumber(0) - ibNumber(0)).IsZero());
    EXPECT_TRUE((ibNumber(0) * ibNumber(0)).IsZero());
}

TEST(NumberArith, MulSignRules) {
    EXPECT_EQ(ibNumber(-3) * ibNumber(-4), ibNumber(12));
    EXPECT_EQ(ibNumber(-3) * ibNumber(4),  ibNumber(-12));
    EXPECT_EQ(ibNumber(3)  * ibNumber(-4), ibNumber(-12));
    EXPECT_TRUE((ibNumber(0) * ibNumber(-7)).IsZero());
}

TEST(NumberArith, CarryAcrossLimb) {
    // 2^32-1 + 1 = 2^32 — exercises carry from limb 0 into limb 1
    ibNumber a(ibString(wxT("4294967295")));
    EXPECT_EQ(a + ibNumber(1), ibNumber(ibString(wxT("4294967296"))));
}

TEST(NumberArith, MultiLimbAdd) {
    // 2^64 + 2^64 = 2 * 2^64 — multi-limb carry
    ibNumber a(ibString(wxT("18446744073709551616")));
    EXPECT_EQ(a + a, ibNumber(ibString(wxT("36893488147419103232"))));
}

TEST(NumberArith, BigSelfSubIsZero) {
    ibNumber a(ibString(wxT("123456789012345")));
    EXPECT_TRUE((a - a).IsZero());
}

TEST(NumberArith, ExactProduct) {
    EXPECT_EQ(ibNumber(ibString(wxT("12.5"))) * ibNumber(8), ibNumber(100));
}

TEST(NumberArith, OneThirdHasManyDigits) {
    ibNumber c = ibNumber(1) / ibNumber(3);
    EXPECT_TRUE(c.ToString().StartsWith(wxT("0.3333333333")));
}

// --- the DIVISION RULE: dividend's digits + kDivExtraDigits, last digit rounded, trailing zeros
// --- trimmed, kMaxDivFracDigits as the stop for a chain. An endless fraction has to be stopped
// --- SOMEWHERE, and where it stops must not depend on how the operands happen to be written.

TEST(NumberDivision, IntegerOperandsGetTheFixedRoom) {
    // 0 fractional digits in -> exactly kDivExtraDigits out.
    const ibNumber c = ibNumber(1) / ibNumber(3);
    const ibString text = c.ToString();
    ASSERT_TRUE(text.StartsWith(wxT("0.")));
    EXPECT_EQ(text.length() - 2, static_cast<size_t>(ibNumber::kDivExtraDigits));
}

TEST(NumberDivision, RoomIsAddedToTheDividendsOwnLength) {
    // A dividend carrying 4 fractional digits keeps them and gains the room on top.
    const ibNumber c = ibNumber(ibString(wxT("0.1234"))) / ibNumber(3);
    const ibString text = c.ToString();
    ASSERT_TRUE(text.StartsWith(wxT("0.")));
    EXPECT_EQ(text.length() - 2, static_cast<size_t>(4 + ibNumber::kDivExtraDigits));
}

TEST(NumberDivision, LastDigitIsRoundedNotTruncated) {
    // 2/3 = 0.666…67, never 0.666…66 — truncation biases every proportion downwards.
    const ibString text = (ibNumber(2) / ibNumber(3)).ToString();
    EXPECT_TRUE(text.EndsWith(wxT("7")));
}

TEST(NumberDivision, ExactQuotientKeepsNoTrailingZeros) {
    // 1/8 is 0.125 — not 0.125 followed by however many zeros the rule asked for. The next division
    // measures ITS room from this length, so the zeros would compound.
    EXPECT_EQ((ibNumber(1) / ibNumber(8)).ToString(), ibString(wxT("0.125")));
}

TEST(NumberDivision, EqualOperandsWrittenDifferentlyDivideEqually) {
    // 0.10 and 0.1000000 are one number in two spellings: measured on the written form they would
    // produce quotients of different length, which are then not equal to each other.
    const ibNumber a = ibNumber(ibString(wxT("0.10")))      / ibNumber(3);
    const ibNumber b = ibNumber(ibString(wxT("0.1000000"))) / ibNumber(3);
    EXPECT_EQ(a, b);
    EXPECT_EQ(a.ToString(), b.ToString());
}

TEST(NumberDivision, DivisorLengthDoesNotChangeTheQuotientsLength) {
    // The room is the DIVIDEND's, so a long divisor must not shorten (or lengthen) the answer.
    const ibString viaShort = (ibNumber(1) / ibNumber(ibString(wxT("3")))).ToString();
    const ibString viaLong  = (ibNumber(1) / ibNumber(ibString(wxT("3.0000000000")))).ToString();
    EXPECT_EQ(viaShort.length(), viaLong.length());
}

TEST(NumberDivision, ChainStopsAtTheCeiling) {
    // Each division adds its room; the ceiling is what keeps a chain from climbing forever. It never
    // shortens the input — only declines to invent more digits.
    ibNumber v(1);
    for (int i = 0; i < 40; ++i)
        v = v / ibNumber(3);
    const ibString text = v.ToString();
    const size_t point = text.Find(wxT('.'));
    ASSERT_NE(point, ibString::npos);
    EXPECT_LE(text.length() - point - 1, static_cast<size_t>(ibNumber::kMaxDivFracDigits));
}

TEST(NumberDivision, TheImmediateRoadAnswersAsTheGeneralOne) {
    // Two immediate operands are divided on the stack (operator/=); the same dividend written with zeros
    // enough to live on the heap takes the general road. Both must give the same number in the same
    // spelling — the room, the rounding, the sign, the zeros dropped. The text compare catches a quotient
    // that is equal in value but carries another length, which the next division would measure.
    const wxChar* const cases[][2] = {
        { wxT("1000000"), wxT("7") },          { wxT("2"), wxT("3") },            { wxT("-2"), wxT("3") },
        { wxT("1"), wxT("-8") },               { wxT("0.1234"), wxT("3") },       { wxT("123.45"), wxT("0.07") },
        { wxT("70368744177663"), wxT("3") },   { wxT("1"), wxT("70368744177663") },
        { wxT("5000"), wxT("3") },             { wxT("0.000001"), wxT("7") },     { wxT("99.99"), wxT("33.33") },
        { wxT("-70368744177663"), wxT("-0.0000007") },                            { wxT("1"), wxT("0.0000000001234") },
    };
    const ibString zeros = wxT("000000000000000000000000");   // 24: the mantissa leaves the immediate tier
    for (const auto& c : cases) {
        const ibString written(c[0]);
        const ibNumber a(written), b{ ibString(c[1]) };
        const ibNumber aOnTheHeap(written.Contains(wxT(".")) ? written + zeros : written + wxT(".") + zeros);
        ASSERT_EQ(a, aOnTheHeap);
        const ibNumber viaStack = a / b;
        const ibNumber viaHeap  = aOnTheHeap / b;
        EXPECT_EQ(viaStack, viaHeap) << c[0] << " / " << c[1];
        EXPECT_EQ(viaStack.ToString(), viaHeap.ToString()) << c[0] << " / " << c[1];
    }
}

TEST(NumberDivision, QuotientAndRemainderReconstructTheDividend) {
    // What a division drops is the REMAINDER, and `%` returns it exactly — the pair still adds up.
    const ibNumber a(17), b(5);
    EXPECT_EQ((a / b).Trunc() * b + (a % b), a);
}

TEST(NumberDivision, AQuotientLimbGuessedOneTooLargeIsCorrected) {
    // 2^96 / (2^64 + 1): the quotient limb estimated from the top two limbs is one too large, and the
    // long division has to add the divisor back — its rare branch, found by running the division
    // against the base-2 one it replaced.
    const ibNumber a(ibString(wxT("79228162514264337593543950336")));
    const ibNumber b(ibString(wxT("18446744073709551617")));
    EXPECT_EQ(a % b, ibNumber(ibString(wxT("18446744069414584321"))));
    EXPECT_EQ((a / b).Trunc(), ibNumber(ibString(wxT("4294967295"))));
    EXPECT_EQ((a / b).Trunc() * b + (a % b), a);
}

TEST(NumberArith, DivByZeroThrows) {
    EXPECT_THROW({ ibNumber c = ibNumber(5) / ibNumber(0); (void)c; },
                 std::runtime_error);
}

TEST(NumberArith, Modulo) {
    EXPECT_EQ(ibNumber(10) % ibNumber(3),  ibNumber(1));
    EXPECT_EQ(ibNumber(-10) % ibNumber(3), ibNumber(-1));
}

TEST(NumberArith, TheImmediateRoadAnswersAsTheGeneralOne) {
    // A product and a remainder of two short numbers are one 64-bit operation, whatever their decimal places; the same
    // operand written with zeros enough to live on the heap takes the limbs. Both give one number in one spelling - of a
    // product, the zeros the two were written with aside.
    const wxChar* const cases[][2] = {
        { wxT("12.34"), wxT("1.5") },     { wxT("-12.34"), wxT("0.07") },   { wxT("0.5"), wxT("0.2") },
        { wxT("2147483647"), wxT("0.01") }, { wxT("-0.0001"), wxT("-7") },  { wxT("99999.99"), wxT("99999.99") },
        { wxT("1234567.89"), wxT("100000") }, { wxT("5"), wxT("0.3") },     { wxT("-5.55"), wxT("1.1") },
        { wxT("70368744177663"), wxT("70368744177663") },
    };
    const ibString zeros = wxT("000000000000000000000000");
    for (const auto& c : cases) {
        const ibString written(c[0]);
        const ibNumber a(written), b{ ibString(c[1]) };
        const ibNumber aOnTheHeap(written.Contains(wxT(".")) ? written + zeros : written + wxT(".") + zeros);
        ASSERT_EQ(a, aOnTheHeap);
        EXPECT_EQ(a * b, aOnTheHeap * b) << c[0] << " * " << c[1];
        EXPECT_EQ(a % b, aOnTheHeap % b) << c[0] << " % " << c[1];
    }
}

TEST(NumberArith, LimbsPastTheirPlaceInTheNumber) {
    // Eight limbs stand in the number, 256 bits; what a product or a sum needs past them goes to the heap and comes back.
    ibNumber two(2), power(1);
    for (int i = 0; i < 1000; ++i)
        power *= two;                                       // 2^1000: 32 limbs
    const ibNumber square = power * power, sum = square + ibNumber(1);
    EXPECT_EQ(square / power, power);
    EXPECT_EQ(sum % power, ibNumber(1));
    EXPECT_EQ(sum - ibNumber(1), square);
    for (int i = 0; i < 1000; ++i)
        power /= two;
    EXPECT_EQ(power, ibNumber(1));
}

TEST(NumberArith, PreIncrement) {
    ibNumber a(5);
    EXPECT_EQ(++a, ibNumber(6));
    EXPECT_EQ(a, ibNumber(6));
}

TEST(NumberArith, PostIncrement) {
    ibNumber b(5);
    EXPECT_EQ(b++, ibNumber(5));
    EXPECT_EQ(b, ibNumber(6));
}

// ===========================================================================
// Compare across tiers
// ===========================================================================

TEST(NumberCompare, SmallVsBigPositive) {
    ibNumber tiny(5);
    ibNumber bigPos(ibString(wxT("123456789012345678901234567890")));
    EXPECT_LT(tiny, bigPos);
    EXPECT_GT(bigPos, tiny);
}

TEST(NumberCompare, BigNegativeOrdering) {
    ibNumber tiny(5);
    ibNumber bigPos(ibString(wxT("123456789012345678901234567890")));
    ibNumber bigNeg(ibString(wxT("-123456789012345678901234567890")));
    EXPECT_LT(bigNeg, tiny);
    EXPECT_LT(bigNeg, bigPos);
    EXPECT_EQ(-bigPos, bigNeg);
}

TEST(NumberCompare, ExpNormalize) {
    EXPECT_EQ(ibNumber(1), ibNumber(ibString(wxT("1.0"))));
}

TEST(NumberCompare, ZeroEqualsNegZero) {
    EXPECT_EQ(ibNumber(0), ibNumber(ibString(wxT("-0"))));
}

// Two amounts with cents are compared aligned, without the heap tier (#646): the answer is the one the heap
// tier gave, whatever the decimal places on either side.
TEST(NumberCompare, DecimalsOfDifferentPlaces) {
    const ibNumber a(ibString(wxT("1.5"))), b(ibString(wxT("1.25"))), c(ibString(wxT("-0.1"))), d(ibString(wxT("0.05")));
    EXPECT_FALSE(a.IsHeap());
    EXPECT_FALSE(b.IsHeap());
    EXPECT_GT(a, b);
    EXPECT_LT(b, a);
    EXPECT_LT(c, d);
    EXPECT_GT(d, c);
    EXPECT_EQ(ibNumber(ibString(wxT("2.50"))), ibNumber(ibString(wxT("2.5"))));
    EXPECT_LT(ibNumber(ibString(wxT("123456.78"))), ibNumber(123457));
    EXPECT_GT(ibNumber(ibString(wxT("-0.001"))), ibNumber(-1));
}

// A number hashes by its value, as Compare reads it: the spellings of one value share a hash, two values do not —
// the fraction included, which a hash by the integer part threw away.
TEST(NumberHash, OneValueOneHash) {
    EXPECT_EQ(ibNumber(1).GetHash(), ibNumber(ibString(ibT("1.00"))).GetHash());
    EXPECT_EQ(ibNumber(150).GetHash(), ibNumber(ibString(ibT("150.0"))).GetHash());
    EXPECT_EQ(ibNumber(ibString(ibT("2.50"))).GetHash(), ibNumber(ibString(ibT("2.5"))).GetHash());
    EXPECT_EQ(ibNumber(0).GetHash(), ibNumber(ibString(ibT("-0.000"))).GetHash());
    EXPECT_NE(ibNumber(ibString(ibT("1.5"))).GetHash(), ibNumber(ibString(ibT("1.7"))).GetHash());
    EXPECT_NE(ibNumber(1).GetHash(), ibNumber(ibString(ibT("1.5"))).GetHash());
    EXPECT_NE(ibNumber(15).GetHash(), ibNumber(ibString(ibT("1.5"))).GetHash());
    EXPECT_NE(ibNumber(1).GetHash(), ibNumber(-1).GetHash());
}

// …whichever tier holds it: a heap number hashes as the immediate one of its value, and two heap spellings meet.
TEST(NumberHash, TheHeapTierHashesAsItsValue) {
    const ibNumber one(ibString(ibT("1.0000000000000000000000")));   // 10^22 × 10^-22 — past the immediate tier
    ASSERT_TRUE(one.IsHeap());
    EXPECT_EQ(one.GetHash(), ibNumber(1).GetHash());

    const ibNumber big(ibString(ibT("1000000000000000"))), bigSpelled(ibString(ibT("1000000000000000.000")));
    ASSERT_TRUE(big.IsHeap());
    EXPECT_EQ(big.GetHash(), bigSpelled.GetHash());
    EXPECT_NE(big.GetHash(), ibNumber(ibString(ibT("1000000000000001"))).GetHash());
}

// ===========================================================================
// Rounding
// ===========================================================================

TEST(NumberRound, HalfAwayFromZero) {
    EXPECT_EQ(ibNumber(ibString(wxT("1.5"))).Round(),  ibNumber(2));
    EXPECT_EQ(ibNumber(ibString(wxT("2.5"))).Round(),  ibNumber(3));
    EXPECT_EQ(ibNumber(ibString(wxT("-1.5"))).Round(), ibNumber(-2));
}

TEST(NumberRound, BelowHalf) {
    EXPECT_TRUE(ibNumber(ibString(wxT("0.4"))).Round().IsZero());
}

TEST(NumberRound, AboveHalf) {
    EXPECT_EQ(ibNumber(ibString(wxT("0.6"))).Round(), ibNumber(1));
}

TEST(NumberRound, RoundToNDigits) {
    EXPECT_EQ(ibNumber(ibString(wxT("1.234"))).Round(2),
              ibNumber(ibString(wxT("1.23"))));
    EXPECT_EQ(ibNumber(ibString(wxT("1.235"))).Round(2),
              ibNumber(ibString(wxT("1.24"))));
}

TEST(NumberRound, Trunc) {
    EXPECT_EQ(ibNumber(ibString(wxT("1.99"))).Trunc(),  ibNumber(1));
    EXPECT_EQ(ibNumber(ibString(wxT("-1.99"))).Trunc(), ibNumber(-1));
    EXPECT_TRUE(ibNumber(ibString(wxT("0.5"))).Trunc().IsZero());
}

// ===========================================================================
// Conversions
// ===========================================================================

TEST(NumberConv, ToInt) {
    EXPECT_EQ(ibNumber(456).ToInt(),  456);
    EXPECT_EQ(ibNumber(-456).ToInt(), -456);
    EXPECT_EQ(ibNumber(ibString(wxT("1.99"))).ToInt(), 1); // truncated
    EXPECT_EQ(ibNumber(static_cast<int64_t>(INT64_MAX)).ToInt(), INT_MAX);
}

TEST(NumberConv, ToUInt) {
    EXPECT_EQ(ibNumber(-5).ToUInt(),  0u);
    EXPECT_EQ(ibNumber(456).ToUInt(), 456u);
}

TEST(NumberConv, ToInt64Out) {
    int64_t out = -1;
    EXPECT_EQ(ibNumber(static_cast<int64_t>(INT64_MAX)).ToInt(out), 0);
    EXPECT_EQ(out, INT64_MAX);

    EXPECT_NE(ibNumber(ibString(wxT("99999999999999999999"))).ToInt(out), 0);
}

TEST(NumberConv, ToDouble) {
    double d = ibNumber(ibString(wxT("3.14"))).ToDouble();
    EXPECT_GT(d, 3.139);
    EXPECT_LT(d, 3.141);
}

TEST(NumberConv, ToFloat) {
    EXPECT_EQ(ibNumber(ibString(wxT("2.5"))).ToFloat(), 2.5f);
}

// A double is the decimal it stands for, at fifteen digits: 0.43, not the double's own 0.42999999999999999, which
// rode into every sum made of what a door handed over (#646, 2026-11-05). What a double computes over decimals
// rounds back to the decimal result.
TEST(NumberConv, FromDoubleIsTheDecimalItStandsFor) {
    EXPECT_EQ(ibNumber(0.43).ToString(), wxT("0.43"));
    EXPECT_EQ(ibNumber(-1234.5).ToString(), wxT("-1234.5"));
    EXPECT_EQ(ibNumber(0.1 + 0.2).ToString(), wxT("0.3"));
    EXPECT_EQ(ibNumber(10.01 + 23.42).ToString(), wxT("33.43"));
}

// ===========================================================================
// Math compat
// ===========================================================================

TEST(NumberMath, PowSmallInt) {
    EXPECT_EQ(ibNumber(2).Pow(10), ibNumber(1024));
    EXPECT_EQ(ibNumber(2).Pow(32),
              ibNumber(static_cast<int64_t>(4294967296LL)));
}

TEST(NumberMath, PowZero) {
    EXPECT_EQ(ibNumber(7).Pow(0), ibNumber(1));
}

TEST(NumberMath, PowNegativeExponent) {
    EXPECT_EQ(ibNumber(4).Pow(-2), ibNumber(ibString(wxT("0.0625"))));
}

TEST(NumberMath, SqrtApproxFour) {
    ibNumber s = ibNumber(16).Sqrt();
    EXPECT_LT((s - ibNumber(4)).Abs(), ibNumber(ibString(wxT("0.01"))));
}

// --- High-precision transcendentals -----------------------------------------
// Restored on the exact decimal tier after the ttmath removal had shortcut
// Sqrt/Ln/Exp/Log/Pow to plain double. The known-constant checks use a 1e-18
// tolerance: passing it means >18 correct digits, which double's ~15-16 could
// never deliver — proof the result is no longer double-capped.

TEST(NumberMath, SqrtTwoBeyondDouble) {
    ibNumber s = ibNumber(2).Sqrt();
    ibNumber known(ibString(wxT("1.4142135623730950488")));   // 19 digits after the point
    EXPECT_LT((s - known).Abs(), ibNumber(ibString(wxT("1e-18"))));
}

TEST(NumberMath, SqrtSquaredRecoversInput) {
    ibNumber s = ibNumber(2).Sqrt();
    EXPECT_LT((s * s - ibNumber(2)).Abs(), ibNumber(ibString(wxT("1e-26"))));
}

TEST(NumberMath, SqrtPerfectSquareExact) {
    EXPECT_EQ(ibNumber(144).Sqrt(), ibNumber(12));
    EXPECT_EQ(ibNumber(0).Sqrt(),   ibNumber(0));
}

TEST(NumberMath, ExpOneIsEBeyondDouble) {
    ibNumber e = ibNumber(1).Exp();
    ibNumber known(ibString(wxT("2.7182818284590452353")));   // e, 19 digits after the point
    EXPECT_LT((e - known).Abs(), ibNumber(ibString(wxT("1e-18"))));
}

TEST(NumberMath, ExpZeroIsOne) {
    EXPECT_EQ(ibNumber(0).Exp(), ibNumber(1));
}

TEST(NumberMath, LnTwoBeyondDouble) {
    ibNumber l = ibNumber(2).Ln();
    ibNumber known(ibString(wxT("0.6931471805599453094")));   // ln 2, 19 digits after the point
    EXPECT_LT((l - known).Abs(), ibNumber(ibString(wxT("1e-18"))));
}

TEST(NumberMath, LnOneIsZero) {
    EXPECT_EQ(ibNumber(1).Ln(), ibNumber(0));
}

TEST(NumberMath, LnNonPositiveGuarded) {
    EXPECT_EQ(ibNumber(0).Ln(),  ibNumber(0));
    EXPECT_EQ(ibNumber(-5).Ln(), ibNumber(0));
}

TEST(NumberMath, ExpLnRoundTrip) {           // ln(exp(x)) == x
    ibNumber x(ibString(wxT("12.345")));
    EXPECT_LT((x.Exp().Ln() - x).Abs(), ibNumber(ibString(wxT("1e-22"))));
}

TEST(NumberMath, LnExpRoundTrip) {           // exp(ln(x)) == x
    ibNumber x(ibString(wxT("3.5")));
    EXPECT_LT((x.Ln().Exp() - x).Abs(), ibNumber(ibString(wxT("1e-22"))));
}

TEST(NumberMath, Log10OfThousandIsThree) {
    EXPECT_LT((ibNumber(1000).Log(ibNumber(10)) - ibNumber(3)).Abs(),
              ibNumber(ibString(wxT("1e-22"))));
}

TEST(NumberMath, PowHalfEqualsSqrt) {        // 2^0.5 == sqrt(2)
    ibNumber p = ibNumber(2).Pow(ibNumber(ibString(wxT("0.5"))));
    EXPECT_LT((p - ibNumber(2).Sqrt()).Abs(), ibNumber(ibString(wxT("1e-22"))));
}

TEST(NumberMath, AbsAndSign) {
    EXPECT_EQ(ibNumber(ibString(wxT("-7.5"))).Abs(),
              ibNumber(ibString(wxT("7.5"))));

    ibNumber b(3);
    b.ChangeSign();
    EXPECT_EQ(b, ibNumber(-3));

    EXPECT_TRUE(ibNumber(-3).IsSign());
    EXPECT_FALSE(ibNumber(0).IsSign());
    EXPECT_FALSE(ibNumber(3).IsSign());
}

// ===========================================================================
// Get/SetBuffer (binary serialisation)
// ===========================================================================

TEST(NumberBuffer, ZeroEncodesEmpty) {
    // Zero is encoded as an EMPTY buffer (compact zero-encoding, fnumber.cpp
    // GetBuffer) — no 9-byte header; SetBuffer recovers zero from len == 0.
    ibMemoryBuffer blob = ibNumber().GetBuffer();
    EXPECT_EQ(blob.GetDataLen(), 0u);
}

TEST(NumberBuffer, RoundTripZero) {
    ibMemoryBuffer blob = ibNumber().GetBuffer();
    ibNumber b(7);
    EXPECT_TRUE(b.SetBuffer(blob));
    EXPECT_TRUE(b.IsZero());
}

TEST(NumberBuffer, RoundTripFractional) {
    ibNumber a(ibString(wxT("-7654321.0987654321")));
    ibMemoryBuffer blob = a.GetBuffer();
    ibNumber b;
    EXPECT_TRUE(b.SetBuffer(blob));
    EXPECT_EQ(b, a);
}

TEST(NumberBuffer, RoundTripFiftyDigits) {
    const ibString s = wxT("12345678901234567890123456789012345678901234567890");
    ibNumber a(s);
    ibMemoryBuffer blob = a.GetBuffer();
    ibNumber b;
    b.SetBuffer(blob);
    EXPECT_EQ(b, a);
}

TEST(NumberBuffer, NullPointerRejected) {
    ibNumber b(7);
    // len == 0 is the compact zero-encoding: (any ptr, 0) -> zero, returns true.
    EXPECT_TRUE(b.SetBuffer(nullptr, 0));
    EXPECT_TRUE(b.IsZero());
    // A non-zero length with a null pointer is malformed and must be rejected.
    EXPECT_FALSE(b.SetBuffer(nullptr, 5));
}

TEST(NumberBuffer, OutParamReuseOverwrites) {
    ibMemoryBuffer mb;
    ibNumber(42).GetBuffer(mb);
    const size_t firstLen = mb.GetDataLen();

    ibNumber(100).GetBuffer(mb);
    EXPECT_EQ(mb.GetDataLen(), firstLen);  // overwrite, not append

    ibNumber check;
    check.SetBuffer(mb);
    EXPECT_EQ(check, ibNumber(100));
}

// ===========================================================================
// 128-byte raw integer
// ===========================================================================

namespace {
    ibString Hex16(const uint8_t buf[16]) {
        ibString s;
        for (int i = 15; i >= 0; --i) s += ibString::Format(wxT("%02X"), buf[i]);
        return s;
    }
}

TEST(Number128, ZeroAllZeroBytes) {
    uint8_t buf[16] = {0};
    ibNumber(0).To128Bytes(buf);
    EXPECT_EQ(Hex16(buf), wxT("00000000000000000000000000000000"));
}

TEST(Number128, MinusOneAllFFBytes) {
    uint8_t buf[16];
    ibNumber a(static_cast<int64_t>(-1));
    a.To128Bytes(buf);
    EXPECT_EQ(Hex16(buf), wxT("FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF"));

    ibNumber b;
    b.From128Bytes(buf);
    EXPECT_EQ(b, a);
}

TEST(Number128, ThirtyDigitPositiveRoundTrip) {
    ibNumber a(ibString(wxT("123456789012345678901234567890")));
    uint8_t buf[16];
    a.To128Bytes(buf);
    ibNumber b;
    b.From128Bytes(buf);
    EXPECT_EQ(b, a);
}

TEST(Number128, ThirtyDigitNegativeRoundTrip) {
    ibNumber a(ibString(wxT("-123456789012345678901234567890")));
    uint8_t buf[16];
    a.To128Bytes(buf);
    ibNumber b;
    b.From128Bytes(buf);
    EXPECT_EQ(b, a);
}

// What fits 64 bits is read the 64-bit way (#646) — up to either border and not one past it, and into a number
// that held a big value before, which lets that one go.
TEST(Number128, SixtyFourBitsAndTheirBorders) {
    const wxChar* const values[] = { wxT("12345"), wxT("-12345"), wxT("9223372036854775807"), wxT("-9223372036854775808"),
                                     wxT("9223372036854775808"), wxT("-9223372036854775809") };
    for (const wxChar* const text : values) {
        const ibNumber a{ ibString(text) };
        uint8_t buf[16];
        a.To128Bytes(buf);
        ibNumber b(ibString(wxT("123456789012345678901234567890")));
        b.From128Bytes(buf);
        EXPECT_EQ(b, a) << text;
    }
    uint8_t buf[16];
    ibNumber(12345).To128Bytes(buf);
    ibNumber small;
    small.From128Bytes(buf);
    EXPECT_FALSE(small.IsHeap());
}

// ===========================================================================
// Stream operators
// ===========================================================================

TEST(NumberStream, OstreamFraction) {
    std::stringstream ss;
    ss << ibNumber(ibString(wxT("3.14")));
    EXPECT_EQ(ss.str(), "3.14");
}

TEST(NumberStream, OstreamNegativeInt) {
    std::stringstream ss;
    ss << ibNumber(-42);
    EXPECT_EQ(ss.str(), "-42");
}

// -------------------------------------------------------------------- Format

TEST(NumberFormat, DefaultsMatchBareToString) {
    ibNumber n(ibString(wxT("12345.678")));
    ibNumber::Format fmt;
    EXPECT_EQ(n.ToString(fmt), n.ToString());
}

TEST(NumberFormat, FracDigitsRounds) {
    ibNumber n(ibString(wxT("1.23456")));
    ibNumber::Format fmt; fmt.fracDigits = 2;
    EXPECT_EQ(n.ToString(fmt), wxT("1.23"));
}

// fracDigits is a FIXED number of digits after the point: it rounds AND pads, so a money column lines
// up - `Format(1250.5, "NFD=2")` is the help's own example and printed 1250.5.
TEST(NumberFormat, FracDigitsPadsToAFixedWidth) {
    ibNumber::Format fmt; fmt.fracDigits = 2;
    EXPECT_EQ(ibNumber(ibString(wxT("1250.5"))).ToString(fmt), wxT("1250.50"));
    EXPECT_EQ(ibNumber(5).ToString(fmt), wxT("5.00"));
    EXPECT_EQ(ibNumber().ToString(fmt), wxT("0.00"));
    EXPECT_EQ(ibNumber(ibString(wxT("-0.5"))).ToString(fmt), wxT("-0.50"));
}

TEST(NumberFormat, FracDigitsZeroDropsThePoint) {
    ibNumber::Format fmt; fmt.fracDigits = 0;
    EXPECT_EQ(ibNumber(ibString(wxT("1250.5"))).ToString(fmt), wxT("1251"));
}

// The immediate tier is laid out on the stack (fnumber.cpp) and must round exactly as Round(n) does:
// half away from zero, a carry that grows the integer part, no sign on a figure that rounded to zero.
TEST(NumberFormat, TheImmediateTierRoundsLikeRound) {
    ibNumber::Format fmt; fmt.fracDigits = 2;
    EXPECT_EQ(ibNumber(ibString(wxT("9.995"))).ToString(fmt), wxT("10.00"));
    EXPECT_EQ(ibNumber(ibString(wxT("-9.995"))).ToString(fmt), wxT("-10.00"));
    EXPECT_EQ(ibNumber(ibString(wxT("0.005"))).ToString(fmt), wxT("0.01"));
    EXPECT_EQ(ibNumber(ibString(wxT("-0.004"))).ToString(fmt), wxT("0.00"));
}

// The out-argument form writes the same text into the string it is handed, whatever that held before —
// the form a column of a report reuses row after row.
TEST(NumberFormat, TheOutArgumentWritesTheSameText) {
    ibNumber::Format fmt; fmt.fracDigits = 2; fmt.groupSep = wxT(' '); fmt.groupSize = 3;
    ibString out(wxT("something longer that was there before"));
    ibNumber(ibString(wxT("1234567.891"))).ToString(fmt, out);
    EXPECT_EQ(out, wxT("1 234 567.89"));
    ibNumber(5).ToString(fmt, out);
    EXPECT_EQ(out, wxT("5.00"));
}

TEST(NumberFormat, FracDigitsWithGroups) {
    ibNumber::Format fmt; fmt.fracDigits = 2; fmt.groupSep = wxT(' '); fmt.groupSize = 3;
    EXPECT_EQ(ibNumber(ibString(wxT("1234567.5"))).ToString(fmt), wxT("1 234 567.50"));
}

TEST(NumberFormat, GroupSepThousands) {
    ibNumber n(1234567);
    ibNumber::Format fmt; fmt.groupSep = wxT(' '); fmt.groupSize = 3;
    EXPECT_EQ(n.ToString(fmt), wxT("1 234 567"));
}

// minIntDigits — leading-zero pad on the integer part.

TEST(NumberFormat, PadSmallNumberToFour) {
    ibNumber n(7);
    ibNumber::Format fmt; fmt.minIntDigits = 4;
    EXPECT_EQ(n.ToString(fmt), wxT("0007"));
}

TEST(NumberFormat, PadZeroToFour) {
    ibNumber n;
    ibNumber::Format fmt; fmt.minIntDigits = 4;
    EXPECT_EQ(n.ToString(fmt), wxT("0000"));
}

TEST(NumberFormat, PadEqualToActualNoChange) {
    ibNumber n(1234);
    ibNumber::Format fmt; fmt.minIntDigits = 4;
    EXPECT_EQ(n.ToString(fmt), wxT("1234"));
}

TEST(NumberFormat, PadShorterThanActualDoesNotTruncate) {
    ibNumber n(98765);
    ibNumber::Format fmt; fmt.minIntDigits = 3;
    EXPECT_EQ(n.ToString(fmt), wxT("98765"));
}

TEST(NumberFormat, PadOffWhenZero) {
    ibNumber n(7);
    ibNumber::Format fmt; fmt.minIntDigits = 0;
    EXPECT_EQ(n.ToString(fmt), wxT("7"));
}

TEST(NumberFormat, PadNegativeSignOutside) {
    // sign sits OUTSIDE the padding (printf "%04d" semantics differ here)
    ibNumber n(-5);
    ibNumber::Format fmt; fmt.minIntDigits = 4;
    EXPECT_EQ(n.ToString(fmt), wxT("-0005"));
}

TEST(NumberFormat, PadHeapTierBigCounter) {
    // bigger than int64 — printf-route would have overflowed; ibNumber path
    // stays exact.
    ibNumber n(ibString(wxT("99999999999999999999")));   // 20 digits
    ibNumber::Format fmt; fmt.minIntDigits = 24;
    EXPECT_EQ(n.ToString(fmt), wxT("000099999999999999999999"));
}

TEST(NumberFormat, PadCombinedWithFracDigits) {
    ibNumber n(ibString(wxT("3.14159")));
    ibNumber::Format fmt; fmt.minIntDigits = 4; fmt.fracDigits = 2;
    EXPECT_EQ(n.ToString(fmt), wxT("0003.14"));
}

TEST(NumberFormat, PadCombinedWithGroups) {
    // padding zeros count as digits for separator placement
    ibNumber n(7);
    ibNumber::Format fmt;
    fmt.minIntDigits = 7;
    fmt.groupSep = wxT(','); fmt.groupSize = 3;
    EXPECT_EQ(n.ToString(fmt), wxT("0,000,007"));
}
