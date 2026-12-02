#include "core/regEx.h"

// ICU's C interface - its headers this file's alone (core.vcxproj, core/CMakeLists.txt).
#include "unicode/uregex.h"   // a pattern compiled, a text searched

struct ibRegEx::Pattern {
	URegularExpression* const regex;
	~Pattern() { uregex_close(regex); }
};

ibRegEx::~ibRegEx()
{
	delete m_pattern;
}

bool ibRegEx::Compile(const ibString& pattern, int flags)
{
	delete m_pattern;
	m_pattern = nullptr;
	// `^` and `$` at a line's ends; `.` stops at one unasked.
	uint32_t options = UREGEX_MULTILINE;
	if ((flags & ibRE_ICASE) != 0)
		options |= UREGEX_CASE_INSENSITIVE;
	UParseError where{};
	UErrorCode status = U_ZERO_ERROR;
	URegularExpression* const compiled = uregex_open(pattern.c_str(), static_cast<int32_t>(pattern.Len()), options,
		&where, &status);
	if (U_FAILURE(status))
		return false;   // not a pattern - an answer, as wx's Compile was; ICU keeps nothing of it
	m_pattern = new Pattern{ compiled };
	return true;
}

bool ibRegEx::Matches(const ibString& text) const
{
	if (m_pattern == nullptr)
		return false;
	URegularExpression* const regex = m_pattern->regex;
	UErrorCode status = U_ZERO_ERROR;
	uregex_setText(regex, text.c_str(), static_cast<int32_t>(text.Len()), &status);
	const bool found = U_SUCCESS(status) && uregex_find(regex, 0, &status) && U_SUCCESS(status);
	// The text is the caller's: the matcher does not hold it past the question.
	UErrorCode released = U_ZERO_ERROR;
	uregex_setText(regex, u"", 0, &released);
	return found;
}
