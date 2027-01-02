#ifndef __CORE_NUMBER_SEPARATOR_H__
#define __CORE_NUMBER_SEPARATOR_H__

// ⭐ THE SEPARATORS A LANGUAGE WRITES A NUMBER WITH - CLDR's, by ICU: "1 234,5" in Russian, "1,234.5" in English,
// "1.234,5" in German. Those of the Latin digits the engine writes, whatever digits the language's region keeps.

#include "core/core.h"      // CORE_API
#include "core/fnumber.h"   // ibNumber
#include "core/fstring.h"   // ibString, ibChar
#include "core/localization/dictionary.h"   // ibDictionary::Source - whose language the thread's numbers take

// The character between the whole and the fraction in `language` - "ru", "en_US", "de-DE"; empty is English, the
// engine's own words untranslated. A language ICU has no data for is refused - its root would answer, a separator of
// no language - and so is a separator of more than one character, which a format cannot write.
CORE_API ibChar ibDecimalSeparator(const ibString& language);
// …and the one between the groups of digits: a no-break space in Russian, a comma in English.
CORE_API ibChar ibGroupSeparator(const ibString& language);

// ⭐ WHOSE LANGUAGE THE THREAD'S NUMBERS TAKE - its base's, one for everybody in it (Max, 2027-01-02). Not the person's: the
// same line of a module would read `12,5` as 12.5 for one of them and as 125 for another. Installed by the backend beside
// ibDictionary::SetSource and taken out with null. Answers the source that was in place.
CORE_API ibDictionary::Source ibSetNumberSource(ibDictionary::Source source);
// …and the process's, of a thread whose source answers nothing: a client's, as its base says it. A file base is served in
// the client's own process, so each keeps to its own. Empty, or what names no language - the language the thread speaks.
CORE_API void ibSetProcessNumberLanguage(const ibString& language);

// THE SAME OF THE LANGUAGE THE THREAD'S NUMBERS TAKE; English where there is none. A language ICU has no data for has a
// point and a no-break space: asked per cell, these refuse nothing. Kept per thread for the language they last answered.
CORE_API ibChar ibDecimalSeparator();
CORE_API ibChar ibGroupSeparator();

// ⭐ A TEXT READ AS THE NUMBER IT SHOWS (#955) - the whole of it, blanks around it aside, or no number. As the language the
// thread's numbers take writes one: its group separator is passed over wherever it stands but at the end, its decimal one is
// the point. Else as a literal, with a point. So `12,5` is 12.5 in Ukrainian and 125 in English, where a comma divides the
// digits, and `12.5` is 12.5 in both. What a person was shown or typed is read here; a file, a query, another program write
// a point, and theirs is ibNumber::FromString.
CORE_API bool ibNumberFromString(const ibString& text, ibNumber& number);

#endif // __CORE_NUMBER_SEPARATOR_H__
