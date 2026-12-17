#ifndef __CORE_NUMBER_IN_WORDS_H__
#define __CORE_NUMBER_IN_WORDS_H__

// ⭐ THE NUMBER IN WORDS - as its language spells it, by ICU's rules, not a table of the engine's words. ICU is static in
// the core and its data inside core.dll (localization/icu), its headers included by localization's own files alone.

#include "core/core.h"      // CORE_API
#include "core/fnumber.h"   // ibNumber - the number spelled
#include "core/fstring.h"   // ibString

class ibFormatString;       // core/formatString.h - the format: L, FS, AU

// The number in words, its first letter a capital. The format names the language in L - "ru", "ru_RU", "ru-RU" - and
// a language ICU has no data for is refused: its root would answer, rules of no language. FS writes the fraction in
// words, AU the verbose form a language may have ("one hundred and twenty-three"); each on when named bare or `true`.
//
// The subject names the noun counted, as a format's pairs (core/formatString.h): ONE FORM PER PLURAL CATEGORY, the same
// keys in every language - `one=рубль; few=рубля; many=рублей` in "ru", `one=dollar; other=dollars` in "en", and a
// language's own category its form too (lv's `zero`, after 10, 20, 30); `gender=m|f|n`, the noun's, which the number
// agrees with ("двадцать одна копейка"). The fraction is written when the subject names it - its `digits` (2 unless
// named) or its noun's forms, the same keys prefixed (`fractionOne=копейка; …`, `fractionGender`): the number rounded
// to those digits, the fraction as digits (in words with FS), its noun chosen by the fraction's own category; `digits=0`
// a currency with no fraction (the yen), the number rounded and said whole, and no fraction's forms. Else the
// number is spelled whole, its sign and its fraction in words, and the noun after it takes its category's form ("одна
// целая пять десятых рубля", `other`). An empty subject - the number alone.
//
// A code or a key it does not know, a gender or a verbose form the language has not, a category given no form -
// refused, not guessed.
CORE_API ibString ibNumberInWords(const ibNumber& number, const ibFormatString& format, const ibString& subject);

#endif // __CORE_NUMBER_IN_WORDS_H__
