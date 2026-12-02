#ifndef __CORE_CALENDAR_NAME_H__
#define __CORE_CALENDAR_NAME_H__

// ⭐ THE CALENDAR'S NAMES - a month's and a weekday's, as the language says them: CLDR's, by ICU, not the catalog's
// words. The Gregorian calendar's, whatever calendar the language's region keeps: the engine's dates are Gregorian.

#include "core/core.h"      // CORE_API
#include "core/fstring.h"   // ibString

// Which name - the forms ibDateTime says (fdatetime.h).
enum class ibCalendarNameForm {
	Month,           // standalone: "январь", "January"
	MonthGenitive,   // as it stands after a day, "13 января": a language without cases says the standalone one
	MonthShort,      // "янв.", "Jan"
	WeekDay,         // "вторник", "Tuesday"
	WeekDayShort,    // "вт", "Tue"
	AmPm             // the half of the day on a 12-hour clock: "AM", "PM"
};

// The name in `language` - "ru", "ru_RU", "ru-RU"; empty is English, the engine's own words untranslated. A month
// 1..12, a weekday 1..7, Monday first, a half of the day 1 before noon and 2 after; empty outside. A language ICU has
// no data for is refused: its root would answer "M01".
CORE_API ibString ibCalendarName(ibCalendarNameForm form, unsigned index, const ibString& language);

#endif // __CORE_CALENDAR_NAME_H__
