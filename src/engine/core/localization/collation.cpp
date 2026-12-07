// THE ORDER A SORT PUTS WORDS IN - ibString::Cmp (fstring.h), and with it operator<: every sort, a script's `<`, Min
// and Max; and CmpNoCase, the same order without case. Not an ordered map's key, which is its characters' numbers
// (std::less<ibString>, fstring.h). One of localization's ICU doors (core.vcxproj, core/CMakeLists.txt), as
// character.cpp is for fstring.h's letters.

#include "core/fstring.h"

// ICU's C interface.
#include "unicode/ucol.h"    // ucol_open, ucol_strcoll - the order CLDR's root has for words
#include "unicode/udata.h"   // udata_setFileAccess - ICU's data is the core's own

#include "core/core_exception.h"   // ibCoreException - the refusal

namespace {

// CLDR's root order, opened once and shared: a collator's const calls are thread-safe (ICU's design.md, "Thread-safe
// const APIs").
const UCollator* RootCollator()
{
	static const icu::LocalUCollatorPointer s_collator = [] {
		// The core's data before any file, as language.cpp tells ICU when the core loads: a comparison may come first,
		// from another static's initialiser filling a map.
		UErrorCode status = U_ZERO_ERROR;
		udata_setFileAccess(UDATA_NO_FILES, &status);
		status = U_ZERO_ERROR;
		icu::LocalUCollatorPointer collator(ucol_open("", &status));
		// Not through _(): a catalog's lookup compares texts, and so comes here.
		if (U_FAILURE(status))
			ibCoreException::Error(ibT("The order of words is not in the core's data"));
		return collator;
	}();
	return s_collator.getAlias();
}

// …the same order without case: a capital and its small letter are one (strength secondary).
const UCollator* CaselessCollator()
{
	static const icu::LocalUCollatorPointer s_collator = [] {
		RootCollator();   // the core's data before any file — told to ICU by the first one opened
		UErrorCode status = U_ZERO_ERROR;
		icu::LocalUCollatorPointer collator(ucol_open("", &status));
		if (U_FAILURE(status))
			ibCoreException::Error(ibT("The order of words is not in the core's data"));
		ucol_setStrength(collator.getAlias(), UCOL_SECONDARY);
		return collator;
	}();
	return s_collator.getAlias();
}

} // namespace

int ibString::Cmp(const ibString& o) const
{
	if (m_impl == o.m_impl)
		return 0;
	const std::u16string_view lhs = View();
	const std::u16string_view rhs = o.View();
	const UCollationResult order = ucol_strcoll(RootCollator(), lhs.data(), static_cast<int32_t>(lhs.size()),
		rhs.data(), static_cast<int32_t>(rhs.size()));
	if (order != UCOL_EQUAL)
		return order == UCOL_LESS ? -1 : 1;
	// …equal as words, apart as characters: the characters' numbers decide.
	const int r = lhs.compare(rhs);
	return r < 0 ? -1 : (r > 0 ? 1 : 0);
}

int ibString::CmpNoCase(const ibString& o) const
{
	if (m_impl == o.m_impl)
		return 0;
	const std::u16string_view lhs = View();
	const std::u16string_view rhs = o.View();
	const UCollationResult order = ucol_strcoll(CaselessCollator(), lhs.data(), static_cast<int32_t>(lhs.size()),
		rhs.data(), static_cast<int32_t>(rhs.size()));
	if (order != UCOL_EQUAL)
		return order == UCOL_LESS ? -1 : 1;
	// …equal as words without case, apart as characters: the characters folded as IsSameAs folds them decide, so 0 is
	// what IsSameAs(…, false) calls equal — a map's key without case stays one key.
	const size_t n = lhs.size() < rhs.size() ? lhs.size() : rhs.size();
	const ibChar* const pa = lhs.data();
	const ibChar* const pb = rhs.data();
	for (size_t i = 0; i < n; ++i) {
		if (pa[i] == pb[i]) continue;
		const ibChar x = ibToLower(pa[i]), y = ibToLower(pb[i]);
		if (x != y) return x < y ? -1 : 1;
	}
	return lhs.size() == rhs.size() ? 0 : (lhs.size() < rhs.size() ? -1 : 1);
}
