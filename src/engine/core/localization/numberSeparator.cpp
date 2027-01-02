#include "core/localization/numberSeparator.h"

#include <map>
#include <mutex>
#include <string>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/unum.h"   // unum_open, unum_getSymbol - the symbols CLDR has for a number

#include "core/core_exception.h"                 // ibCoreException - the refusals
#include "core/localization/dictionary.h"   // _() - the refusals' words
#include "core/localization/locale.h"       // ibLanguageOf - a language ICU has data for

namespace {

// A LANGUAGE'S TWO SEPARATORS, read once.
struct NumberSeparators {
	ibChar m_decimal;
	ibChar m_group;
};

// The separators CLDR has for `language` - its Latin digits' (`@numbers=latn`): a language whose region keeps digits of
// its own (Arabic) separates those with other characters.
NumberSeparators Read(const ibString& language)
{
	if (ibLanguageOf(language).IsEmpty())
		ibCoreException::Error(_("The language '%s' is not known"), language);

	const std::string locale = language.ToUTF8() + "@numbers=latn";
	UErrorCode status = U_ZERO_ERROR;
	icu::LocalUNumberFormatPointer format(unum_open(UNUM_DECIMAL, nullptr, 0, locale.c_str(), nullptr, &status));
	if (U_FAILURE(status))
		ibCoreException::Error(_("The language '%s' is not known"), language);

	const auto symbol = [&](UNumberFormatSymbol which) {
		char16_t text[8] = {};
		const int32_t length = unum_getSymbol(format.getAlias(), which, text, 8, &status);
		if (U_FAILURE(status) || length != 1)
			ibCoreException::Error(_("The language '%s' separates a number with more than one character"), language);
		return static_cast<ibChar>(text[0]);
	};
	return { symbol(UNUM_DECIMAL_SEPARATOR_SYMBOL), symbol(UNUM_GROUPING_SEPARATOR_SYMBOL) };
}

// …KEPT FOR THE PROCESS: a report formats a number per cell, and asking is opening a formatter.
NumberSeparators SeparatorsOf(const ibString& language)
{
	static std::mutex s_mutex;
	static std::map<ibString, NumberSeparators> s_separators;

	const ibString asked = language.IsEmpty() ? ibString(ibT("en")) : language;
	std::lock_guard<std::mutex> lock(s_mutex);
	auto found = s_separators.find(asked);
	if (found == s_separators.end())
		found = s_separators.emplace(asked, Read(asked)).first;
	return found->second;
}

} // namespace

ibChar ibDecimalSeparator(const ibString& language)
{
	return SeparatorsOf(language).m_decimal;
}

ibChar ibGroupSeparator(const ibString& language)
{
	return SeparatorsOf(language).m_group;
}

ibChar ibThreadDecimalSeparator()
{
	const ibDictionary* const set = ibDictionary::ForThisThread();
	if (set == nullptr)
		return ibT('.');
	// A set lives as long as the process (ForLanguage), so its address names its language. Kept in what is trivially
	// destroyed: a value may be presented from a static destructor.
	thread_local const ibDictionary* t_set = nullptr;
	thread_local ibChar t_separator = ibT('.');
	if (set != t_set) {
		ibChar separator = ibT('.');
		try {
			separator = ibDecimalSeparator(set->GetLanguage());
		}
		catch (const ibCoreException&) {
			// a language of catalogs alone, which ICU does not know: the engine's own point
		}
		t_set = set;
		t_separator = separator;
	}
	return t_separator;
}
