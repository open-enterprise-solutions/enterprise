// A REGULAR EXPRESSION (core/regEx.h), ICU's: a pattern compiles or is refused, a letter's case folds in any alphabet,
// and `^` / `$` are a line's ends.

#include <gtest/gtest.h>

#include "core/fstring.h"
#include "core/regEx.h"

// A pattern that does not compile is an answer, and the expression then matches nothing.
TEST(RegEx, APatternThatDoesNotCompileIsRefused) {
	ibRegEx regex;
	EXPECT_FALSE(regex.Compile(ibT("lot|(batch")));
	EXPECT_FALSE(regex.IsValid());
	EXPECT_FALSE(regex.Matches(ibT("lot")));
	EXPECT_TRUE(regex.Compile(ibT("lot|batch")));
	EXPECT_TRUE(regex.Matches(ibT("a batch of goods")));
	EXPECT_FALSE(regex.Matches(ibT("a pallet")));
}

// A letter's case is ignored in every alphabet, not the Latin letters alone; `\p{L}` is a letter of any.
TEST(RegEx, CaseIsIgnoredInAnyAlphabet) {
	const ibRegEx folded(ibString::FromUTF8("\xD1\x81\xD0\xBA\xD0\xBB\xD0\xB0\xD0\xB4|\xD2\x91\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBA"),
		ibRE_ICASE);                                                                                    // склад|ґанок
	EXPECT_TRUE(folded.Matches(ibString::FromUTF8("the \xD0\xA1\xD0\x9A\xD0\x9B\xD0\x90\xD0\x94\xD0\x95 holds")));   // СКЛАДЕ
	EXPECT_TRUE(folded.Matches(ibString::FromUTF8("\xD2\x90\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBA")));                     // Ґанок
	const ibRegEx exact(ibString::FromUTF8("\xD1\x81\xD0\xBA\xD0\xBB\xD0\xB0\xD0\xB4"));                            // склад
	EXPECT_FALSE(exact.Matches(ibString::FromUTF8("\xD0\xA1\xD0\x9A\xD0\x9B\xD0\x90\xD0\x94")));                    // СКЛАД
	EXPECT_TRUE(ibRegEx(ibT("^\\p{L}+$")).Matches(ibString::FromUTF8("\xD0\x81\xD0\xBB\xD0\xBA\xD0\xB0")));        // Ёлка
}

// A text is matched as its lines are: `^` and `$` at each line's ends, `.` stops at one.
TEST(RegEx, ALinesEndsAreTheAnchors) {
	const ibString text(ibT("first line\r\nProcedure Post()\nlast"));
	EXPECT_TRUE(ibRegEx(ibT("^Procedure")).Matches(text));
	EXPECT_TRUE(ibRegEx(ibT("Post\\(\\)$")).Matches(text));
	EXPECT_FALSE(ibRegEx(ibT("line.Procedure")).Matches(text));
	EXPECT_FALSE(ibRegEx(ibT("x")).Matches(ibString()));
}
