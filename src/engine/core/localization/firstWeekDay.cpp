#include "core/localization/firstWeekDay.h"

#include <map>
#include <mutex>
#include <string>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/ucal.h"   // ucal_open, ucal_getAttribute - the week CLDR has for a region

#include "core/core_exception.h"                 // ibCoreException - the refusals
#include "core/localization/dictionary.h"   // _() - the refusals' words
#include "core/localization/locale.h"       // ibLanguageOf - a language ICU has data for

namespace {

// The first day CLDR has for `language`'s region, Monday 1. A calendar is opened on universal time: the week is the
// region's, not a zone's.
unsigned Read(const ibString& language)
{
	if (ibLanguageOf(language).IsEmpty())
		ibCoreException::Error(_("The language '%s' is not known"), language);

	const std::string locale = language.ToUTF8() + "@calendar=gregorian";
	UErrorCode status = U_ZERO_ERROR;
	icu::LocalUCalendarPointer calendar(ucal_open(u"UTC", 3, locale.c_str(), UCAL_GREGORIAN, &status));
	if (U_FAILURE(status))
		ibCoreException::Error(_("The language '%s' is not known"), language);
	const int32_t sundayFirst = ucal_getAttribute(calendar.getAlias(), UCAL_FIRST_DAY_OF_WEEK);   // UCAL_SUNDAY 1 … 7
	return static_cast<unsigned>((sundayFirst + 5) % 7 + 1);
}

} // namespace

unsigned ibFirstWeekDay(const ibString& language)
{
	// …KEPT FOR THE PROCESS: a calendar asks it whenever it lays out a month, and asking is opening a calendar.
	static std::mutex s_mutex;
	static std::map<ibString, unsigned> s_days;

	const ibString asked = language.IsEmpty() ? ibString(ibT("en")) : language;
	std::lock_guard<std::mutex> lock(s_mutex);
	auto found = s_days.find(asked);
	if (found == s_days.end())
		found = s_days.emplace(asked, Read(asked)).first;
	return found->second;
}
