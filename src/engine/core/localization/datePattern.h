#ifndef __CORE_DATE_PATTERN_H__
#define __CORE_DATE_PATTERN_H__

// ⭐ THE DATE PATTERN A LANGUAGE WRITES - CLDR's, by ICU, not one pattern for every language: the fields asked for, in
// the order, the widths and with the words between them the language puts them in.

#include "core/core.h"      // CORE_API
#include "core/fstring.h"   // ibString

// The pattern `language` writes for a skeleton, CLDR's: `yMMdd` the date in digits, `yMMMMd` the long date, `jms` the
// time on the clock the language keeps. It comes back in the engine's letters (formatString.cpp, WriteDate): a year in
// full `yyyy`, a weekday `ddd` / `dddd`, AM or PM `tt`. `language` - "ru", "en_US", "ru-RU"; empty is English, the
// engine's own words untranslated. A language ICU has no data for is refused - its root would answer, a pattern of no
// language - and so is a field the engine's letters cannot write. The Gregorian calendar's, as the engine's dates are.
CORE_API ibString ibDatePattern(const ibString& skeleton, const ibString& language);

#endif // __CORE_DATE_PATTERN_H__
