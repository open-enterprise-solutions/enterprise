#include "core/localization/numberInWords.h"

#include <algorithm>   // std::find_if - a key among the categories
#include <cstring>     // std::strcmp - the locale ICU answered by
#include <map>         // what a thread keeps of a language's writers
#include <optional>
#include <string>
#include <utility>
#include <vector>

// ICU's C interface - this file and the other ICU doors of localization/ (core.vcxproj, core/CMakeLists.txt): its
// headers, and its static build's definition, U_STATIC_IMPLEMENTATION.
#include "unicode/ucasemap.h"          // ucasemap_toTitle - the capital, as the language writes it
#include "unicode/uformattednumber.h"  // UFormattedNumber - a number as written, which a plural category is read from
#include "unicode/uloc.h"              // the locale names, the languages ICU has data for
#include "unicode/unum.h"              // UNUM_SPELLOUT - the number in words
#include "unicode/unumberformatter.h"  // unumf_* - the number written in full
#include "unicode/upluralrules.h"      // uplrules_* - the plural category

#include "core/core_exception.h"                 // ibCoreException - the refusals
#include "core/formatString.h"              // ibFormatString - the subject's pairs, read as a format's
#include "core/localization/dictionary.h"   // _() - the refusals' words
#include "core/localization/locale.h"       // ibLanguageOf - a language ICU has data for

namespace {

// THE CATEGORIES CLDR NAMES - each the key of a noun's form after a whole number, and, prefixed, after a fraction.
const std::pair<const ibChar*, const ibChar*> kCategories[] = {
	{ ibT("zero"), ibT("fractionZero") }, { ibT("one"), ibT("fractionOne") }, { ibT("two"), ibT("fractionTwo") },
	{ ibT("few"), ibT("fractionFew") }, { ibT("many"), ibT("fractionMany") }, { ibT("other"), ibT("fractionOther") },
};

// A noun's forms, each by the category it follows.
using NounForms = std::vector<std::pair<ibString, ibString>>;

// WHAT THE FORMAT ASKS OF THE WORDS - its codes past L.
struct SpelloutStyle {
	bool m_fractionInWords = false;   // FS - the fraction in words, not digits
	bool m_verbose = false;           // AU - the language's verbose form: "one hundred and twenty-three"
};

// A flag of the format - on when named bare or `true`, off when `false`.
bool FlagOf(const ibString& code, const ibString& value)
{
	if (value.IsEmpty() || value.IsSameAs(ibT("true")))
		return true;
	if (value.IsSameAs(ibT("false")))
		return false;
	ibCoreException::Error(_("NumberInWords: %s is true or false, not '%s'"), code, value);
}

// The format's codes past L: FS and AU are the words' own; a number's or a date's code has no meaning here.
SpelloutStyle StyleOf(const ibFormatString& format)
{
	ibFormatString others = format;
	others.m_date.m_language.reset();
	others.m_other.clear();
	if (!others.Render().IsEmpty())
		ibCoreException::Error(_("NumberInWords: the format has no code '%s'"), others.Render());

	SpelloutStyle style;
	for (const auto& [code, value] : format.m_other) {
		if (code.IsSameAs(ibT("FS")))
			style.m_fractionInWords = FlagOf(code, value);
		else if (code.IsSameAs(ibT("AU")))
			style.m_verbose = FlagOf(code, value);
		else
			ibCoreException::Error(_("NumberInWords: the format has no code '%s'"), code);
	}
	return style;
}

// The language as ICU names it ("ru-RU" is "ru_RU"), refused when ICU has no data for it (ibLanguageOf).
std::string LocaleOf(const ibString& language)
{
	char locale[ULOC_FULLNAME_CAPACITY];
	UErrorCode status = U_ZERO_ERROR;
	uloc_canonicalize(language.ToUTF8().c_str(), locale, ULOC_FULLNAME_CAPACITY, &status);
	if (U_FAILURE(status) || status == U_STRING_NOT_TERMINATED_WARNING || ibLanguageOf(language).IsEmpty())
		ibCoreException::Error(_("NumberInWords: the language '%s' is not known"), language);
	return locale;
}

// A TEXT ICU WRITES - into room for `guess` characters, and again into the room it answers it needs. Empty when the
// call fails; `status` says so.
template <class Write>
std::u16string Written(Write write, UErrorCode& status, size_t guess = 128)
{
	std::u16string text(guess, u'\0');
	int32_t length = write(text.data(), static_cast<int32_t>(text.size()), &status);
	if (status == U_BUFFER_OVERFLOW_ERROR) {
		status = U_ZERO_ERROR;
		text.resize(length);
		length = write(text.data(), length, &status);
	}
	text.resize(U_SUCCESS(status) ? length : 0);
	return text;
}

// WHAT A LANGUAGE'S NUMBER IN WORDS IS WRITTEN WITH - each opened in a thread the first time it is asked there, and kept
// for the thread: opening reads ICU's rules (a spellout's are a text it parses), a report spells a sum per row, and
// what a thread keeps for itself it asks without a lock.
struct Writers {
	std::map<std::u16string, icu::LocalUNumberFormatPointer> m_spellers;   // by rule set; none named - the default
	icu::LocalUNumberFormatterPointer m_inFull;   // the number written in full, which a plural category is read from
	icu::LocalUPluralRulesPointer m_plurals;      // the language's plural categories
	icu::LocalUCaseMapPointer m_capitals;         // the capital a sentence starts with
};

Writers& WritersOf(const std::string& locale)
{
	thread_local std::map<std::string, Writers> t_writers;
	return t_writers[locale];
}

// THE LANGUAGE'S SPELLOUT, its rule set the one asked for - a noun's gender ("m", "f", "n") and, with AU, the verbose
// form. A language whose numbers have genders has a rule set per gender it knows ("%spellout-cardinal-feminine"); one
// whose numbers have none spells every noun's count alike ("%spellout-cardinal"); the verbose form is the same name
// with "-verbose" after it. Nothing asked - the language's default. Refused: a language whose words for a number ICU
// has not (its root's rules would write digits), a gender or a verbose form the language has not.
const UNumberFormat* SpellerOf(const std::string& locale, const ibString& language, const ibString& gender,
	const SpelloutStyle& style)
{
	std::map<std::u16string, icu::LocalUNumberFormatPointer>& spellers = WritersOf(locale).m_spellers;
	icu::LocalUNumberFormatPointer& standard = spellers[std::u16string()];
	if (standard.isNull()) {
		UErrorCode status = U_ZERO_ERROR;
		icu::LocalUNumberFormatPointer speller(unum_open(UNUM_SPELLOUT, nullptr, 0, locale.c_str(), nullptr, &status));
		const char* valid = U_SUCCESS(status) ? unum_getLocaleByType(speller.getAlias(), ULOC_VALID_LOCALE, &status) : nullptr;
		if (U_FAILURE(status) || valid == nullptr || *valid == '\0' || std::strcmp(valid, "root") == 0)
			ibCoreException::Error(_("NumberInWords: '%s' has no words for a number"), language);
		standard = std::move(speller);
	}
	if (gender.IsEmpty() && !style.m_verbose)
		return standard.getAlias();

	const char16_t* genderPart = nullptr;
	if (!gender.IsEmpty()) {
		genderPart = gender.IsSameAs(ibT("m")) ? u"-masculine"
			: gender.IsSameAs(ibT("f")) ? u"-feminine"
			: gender.IsSameAs(ibT("n")) ? u"-neuter"
			: nullptr;
		if (genderPart == nullptr)
			ibCoreException::Error(_("NumberInWords: a gender is m, f or n, not '%s'"), gender);
	}

	// ";%a;%b;" - the public rule sets, each between semicolons
	UErrorCode status = U_ZERO_ERROR;
	const std::u16string list = u";" + Written([&standard](UChar* text, int32_t room, UErrorCode* written) {
		return unum_getTextAttribute(standard.getAlias(), UNUM_PUBLIC_RULESETS, text, room, written);
	}, status, 1024);
	if (U_FAILURE(status))
		ibCoreException::Error(_("NumberInWords: '%s' has no words for a number"), language);
	const auto has = [&list](const std::u16string& name) { return list.find(u";" + name + u";") != std::u16string::npos; };

	std::u16string ruleSet = u"%spellout-cardinal";
	const bool gendered = has(ruleSet + u"-masculine") || has(ruleSet + u"-feminine") || has(ruleSet + u"-neuter");
	if (gendered && genderPart != nullptr) {
		ruleSet += genderPart;
		if (!has(ruleSet))
			ibCoreException::Error(_("NumberInWords: '%s' has no gender '%s' for a number"), language, gender);
	}
	if (style.m_verbose) {
		ruleSet += u"-verbose";
		if (!has(ruleSet))
			ibCoreException::Error(_("NumberInWords: '%s' has no verbose form of a number (AU)"), language);
	}
	else if (!has(ruleSet)) {
		return standard.getAlias();   // numbers with neither genders nor a cardinal rule set: the default
	}
	icu::LocalUNumberFormatPointer& chosen = spellers[ruleSet];
	if (chosen.isNull()) {
		icu::LocalUNumberFormatPointer speller(unum_open(UNUM_SPELLOUT, nullptr, 0, locale.c_str(), nullptr, &status));
		unum_setTextAttribute(speller.getAlias(), UNUM_DEFAULT_RULESET, ruleSet.c_str(), static_cast<int32_t>(ruleSet.size()), &status);
		if (U_FAILURE(status))
			ibCoreException::Error(_("NumberInWords: '%s' has no words for a number"), language);
		chosen = std::move(speller);
	}
	return chosen.getAlias();
}

// The number in words, lower case - its exact digits, not a double's.
ibString Spelled(const UNumberFormat* speller, const ibNumber& number, const ibString& language)
{
	const std::string digits = number.ToString().ToUTF8();
	UErrorCode status = U_ZERO_ERROR;
	const std::u16string text = Written([&](UChar* out, int32_t room, UErrorCode* written) {
		return unum_formatDecimal(speller, digits.data(), static_cast<int32_t>(digits.size()), out, room, nullptr, written);
	}, status);
	if (U_FAILURE(status))
		ibCoreException::Error(_("NumberInWords: %s could not be spelled in '%s'"), number.ToString(), language);
	return ibString(text.data(), text.size());
}

// The form a noun takes after the count - the one named for its plural category, read from the count written in full:
// its fraction digits count too.
const ibString& FormAfter(const ibNumber& count, const NounForms& forms, const std::string& locale, const ibString& language)
{
	const std::string digits = count.ToString().ToUTF8();
	Writers& writers = WritersOf(locale);
	UErrorCode status = U_ZERO_ERROR;
	if (writers.m_inFull.isNull()) {
		icu::LocalUNumberFormatterPointer inFull(unumf_openForSkeletonAndLocale(u"precision-unlimited", -1, locale.c_str(), &status));
		if (U_SUCCESS(status))
			writers.m_inFull = std::move(inFull);
	}
	if (writers.m_plurals.isNull() && U_SUCCESS(status)) {
		icu::LocalUPluralRulesPointer plurals(uplrules_open(locale.c_str(), &status));
		if (U_SUCCESS(status))
			writers.m_plurals = std::move(plurals);
	}
	icu::LocalUFormattedNumberPointer written(unumf_openResult(&status));
	unumf_formatDecimal(writers.m_inFull.getAlias(), digits.data(), static_cast<int32_t>(digits.size()), written.getAlias(), &status);
	const std::u16string category16 = Written([&](UChar* out, int32_t room, UErrorCode* selected) {
		return uplrules_selectFormatted(writers.m_plurals.getAlias(), written.getAlias(), out, room, selected);
	}, status, 8);
	if (U_FAILURE(status))
		ibCoreException::Error(_("NumberInWords: the plural category of %s in '%s' could not be found"), count.ToString(), language);

	const ibString category(category16.data(), category16.size());
	for (const auto& [named, form] : forms) {
		if (named == category)
			return form;
	}
	ibCoreException::Error(_("NumberInWords: %s is '%s' in '%s', and the subject names no form for it"),
		count.ToString(), category, language);
}

// A NEGATIVE AMOUNT'S MINUS, as the language puts it before a number: what -1 is spelled with more than 1 ("минус один"
// less "один"). Its whole part is spelled without its sign, and would lose it when it is zero (-0.50).
ibString MinusOf(const UNumberFormat* speller, const ibString& language)
{
	const ibString one = Spelled(speller, ibNumber(1), language);
	ibString minus;
	if (!Spelled(speller, ibNumber(-1), language).EndsWith(one, &minus) || minus.IsEmpty())
		ibCoreException::Error(_("NumberInWords: '%s' puts no minus before a number"), language);
	return minus;
}

// The text with its first letter as the language writes it at the start of a sentence ("İki" in "tr"), the rest kept.
// The whole text titled as one word: no break rules asked for, which the core's data leaves out (icu-data-filter.json).
ibString Capitalized(const ibString& text, const std::string& locale, const ibString& language)
{
	Writers& writers = WritersOf(locale);
	UErrorCode status = U_ZERO_ERROR;
	if (writers.m_capitals.isNull()) {
		icu::LocalUCaseMapPointer capitals(ucasemap_open(locale.c_str(), U_TITLECASE_WHOLE_STRING | U_TITLECASE_NO_LOWERCASE, &status));
		if (U_SUCCESS(status))
			writers.m_capitals = std::move(capitals);
	}
	const std::u16string titled = Written([&](UChar* out, int32_t room, UErrorCode* written) {
		return ucasemap_toTitle(writers.m_capitals.getAlias(), out, room, text.c_str(), static_cast<int32_t>(text.Len()), written);
	}, status, text.Len() + 4);
	if (U_FAILURE(status))
		ibCoreException::Error(_("NumberInWords: the text could not be capitalized in '%s'"), language);
	return ibString(titled.data(), titled.size());
}

} // namespace

ibString ibNumberInWords(const ibNumber& number, const ibFormatString& format, const ibString& subject)
{
	const ibString language = format.m_date.m_language.value_or(ibString());
	const std::string locale = LocaleOf(language);
	const SpelloutStyle style = StyleOf(format);

	// The subject's pairs: a format's own code is a key it has not either.
	ibFormatString pairs = ibFormatString::Parse(subject);
	const std::vector<std::pair<ibString, ibString>> named = std::move(pairs.m_other);
	pairs.m_other.clear();
	if (!pairs.Render().IsEmpty())
		ibCoreException::Error(_("NumberInWords: the subject has no key '%s'"), pairs.Render());

	ibString gender, fractionGender;
	NounForms forms, fractionForms;
	std::optional<long> digits;
	for (const auto& [key, text] : named) {
		if (key.IsSameAs(ibT("gender"))) {
			gender = text;
			continue;
		}
		if (key.IsSameAs(ibT("fractionGender"))) {
			fractionGender = text;
			continue;
		}
		if (key.IsSameAs(ibT("digits"))) {
			long count = 0;
			// 0 is a currency with no fraction at all (ISO 4217's exponent 0: the yen, the won) - said whole
			if (!text.ToLong(&count) || count < 0)
				ibCoreException::Error(_("NumberInWords: digits is a whole number from 0, not '%s'"), text);
			digits = count;
			continue;
		}
		const auto category = std::find_if(std::begin(kCategories), std::end(kCategories),
			[&key](const auto& keys) { return key.IsSameAs(keys.first) || key.IsSameAs(keys.second); });
		if (category == std::end(kCategories))
			ibCoreException::Error(_("NumberInWords: the subject has no key '%s'"), key);
		(key.IsSameAs(category->first) ? forms : fractionForms).emplace_back(category->first, text);
	}

	const UNumberFormat* const speller = SpellerOf(locale, language, gender, style);
	ibString words;
	if (!digits.has_value() && fractionForms.empty()) {
		// the number whole, its sign and its fraction in words
		words = Spelled(speller, number, language);
		if (!forms.empty())
			words += ibT(" ") + FormAfter(number.Abs(), forms, locale, language);
	}
	else {
		// the whole part in words, the fraction as many digits as named - 0.05 is "05" - or, with FS, in words in its
		// noun's gender
		const int fractionDigits = static_cast<int>(digits.value_or(2));
		// …and with no digits there is no fraction to name: its forms would be a noun for nothing
		if (fractionDigits == 0 && !fractionForms.empty())
			ibCoreException::Error(_("NumberInWords: digits=0 has no fraction, so the subject names no fraction's forms"));
		const ibNumber amount = number.Round(fractionDigits);
		const ibNumber whole = amount.Abs().Trunc();

		words = Spelled(speller, whole, language);
		if (!forms.empty())
			words += ibT(" ") + FormAfter(whole, forms, locale, language);
		if (fractionDigits > 0) {
			ibNumber fraction = amount.Abs() - whole;
			fraction.ShiftDecimal(fractionDigits);
			ibString fractionText = fraction.ToString();
			fractionText.Pad(static_cast<size_t>(fractionDigits) - fractionText.Len(), ibT('0'), false);
			if (style.m_fractionInWords)
				fractionText = Spelled(SpellerOf(locale, language, fractionGender, style), fraction, language);
			words += ibT(" ") + fractionText;
			if (!fractionForms.empty())
				words += ibT(" ") + FormAfter(fraction, fractionForms, locale, language);
		}
		if (amount.IsSign() && !amount.IsZero())
			words = MinusOf(speller, language) + words;
	}
	return Capitalized(words, locale, language);
}
