// THE LANGUAGE OF A LOCALE'S NAME (locale.h, ibLanguageOf) - as ICU reads the name, and only a language ICU's data has
// words for. And that data itself: the core's own.

#include "core/localization/locale.h"

#include <set>
#include <string>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/udata.h"   // udata_setFileAccess - ICU's data is the core's own
#include "unicode/uloc.h"    // the locale names, the languages ICU has data for

namespace {

// ICU'S DATA IS WHAT core.dll CARRIES (icudt, linked in), never a file found on the machine: an ICU_DATA another
// program set would otherwise be read first. Told as the library loads - before any of localization's doors asks ICU.
[[maybe_unused]] const bool s_dataInside = [] {
	UErrorCode status = U_ZERO_ERROR;
	udata_setFileAccess(UDATA_NO_FILES, &status);
	return U_SUCCESS(status) != 0;
}();

// The languages ICU's data has words for, by their codes.
const std::set<std::string>& KnownLanguages()
{
	static const std::set<std::string> known = [] {
		std::set<std::string> codes;
		for (int32_t i = 0, count = uloc_countAvailable(); i < count; ++i) {
			char code[ULOC_LANG_CAPACITY];
			UErrorCode status = U_ZERO_ERROR;
			uloc_getLanguage(uloc_getAvailable(i), code, ULOC_LANG_CAPACITY, &status);
			if (U_SUCCESS(status) && status != U_STRING_NOT_TERMINATED_WARNING)
				codes.insert(code);
		}
		return codes;
	}();
	return known;
}

} // namespace

ibString ibLanguageOf(const ibString& locale)
{
	char canonical[ULOC_FULLNAME_CAPACITY], code[ULOC_LANG_CAPACITY];
	UErrorCode status = U_ZERO_ERROR;
	uloc_canonicalize(locale.ToUTF8().c_str(), canonical, ULOC_FULLNAME_CAPACITY, &status);
	if (U_SUCCESS(status) && status != U_STRING_NOT_TERMINATED_WARNING)
		uloc_getLanguage(canonical, code, ULOC_LANG_CAPACITY, &status);
	if (U_FAILURE(status) || status == U_STRING_NOT_TERMINATED_WARNING || KnownLanguages().count(code) == 0)
		return ibString();
	return ibString::FromUTF8(code);
}
