#ifndef __CORE_NUMBER_SEPARATOR_H__
#define __CORE_NUMBER_SEPARATOR_H__

// ⭐ THE SEPARATORS A LANGUAGE WRITES A NUMBER WITH - CLDR's, by ICU: "1 234,5" in Russian, "1,234.5" in English,
// "1.234,5" in German. Those of the Latin digits the engine writes, whatever digits the language's region keeps.

#include "core/core.h"      // CORE_API
#include "core/fstring.h"   // ibString, ibChar

// The character between the whole and the fraction in `language` - "ru", "en_US", "de-DE"; empty is English, the
// engine's own words untranslated. A language ICU has no data for is refused - its root would answer, a separator of
// no language - and so is a separator of more than one character, which a format cannot write.
CORE_API ibChar ibDecimalSeparator(const ibString& language);
// …and the one between the groups of digits: a no-break space in Russian, a comma in English.
CORE_API ibChar ibGroupSeparator(const ibString& language);
// …THE DECIMAL SEPARATOR OF THE LANGUAGE THE THREAD SPEAKS (ibDictionary::ForThisThread: its session's, else the
// process's), the one its dates are written in: a comma in Ukrainian. A point where it speaks none, and where it speaks one
// ICU has no data for - asked per cell, it refuses nothing. Kept per thread for the language it last answered.
CORE_API ibChar ibThreadDecimalSeparator();

#endif // __CORE_NUMBER_SEPARATOR_H__
