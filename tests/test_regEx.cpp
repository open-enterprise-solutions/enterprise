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
	const ibRegEx folded(ibString(ibT("\u0441\u043A\u043B\u0430\u0434|\u0491\u0430\u043D\u043E\u043A")),
		ibRE_ICASE);                                                                                    // склад|ґанок
	EXPECT_TRUE(folded.Matches(ibString(ibT("the \u0421\u041A\u041B\u0410\u0414\u0415 holds"))));                    // СКЛАДЕ
	EXPECT_TRUE(folded.Matches(ibString(ibT("\u0490\u0430\u043D\u043E\u043A"))));                                    // Ґанок
	const ibRegEx exact(ibString(ibT("\u0441\u043A\u043B\u0430\u0434")));                                           // склад
	EXPECT_FALSE(exact.Matches(ibString(ibT("\u0421\u041A\u041B\u0410\u0414"))));                                   // СКЛАД
	EXPECT_TRUE(ibRegEx(ibT("^\\p{L}+$")).Matches(ibString(ibT("\u0401\u043B\u043A\u0430"))));                     // Ёлка
}

// A text is matched as its lines are: `^` and `$` at each line's ends, `.` stops at one.
TEST(RegEx, ALinesEndsAreTheAnchors) {
	const ibString text(ibT("first line\r\nProcedure Post()\nlast"));
	EXPECT_TRUE(ibRegEx(ibT("^Procedure")).Matches(text));
	EXPECT_TRUE(ibRegEx(ibT("Post\\(\\)$")).Matches(text));
	EXPECT_FALSE(ibRegEx(ibT("line.Procedure")).Matches(text));
	EXPECT_FALSE(ibRegEx(ibT("x")).Matches(ibString()));
}
