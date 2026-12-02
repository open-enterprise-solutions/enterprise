#ifndef _CORE_REGEX_H__
#define _CORE_REGEX_H__

// ibRegEx - a regular expression, what wxRegEx (wx/regex.h) was to the engine, over ICU's (regEx.cpp): Compile a
// pattern, ask whether a text Matches it.
//
// The grammar is ICU's, Perl's as wx's PCRE2 was - | [] . * + ? ^ $ \d \w and groups, `\p{L}` a letter of any
// alphabet. A pattern that does not compile is an answer (Compile is false), not a line in the log. `^` and `$` are a
// line's ends and `.` does not cross one, so a text is matched as its lines are.

#include "core/fstring.h"

enum {
	ibRE_DEFAULT = 0,   // a letter's case matters
	ibRE_ICASE = 1      // it does not, in any alphabet: Unicode's case folding
};

class CORE_API ibRegEx {
public:
	ibRegEx() = default;
	explicit ibRegEx(const ibString& pattern, int flags = ibRE_DEFAULT) { Compile(pattern, flags); }
	ibRegEx(const ibRegEx&) = delete;
	ibRegEx& operator=(const ibRegEx&) = delete;
	~ibRegEx();

	bool Compile(const ibString& pattern, int flags = ibRE_DEFAULT);
	bool IsValid() const { return m_pattern != nullptr; }

	// Whether `text` holds a match. Asked by one thread at a time: the matcher is the pattern's own.
	bool Matches(const ibString& text) const;

private:
	struct Pattern;                 // the pattern compiled, with its matcher (regEx.cpp)
	Pattern* m_pattern = nullptr;   // none: nothing compiled, or what was given is not a pattern
};

#endif
