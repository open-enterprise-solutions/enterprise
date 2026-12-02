// =============================================================================
// OES Enterprise — stringUtils tests
//
// Covers the stringUtils namespace (backend/stringUtils.h): name validation,
// synonym generation, case folding, comparison, trimming, conversions and
// char predicates.
//
// FindFirstNotOfName / GenerateSynonym carry the Cyrillic handling fixed during
// the macOS port (commit f0d041c2: cp1251 byte ranges -> Unicode A..ya), and
// since 2026-12-02 a letter and its case are Unicode's whole (core/fstring.h,
// ICU) rather than that range. The Cyrillic cases below guard both. They are
// built from Unicode CODE POINTS via the Cp() helper, so the source file stays
// pure ASCII and the assertions never depend on its encoding.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <initializer_list>
#include <map>
#include "core/stringUtils.h"

using namespace stringUtils;

namespace {
// Build a wxString from Unicode code points — keeps this file ASCII-only.
ibString Cp(std::initializer_list<int> cps) {
    ibString s;
    for (int cp : cps) s.AppendCodepoint(static_cast<uint32_t>(cp));
    return s;
}
// Cyrillic fixtures (code points, no literals):
//   IMYA       = "Имя"        (I=0418, m=043C, ya=044F)
//   IMYATOVARA = "ИмяТовара"
//   IMYA_TOVARA= "Имя товара"
} // namespace

// ---------------------------------------------------------------------------
// FindFirstNotOfName — wxNOT_FOUND if every char is a valid identifier char,
// otherwise the index of the first offending char.
// ---------------------------------------------------------------------------

TEST(StringUtils, NameValidLatin) {
    EXPECT_EQ(FindFirstNotOfName(wxT("Valid_Name123")), wxNOT_FOUND);
}

TEST(StringUtils, NameValidCyrillic) {
    EXPECT_EQ(FindFirstNotOfName(Cp({0x0418, 0x043C, 0x044F})), wxNOT_FOUND);
}

TEST(StringUtils, NameEmptyIsValid) {
    EXPECT_EQ(FindFirstNotOfName(wxEmptyString), wxNOT_FOUND);
}

TEST(StringUtils, NameRejectsSpaceAtIndex) {
    EXPECT_EQ(FindFirstNotOfName(wxT("Bad Name")), 3);   // the space
}

TEST(StringUtils, NameRejectsPunctuation) {
    EXPECT_EQ(FindFirstNotOfName(wxT("a-b")), 1);        // the hyphen
}

// A letter is any alphabet's, as the lexer reads it — not a range of one: Yo (0401) and the Ukrainian
// Ghe with upturn (0490), yi (0457) lay outside A..ya, and a name holding them was refused.
TEST(StringUtils, NameValidEveryAlphabet) {
    EXPECT_EQ(FindFirstNotOfName(Cp({0x0401, 0x043B, 0x043A, 0x0430})), wxNOT_FOUND);          // Yolka
    EXPECT_EQ(FindFirstNotOfName(Cp({0x0490, 0x0440, 0x0443, 0x043D, 0x0442, 0x0457})), wxNOT_FOUND);
    EXPECT_EQ(FindFirstNotOfName(Cp({0x0430, 0x20AC})), 1);   // the euro sign is no letter
}

// ---------------------------------------------------------------------------
// GenerateSynonym — split CamelCase on an uppercase letter, lower the tail.
// ---------------------------------------------------------------------------

TEST(StringUtils, SynonymSplitsLatinCamelCase) {
    EXPECT_EQ(GenerateSynonym(wxT("MyName")), wxT("My name"));
}

TEST(StringUtils, SynonymLeavesSingleWord) {
    EXPECT_EQ(GenerateSynonym(wxT("Product")), wxT("Product"));
}

TEST(StringUtils, SynonymKeepsARunOfCapitalsOneWord) {
    EXPECT_EQ(GenerateSynonym(wxT("HTTPService1")), wxT("HTTP service1"));
    EXPECT_EQ(GenerateSynonym(wxT("URLTemplate")), wxT("URL template"));
    EXPECT_EQ(GenerateSynonym(wxT("MyHTTPService")), wxT("My HTTP service"));
    EXPECT_EQ(GenerateSynonym(wxT("VAT")), wxT("VAT"));
    EXPECT_EQ(GenerateSynonym(wxT("AName")), wxT("A name"));
}

TEST(StringUtils, SynonymSplitsCyrillicCamelCase) {
    // CamelCase split on a Cyrillic uppercase letter, lowered.
    const ibString in   = Cp({0x0418,0x043C,0x044F,0x0422,0x043E,0x0432,0x0430,0x0440,0x0430});
    const ibString want = Cp({0x0418,0x043C,0x044F,0x0020,0x0442,0x043E,0x0432,0x0430,0x0440,0x0430});
    EXPECT_EQ(GenerateSynonym(in), want);
}

// A capital past A..YA starts a word and is lowered to its own small letter: Yo (0401) was no capital, and
// adding 0x20 to it gave Es (0421); the Ukrainian Ghe with upturn (0490) the same.
TEST(StringUtils, SynonymSplitsOnEveryAlphabetsCapital) {
    EXPECT_EQ(GenerateSynonym(Cp({0x041C,0x043E,0x044F,0x0401,0x043B,0x043A,0x0430})),            // MoyaYolka
              Cp({0x041C,0x043E,0x044F,0x0020,0x0451,0x043B,0x043A,0x0430}));
    EXPECT_EQ(GenerateSynonym(Cp({0x0426,0x0456,0x043D,0x0430,0x0490,0x0440,0x0443,0x043D,0x0442,0x0443})),
              Cp({0x0426,0x0456,0x043D,0x0430,0x0020,0x0491,0x0440,0x0443,0x043D,0x0442,0x0443}));
}

// The first letter is raised in any alphabet, as a Latin one is.
TEST(StringUtils, SynonymRaisesTheFirstLetterOfEveryAlphabet) {
    EXPECT_EQ(GenerateSynonym(Cp({0x0442,0x043E,0x0432,0x0430,0x0440})), Cp({0x0422,0x043E,0x0432,0x0430,0x0440}));
}

// ---------------------------------------------------------------------------
// Case folding + comparison
// ---------------------------------------------------------------------------

TEST(StringUtils, MakeUpperFoldsAndTrims) {
    EXPECT_EQ(MakeUpper(wxT("abc")), wxT("ABC"));
    EXPECT_EQ(MakeUpper(wxT("  abc  ")), wxT("ABC"));   // MakeUpper trims
}

// The compiler's names are folded by this: a Cyrillic one is raised whatever the process locale - this
// process runs in "C", where the C library raised no letter past ASCII.
TEST(StringUtils, MakeUpperRaisesEveryAlphabet) {
    EXPECT_EQ(MakeUpper(Cp({0x0451,0x043B,0x043A,0x0430})), Cp({0x0401,0x041B,0x041A,0x0410}));   // yolka
    EXPECT_EQ(MakeUpper(Cp({0x0491,0x0457})), Cp({0x0490,0x0407}));
}

TEST(StringUtils, CompareStringCaseInsensitiveByDefault) {
    EXPECT_TRUE(IsSameAs(ibString(wxT("ABC")), wxT("abc")));
    EXPECT_FALSE(IsSameAs(ibString(wxT("ABC")), wxT("abc"), /*case_sensitive*/true));
}

TEST(StringUtils, CompareStringLengthAndContent) {
    EXPECT_FALSE(IsSameAs(ibString(wxT("abc")), wxT("abcd")));   // length differs
    EXPECT_FALSE(IsSameAs(ibString(wxT("abc")), wxT("abd")));    // content differs
}

// ---------------------------------------------------------------------------
// ibCaseFoldLess — the ORDER that IsSameAs's equality belongs to, for a map
// whose names are matched without case (a document's parameters, the lexer's
// keywords). Names IsSameAs calls equal must be ONE key of such a map.
// ---------------------------------------------------------------------------

TEST(StringUtils, CaseFoldLessNamesEqualWithoutCaseAreOneKey) {
    const ibCaseFoldLess less;
    EXPECT_TRUE(IsSameAs(ibString(wxT("Partner")), wxT("PARTNER")));
    EXPECT_FALSE(less(wxT("Partner"), wxT("PARTNER")));
    EXPECT_FALSE(less(wxT("PARTNER"), wxT("Partner")));
}

TEST(StringUtils, CaseFoldLessOrdersByTheFirstCharacterThatDiffers) {
    const ibCaseFoldLess less;
    EXPECT_TRUE(less(wxT("abc"), wxT("ABD")));
    EXPECT_FALSE(less(wxT("ABD"), wxT("abc")));
    // names sharing a long prefix part at one character — how a composed sheet names its links
    EXPECT_TRUE(less(wxT("Link_00000001_0002"), wxT("link_00000001_0003")));
    EXPECT_FALSE(less(wxT("link_00000001_0003"), wxT("Link_00000001_0002")));
}

// A sign is compared as it stands, but against a LETTER it is compared with the letter folded — '[' lies
// between 'Z' and 'a', so the raw order and the folded one disagree about it, and the folded one is the rule.
TEST(StringUtils, CaseFoldLessComparesASignWithTheLetterFolded) {
    const ibCaseFoldLess less;
    EXPECT_FALSE(less(wxT("["), wxT("a")));   // '[' after 'A'
    EXPECT_TRUE(less(wxT("a"), wxT("[")));
    EXPECT_TRUE(less(wxT("9"), wxT("a")));    // a digit before any letter, either way
    EXPECT_TRUE(less(wxT("1"), wxT("2")));    // signs and digits by themselves
}

TEST(StringUtils, CaseFoldLessShorterPrefixIsTheLesser) {
    const ibCaseFoldLess less;
    EXPECT_TRUE(less(wxT("ab"), wxT("ABC")));
    EXPECT_FALSE(less(wxT("ABC"), wxT("ab")));
    EXPECT_FALSE(less(wxEmptyString, wxEmptyString));
}

// …a Cyrillic name too: what IsSameAs calls equal is one key, in "C" as in any locale.
TEST(StringUtils, CaseFoldLessCyrillicNamesEqualWithoutCaseAreOneKey) {
    const ibCaseFoldLess less;
    const ibString small   = Cp({0x0451,0x043B,0x043A,0x0430});
    const ibString capital = Cp({0x0401,0x041B,0x041A,0x0410});
    EXPECT_TRUE(IsSameAs(small, capital));
    EXPECT_FALSE(less(small, capital));
    EXPECT_FALSE(less(capital, small));
}

TEST(StringUtils, CaseFoldLessMapFindsANameInAnotherCase) {
    std::map<ibString, int, ibCaseFoldLess> names;
    names[wxT("Partner")] = 1;
    names[wxT("PARTNER")] = 2;   // the same key, written again
    EXPECT_EQ(names.size(), 1u);
    const auto found = names.find(wxT("partner"));
    ASSERT_NE(found, names.end());
    EXPECT_EQ(found->second, 2);
}

// ---------------------------------------------------------------------------
// Trimming
// ---------------------------------------------------------------------------

TEST(StringUtils, TrimVariants) {
    EXPECT_EQ(TrimAll(wxT("  hi  ")), wxT("hi"));
    ibString l = wxT("xxhi");
    ibString r = wxT("hixx");
    EXPECT_EQ(TrimLeft(l, ibT('x')), wxT("hi"));    // in-place (wxString&) overload
    EXPECT_EQ(TrimRight(r, ibT('x')), wxT("hi"));
}

// Regression guard: the const-ref TrimRight overload used to return the original
// string unchanged (returned strSource, not result) — a silent no-op. A const
// lvalue binds to that overload, so this fails if the bug ever returns.
TEST(StringUtils, TrimRightConstOverloadTrims) {
    const ibString src = wxT("hixx");
    EXPECT_EQ(TrimRight(src, ibT('x')), wxT("hi"));
}

// ---------------------------------------------------------------------------
// Conversions
// ---------------------------------------------------------------------------

TEST(StringUtils, NumericConversions) {
    EXPECT_EQ(StrToInt(wxT("42")), 42);
    EXPECT_EQ(StrToInt(wxT("-7")), -7);
    EXPECT_EQ(StrToUInt(wxT("100")), 100u);
    EXPECT_EQ(IntToStr(-5), wxT("-5"));
    EXPECT_EQ(UIntToStr(100u), wxT("100"));
}

// ---------------------------------------------------------------------------
// Char predicates
// ---------------------------------------------------------------------------

TEST(StringUtils, CharPredicates) {
    EXPECT_TRUE(IsDigit(ibT('5')));
    EXPECT_FALSE(IsDigit(ibT('a')));
    EXPECT_TRUE(IsSpace(ibT(' ')));
    EXPECT_FALSE(IsSpace(ibT('a')));
    EXPECT_TRUE(IsSymbol(ibT('!')));
    EXPECT_FALSE(IsSymbol(ibT('_')));   // '_' is explicitly not a symbol
    EXPECT_FALSE(IsSymbol(ibT('a')));
    EXPECT_TRUE(IsWord(ibT('a')));
}

// A digit past ASCII asked of a name read from its end (formFactory.cpp) — the C library's narrow isdigit
// asserted on it in a checked build.
TEST(StringUtils, DigitOfALetterPastAscii) {
    EXPECT_FALSE(IsDigit(static_cast<ibChar>(0x0430)));
}

// ---------------------------------------------------------------------------
// A letter and its case (core/fstring.h) - Unicode's, not the process locale's
// ---------------------------------------------------------------------------

TEST(StringUtils, LetterAndCaseAreUnicodes) {
    EXPECT_TRUE(ibIsAlpha(static_cast<ibChar>(0x0416)));          // Zhe
    EXPECT_TRUE(ibIsAlpha(static_cast<ibChar>(0x03B1)));          // alpha
    EXPECT_FALSE(ibIsAlpha(static_cast<ibChar>(0x20AC)));         // the euro sign
    EXPECT_TRUE(ibIsUpper(static_cast<ibChar>(0x0401)));
    EXPECT_TRUE(ibIsLower(static_cast<ibChar>(0x0451)));
    EXPECT_EQ(ibToUpper(static_cast<ibChar>(0x044F)), static_cast<ibChar>(0x042F));   // ya
    EXPECT_EQ(ibToLower(static_cast<ibChar>(0x0490)), static_cast<ibChar>(0x0491));
    EXPECT_EQ(ibToUpper(static_cast<ibChar>(0x20AC)), static_cast<ibChar>(0x20AC));   // no case: itself
    EXPECT_EQ(ibToUpper(ibT('i')), ibT('I'));                     // not a Turkish locale's dotted I
    EXPECT_EQ(ibToLower(ibT('I')), ibT('i'));
    EXPECT_TRUE(ibIsAlnum(ibT('7')));
    EXPECT_FALSE(ibIsAlnum(ibT('_')));
}
