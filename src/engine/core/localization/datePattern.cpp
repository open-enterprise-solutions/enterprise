#include "core/localization/datePattern.h"

#include <map>
#include <mutex>
#include <string>
#include <utility>

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/udatpg.h"   // udatpg_* - the pattern a language writes for a skeleton

#include "core/core_exception.h"                 // ibCoreException - the refusals
#include "core/localization/dictionary.h"   // _() - the refusals' words
#include "core/localization/locale.h"       // ibLanguageOf - a language ICU has data for

namespace {

// CLDR'S LETTERS AS THE ENGINE'S - a run of one letter is one field, its length the form, in both. Quoted text stands
// as written in both; what is not a letter stands as it is.
ibString EngineLetters(const std::u16string& pattern, const ibString& language)
{
	const auto refuse = [&]() {
		ibCoreException::Error(_("The date pattern '%s' of the language '%s' has a field a format cannot write"),
			ibString(pattern.data(), pattern.size()), language);
	};
	if (pattern.find(u"''") != std::u16string::npos)
		refuse();   // an apostrophe, which the engine's quotes cannot hold

	ibString out;
	const size_t length = pattern.size();
	for (size_t i = 0; i < length;) {
		const char16_t c = pattern[i];
		if (c == u'\'') {
			size_t close = i + 1;
			while (close < length && pattern[close] != u'\'') ++close;
			out += ibString(pattern.data() + i, (close < length ? close + 1 : close) - i);
			i = close < length ? close + 1 : close;
			continue;
		}
		size_t run = 1;
		while (i + run < length && pattern[i + run] == c) ++run;
		switch (c) {
		case u'y': out += run == 2 ? ibT("yy") : ibT("yyyy"); break;   // CLDR's y is the year in full
		case u'M': case u'L': out.append(run, ibT('M')); break;        // L, standalone: WriteDate decides by the day
		case u'd': out.append(run, ibT('d')); break;
		case u'E': out += run >= 4 ? ibT("dddd") : ibT("ddd"); break;  // a weekday is the engine's ddd / dddd
		case u'c': if (run < 3) refuse(); out += run >= 4 ? ibT("dddd") : ibT("ddd"); break;
		case u'H': out.append(run, ibT('H')); break;
		case u'h': out.append(run, ibT('h')); break;
		case u'm': out.append(run, ibT('m')); break;
		case u's': out.append(run, ibT('s')); break;
		case u'a': out += ibT("tt"); break;                             // AM or PM
		default:
			if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'))
				refuse();   // an era, a quarter, a week, a zone, a fraction of a second, a clock from 1 to 24, noon
			out.append(run, static_cast<ibChar>(c));
		}
		i += run;
	}
	return out;
}

// The pattern ICU's generator gives for the skeleton, in CLDR's letters.
std::u16string BestPattern(const ibString& skeleton, const ibString& language)
{
	if (ibLanguageOf(language).IsEmpty())
		ibCoreException::Error(_("The language '%s' is not known"), language);

	const std::string locale = language.ToUTF8() + "@calendar=gregorian";
	UErrorCode status = U_ZERO_ERROR;
	icu::LocalUDateTimePatternGeneratorPointer generator(udatpg_open(locale.c_str(), &status));
	std::u16string pattern(32, u'\0');
	int32_t length = udatpg_getBestPattern(generator.getAlias(), skeleton.c_str(), static_cast<int32_t>(skeleton.length()),
		pattern.data(), static_cast<int32_t>(pattern.size()), &status);
	if (status == U_BUFFER_OVERFLOW_ERROR) {
		status = U_ZERO_ERROR;
		pattern.resize(length);
		length = udatpg_getBestPattern(generator.getAlias(), skeleton.c_str(), static_cast<int32_t>(skeleton.length()),
			pattern.data(), length, &status);
	}
	if (U_FAILURE(status))
		ibCoreException::Error(_("The language '%s' is not known"), language);
	pattern.resize(length);
	return pattern;
}

} // namespace

ibString ibDatePattern(const ibString& skeleton, const ibString& language)
{
	// …KEPT FOR THE PROCESS: a report formats a date per row, and asking is opening a generator.
	static std::mutex s_mutex;
	static std::map<std::pair<ibString, ibString>, ibString> s_patterns;

	const ibString asked = language.IsEmpty() ? ibString(ibT("en")) : language;
	std::lock_guard<std::mutex> lock(s_mutex);
	auto found = s_patterns.find({ asked, skeleton });
	if (found == s_patterns.end())
		found = s_patterns.emplace(std::make_pair(asked, skeleton), EngineLetters(BestPattern(skeleton, asked), asked)).first;
	return found->second;
}
