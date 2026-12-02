#ifndef __CORE_FIRST_WEEK_DAY_H__
#define __CORE_FIRST_WEEK_DAY_H__

// ⭐ THE DAY A LANGUAGE'S WEEK STARTS ON - CLDR's, by ICU, for the region the language names, else the one it is most
// likely spoken in: Monday in Russian, Sunday in English (en_US). The Gregorian calendar's week.

#include "core/core.h"      // CORE_API
#include "core/fstring.h"   // ibString

// The first day of the week in `language` - "ru", "en_US", "ru-RU"; empty is English, the engine's own words
// untranslated - numbered as the calendar's names number it (calendarName.h): 1..7, Monday first. A language ICU has no
// data for is refused - its root would answer, a week of no language.
CORE_API unsigned ibFirstWeekDay(const ibString& language);

#endif // __CORE_FIRST_WEEK_DAY_H__
