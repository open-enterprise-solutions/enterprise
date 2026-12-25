#ifndef __CORE_LOCALE_H__
#define __CORE_LOCALE_H__

// THE PROCESS'S LOCALE - what wxLocale / wxUILocale did for the engine, carried over without wx: a language read by any
// of its names, the language the system speaks, and the C library's locale set to a language - the languages ICU's data
// has, named as ICU names them (locale.cpp). The engine's own words are not this: they are ibDictionary's
// (dictionary.h), one set per language, chosen per thread. The C library's locale is the process's - the separator
// printf writes (fnumber.cpp); a letter and its case are not its but Unicode's (fstring.h, character.cpp) - in "C"
// glibc knows no Cyrillic letter.

#include "core/core.h"

// The language of a locale's name, as ICU reads it: "ru" for "ru_RU.UTF-8" and "ru-RU", "fil" for "fil_PH", "sr" for
// "sr_Latn_RS". Empty for a name that names no language ICU has data for (language.cpp).
CORE_API ibString ibLanguageOf(const ibString& locale);

// The language the user wants an interface in, as ICU names it ("ru_RU", "sr_Latn_RS") - wxUILocale::GetSystemLanguage:
// the first of the languages the user prefers that ICU has (on Windows the settings' list, then the system's interface
// languages; elsewhere LC_ALL, else LC_MESSAGES, else LANG, then LANGUAGE's list, and en_US when none of them names one
// - "C" and "POSIX" name none); on Windows, none of them - the user's default locale. Empty when that is unknown too.
CORE_API ibString ibSystemLanguage();

// The C library's locale for the process set to a language named any way - POSIX ("ru_RU", "ru_RU.UTF-8",
// "sr_RS@latin", "ru"), BCP 47 ("ru-RU"), in English ("Russian", "Russian (Russia)"); "C" and "POSIX" are en_US - what
// wxLocale::Init did. A language alone is set with the region CLDR finds most likely for it ("ru" as ru_RU, "en" as
// en_US); by that name first, then by its English names and code page on Windows, and elsewhere as wxSetlocaleTryAll
// tries it - the UTF-8 forms first, then as named, then without the region, then glibc's old ISO 639 codes. Answers the
// name it was set by, as ICU names it ("ru_RU", "sr_Latn_RS"); empty when ICU has no data for the language or the
// machine has none of its forms, and the locale is then as it was. An empty language is the machine's own (setlocale
// ""), answered as ibSystemLanguage names it, "C" when ICU does not know it.
CORE_API ibString ibSetLocale(const ibString& language);

// THE PROCESS'S LANGUAGE SETTLED - the C library's locale (ibSetLocale) and the language the engine's own words speak
// where a thread's source answers nothing (ibDictionary::SetProcessLanguage). The C library's: the one wanted, when this
// machine can set it; nothing wanted, or a wish the machine cannot grant, the machine's own; US English where even that
// cannot be set. The language: the one wanted whenever ICU has data for it - the catalogs and the calendar's names do
// not ask the C library - else the C library's. A wish not granted is no refusal - the journal says which was set
// instead. Answers the language, as ibSetLocale names one; empty when not even US English can be set, and then nothing
// is changed. A base's process settles it as its
// first base opens (ibApplicationHost::InitLocale), the launcher as it starts.
CORE_API ibString ibSetProcessLocale(const ibString& wanted);

#endif // __CORE_LOCALE_H__
