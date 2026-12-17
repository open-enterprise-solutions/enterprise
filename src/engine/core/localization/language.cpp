// THE LANGUAGE OF A LOCALE'S NAME (locale.h, ibLanguageOf) - as ICU reads the name, and only a language ICU's data has
// words for. And that data itself: the core's own.

#include "core/localization/locale.h"

#include <cstdlib>   // std::atexit - ICU's caches go when the library does
#include <set>
#include <string>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/uclean.h"  // u_cleanup - what ICU keeps, handed back
#include "unicode/udata.h"   // udata_setFileAccess - ICU's data is the core's own
#include "unicode/uloc.h"    // the locale names, the languages ICU has data for

// ICU's two ends are told here, so this file's statics are made before every ordinary static of the library, and what
// they register at exit runs after all of them - the runtime keeps static destructors and atexit handlers in one LIFO
// list (memoryPool.cpp's drain is placed so too; docs/private/engineering-playbook/25-memory-leaks.md, "Ordering:
// running a cleanup last").
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4073)   // init_seg(lib) is reserved for library code - this IS the library
#pragma init_seg(lib)            // construct before every ordinary static in this DLL
#pragma warning(pop)
#endif

namespace {

// ICU'S DATA IS WHAT core.dll CARRIES (icudt, linked in), never a file found on the machine: an ICU_DATA another
// program set would otherwise be read first. Told as the library loads - before any of localization's doors asks ICU.
// An object, not a flag: GCC and Clang order only objects of class type (init_priority, their place of init_seg).
struct ibIcuDataInside {
	ibIcuDataInside() { UErrorCode status = U_ZERO_ERROR; udata_setFileAccess(UDATA_NO_FILES, &status); }
};
#if defined(__GNUC__)
ibIcuDataInside s_dataInside __attribute__((init_priority(101)));
#else
ibIcuDataInside s_dataInside;
#endif

// …AND WHAT ICU BUILDS AS IT IS ASKED GOES WITH THE LIBRARY. Its caches - the locales it has data for, its hash
// tables - are freed by u_cleanup and by nothing else: every program left them in the debug CRT's dump (launcher,
// coderunner: 197 blocks, 286 KB, 2026-12-08). Called when nothing can ask ICU again - after this library's statics
// (collation.cpp's collators, timeZone.cpp's zones), after the main thread's thread_locals (numberInWords.cpp's writers, timeZone.cpp's
// calendars: TLS callbacks run before a library's detach) and after every library above this one, unloaded first.
// Windows only: there the other threads are gone before a library's statics are; elsewhere exit() runs them while a
// thread may still be inside ICU, and the leak checkers there do not count what a static still reaches.
#if defined(_MSC_VER)
[[maybe_unused]] const int s_cleanupAtExit = std::atexit([] { u_cleanup(); });
#endif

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
