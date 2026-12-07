#include "core/localization/calendarName.h"

#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <string>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/udat.h"   // udat_open, udat_getSymbols - the names CLDR has

#include "core/core_exception.h"                 // ibCoreException - a language refused
#include "core/localization/dictionary.h"   // _() - the refusal's words
#include "core/localization/locale.h"       // ibLanguageOf - a language ICU has data for

namespace {

// A LANGUAGE'S NAMES, read once: every month's in its three forms, every weekday's in two, Monday first, and the two
// halves of the day.
struct CalendarNames {
	std::array<ibString, 12> m_month, m_monthGenitive, m_monthShort;
	std::array<ibString, 7>  m_weekDay, m_weekDayShort;
	std::array<ibString, 2>  m_amPm;
};

// The names CLDR has for `language` - its Gregorian calendar's.
CalendarNames Read(const ibString& language)
{
	if (ibLanguageOf(language).IsEmpty())
		ibCoreException::Error(_("The language '%s' is not known"), language);

	const std::string locale = language.ToUTF8() + "@calendar=gregorian";
	UErrorCode status = U_ZERO_ERROR;
	icu::LocalUDateFormatPointer format(udat_open(UDAT_PATTERN, UDAT_PATTERN, locale.c_str(), u"GMT", -1, u"", 0, &status));
	if (U_FAILURE(status))
		ibCoreException::Error(_("The language '%s' is not known"), language);

	const auto name = [&format, &status](UDateFormatSymbolType type, int32_t index) {
		std::u16string text(16, u'\0');
		int32_t length = udat_getSymbols(format.getAlias(), type, index, text.data(), static_cast<int32_t>(text.size()), &status);
		if (status == U_BUFFER_OVERFLOW_ERROR) {
			status = U_ZERO_ERROR;
			text.resize(length);
			length = udat_getSymbols(format.getAlias(), type, index, text.data(), length, &status);
		}
		return U_SUCCESS(status) ? ibString(text.data(), static_cast<size_t>(length)) : ibString();
	};

	CalendarNames names;
	for (int32_t month = 0; month < 12; ++month) {
		names.m_month[month] = name(UDAT_STANDALONE_MONTHS, month);
		names.m_monthGenitive[month] = name(UDAT_MONTHS, month);
		names.m_monthShort[month] = name(UDAT_STANDALONE_SHORT_MONTHS, month);
	}
	// ICU counts the week from Sunday, 1: Monday is its 2, Sunday the engine's 7.
	for (int32_t weekDay = 1; weekDay <= 7; ++weekDay) {
		names.m_weekDay[weekDay - 1] = name(UDAT_STANDALONE_WEEKDAYS, weekDay % 7 + 1);
		names.m_weekDayShort[weekDay - 1] = name(UDAT_STANDALONE_SHORT_WEEKDAYS, weekDay % 7 + 1);
	}
	for (int32_t half = 0; half < 2; ++half)
		names.m_amPm[half] = name(UDAT_AM_PMS, half);
	if (U_FAILURE(status))
		ibCoreException::Error(_("The language '%s' is not known"), language);
	return names;
}

// …KEPT FOR THE PROCESS: a report says a name per row, and reading them is opening a formatter.
const CalendarNames& NamesOf(const ibString& language)
{
	static std::mutex s_mutex;
	static std::map<ibString, std::unique_ptr<const CalendarNames>> s_names;
	std::lock_guard<std::mutex> lock(s_mutex);
	auto found = s_names.find(language);
	if (found == s_names.end())
		found = s_names.emplace(language, std::make_unique<const CalendarNames>(Read(language))).first;
	return *found->second;
}

} // namespace

ibString ibCalendarName(ibCalendarNameForm form, unsigned index, const ibString& language)
{
	const unsigned count = form == ibCalendarNameForm::WeekDay || form == ibCalendarNameForm::WeekDayShort ? 7u
		: form == ibCalendarNameForm::AmPm ? 2u : 12u;
	if (index < 1 || index > count)
		return ibString();

	const CalendarNames& names = NamesOf(language.IsEmpty() ? ibString(ibT("en")) : language);
	switch (form) {
	case ibCalendarNameForm::Month:         return names.m_month[index - 1];
	case ibCalendarNameForm::MonthGenitive: return names.m_monthGenitive[index - 1];
	case ibCalendarNameForm::MonthShort:    return names.m_monthShort[index - 1];
	case ibCalendarNameForm::WeekDay:       return names.m_weekDay[index - 1];
	case ibCalendarNameForm::WeekDayShort:  return names.m_weekDayShort[index - 1];
	case ibCalendarNameForm::AmPm:          return names.m_amPm[index - 1];
	}
	return ibString();
}
