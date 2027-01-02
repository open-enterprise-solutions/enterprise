#include "core/localization/numberSeparator.h"

#include <atomic>
#include <map>
#include <mutex>
#include <string>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/unum.h"   // unum_open, unum_getSymbol - the symbols CLDR has for a number

#include "core/core_exception.h"            // ibCoreException - the refusals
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

constexpr ibChar kNoBreakSpace = 0x00A0;

std::atomic<ibDictionary::Source> s_numberSource = nullptr;
std::atomic<const ibDictionary*> s_processNumbers = nullptr;

// …AND OF THE LANGUAGE THE THREAD'S NUMBERS TAKE.
NumberSeparators SeparatorsOfThread()
{
	const ibDictionary::Source source = s_numberSource.load(std::memory_order_acquire);
	const ibDictionary* set = source != nullptr ? source() : nullptr;
	if (set == nullptr)
		set = s_processNumbers.load(std::memory_order_acquire);
	if (set == nullptr)
		set = ibDictionary::ForThisThread();
	if (set == nullptr)
		return { ibT('.'), ibT(',') };   // the engine's own words, English
	// A set lives as long as the process (ForLanguage), so its address names its language. Kept in what is trivially
	// destroyed: a value may be presented from a static destructor.
	thread_local const ibDictionary* t_set = nullptr;
	thread_local NumberSeparators t_separators = {};
	if (set != t_set) {
		const ibString& language = set->GetLanguage();
		// A language of catalogs alone is asked about first and not caught: a refusal made is a refusal remembered
		// (ibCoreException::GetLastError).
		t_separators = ibLanguageOf(language).IsEmpty() ? NumberSeparators{ ibT('.'), kNoBreakSpace } : SeparatorsOf(language);
		t_set = set;
	}
	return t_separators;
}

// A literal's digits and nothing else. ibNumber passes over the spaces of digit groups; here they are the language's to have.
bool ReadLiteral(const ibString& text, ibNumber& number)
{
	size_t length = 0;
	return text.find(ibT(' ')) == ibString::npos && text.find(kNoBreakSpace) == ibString::npos && text.find(ibChar(0x202F)) == ibString::npos
		&& number.FromString(text, length) && length == text.length();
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

ibDictionary::Source ibSetNumberSource(ibDictionary::Source source)
{
	return s_numberSource.exchange(source, std::memory_order_acq_rel);
}

void ibSetProcessNumberLanguage(const ibString& language)
{
	s_processNumbers.store(ibDictionary::ForLanguage(language), std::memory_order_release);
}

ibChar ibDecimalSeparator()
{
	return SeparatorsOfThread().m_decimal;
}

ibChar ibGroupSeparator()
{
	return SeparatorsOfThread().m_group;
}

bool ibNumberFromString(const ibString& text, ibNumber& number)
{
	// The blanks around it, a no-break space among them.
	const auto isBlank = [](ibChar c) { return c == ibT(' ') || c == ibT('\t') || c == ibT('\n') || c == ibT('\r') || c == kNoBreakSpace; };
	size_t from = 0, to = text.length();
	while (from < to && isBlank(text[from])) ++from;
	while (to > from && isBlank(text[to - 1])) --to;
	const ibString literal = text.Mid(from, to - from);

	const NumberSeparators separators = SeparatorsOfThread();
	ibString written;
	bool ofLanguage = !literal.IsEmpty() && literal.Last() != separators.m_group;
	for (const ibChar c : literal) {
		if (c == separators.m_group)
			continue;
		if (c == ibT('.') && c != separators.m_decimal)
			ofLanguage = false;   // a point the language does not write
		written.Append(c == separators.m_decimal ? ibT('.') : c);
	}
	if ((ofLanguage && ReadLiteral(written, number)) || ReadLiteral(literal, number))
		return true;
	number = ibNumber();
	return false;
}
