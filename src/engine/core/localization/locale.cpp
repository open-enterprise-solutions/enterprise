#include "core/localization/locale.h"
#include "core/localization/dictionary.h"   // ibDictionary::SetProcessLanguage - the process's language, its words
#include "core/diagnostics/journal.h"       // ibJournalWarning - a wish the machine cannot grant, said

#include <algorithm> // std::min, std::equal, std::transform
#include <cctype>    // std::tolower - a name compared without regard to case, as wxStricmp compares it
#include <clocale>
#include <cstdlib>   // getenv - the system's locale, as its variables name it
#include <cwchar>    // wcslen - a Windows list of names, one after another
#include <string>
#include <vector>

#ifdef __IBMSW__
#include <windows.h>   // GetUserPreferredUILanguages, RegGetValueW, GetUserDefaultLocaleName, GetLocaleInfoEx
#endif

// ICU's C interface - one of localization's ICU doors (core.vcxproj, core/CMakeLists.txt).
#include "unicode/uloc.h"      // a locale's name read and written, its likely region, its name in English
#include "unicode/uscript.h"   // a POSIX modifier ("@latin") as the script it names, and back

namespace {

// wxStricmp over ASCII names.
bool SameNoCase(const std::string& a, const std::string& b)
{
	return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
		return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
	});
}

bool IsDefaultCLocale(const std::string& name)
{
	return SameNoCase(name, "C") || SameNoCase(name, "POSIX");
}

// What one of uloc's calls writes into a buffer - empty when it failed or did not fit.
template <typename TCall>
std::string Ask(TCall call)
{
	char buffer[ULOC_FULLNAME_CAPACITY] = {};
	UErrorCode status = U_ZERO_ERROR;
	call(buffer, static_cast<int32_t>(ULOC_FULLNAME_CAPACITY), &status);
	if (U_FAILURE(status) || status == U_STRING_NOT_TERMINATED_WARNING)
		return std::string();
	return buffer;
}

std::string RegionOf(const std::string& id)  { return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_getCountry(id.c_str(), b, c, s); }); }
std::string VariantOf(const std::string& id) { return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_getVariant(id.c_str(), b, c, s); }); }

// The script a word names - "latin", "Cyrl", "devanagari" - by its code; USCRIPT_INVALID_CODE for a word that names none.
UScriptCode ScriptNamed(const std::string& word)
{
	UScriptCode code[1] = { USCRIPT_INVALID_CODE };
	UErrorCode status = U_ZERO_ERROR;
	return uscript_getCode(word.c_str(), code, 1, &status) == 1 && U_SUCCESS(status) ? code[0] : USCRIPT_INVALID_CODE;
}

// A POSIX name - "language[_REGION][.codeset][@modifier]" - as ICU names the locale. The codeset is no part of it; a
// modifier that names a script is that script ("sr_RS@latin", glibc's, is sr_Latn_RS), any other a variant
// ("ca_ES@valencia" is ca_ES_VALENCIA).
std::string FromPosix(const std::string& name)
{
	const size_t at = name.find('@');
	std::string plain = name.substr(0, (std::min)(name.find('.'), at));
	std::string modifier = at != std::string::npos ? name.substr(at + 1) : std::string();
	if (const UScriptCode script = !modifier.empty() ? ScriptNamed(modifier) : USCRIPT_INVALID_CODE; script != USCRIPT_INVALID_CODE) {
		const size_t region = plain.find('_');
		plain = plain.substr(0, region) + '_' + uscript_getShortName(script)
			+ (region != std::string::npos ? plain.substr(region) : std::string());
		modifier.clear();
	}
	const std::string written = !modifier.empty() ? plain + '@' + modifier : plain;
	return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_canonicalize(written.c_str(), b, c, s); });
}

// A BCP 47 tag ("ru-RU", "sr-Latn-RS") as ICU names the locale.
std::string FromTag(const std::string& tag)
{
	return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_forLanguageTag(tag.c_str(), b, c, nullptr, s); });
}

// A locale's name in English as ICU gives it: "Russian", "Russian (Russia)", "Serbian (Latin, Serbia)".
ibString DescriptionOf(const char* id)
{
	ibChar buffer[ULOC_FULLNAME_CAPACITY] = {};
	UErrorCode status = U_ZERO_ERROR;
	const int32_t length = uloc_getDisplayName(id, "en", buffer, ULOC_FULLNAME_CAPACITY, &status);
	return U_SUCCESS(status) && length < ULOC_FULLNAME_CAPACITY ? ibString(buffer) : ibString();
}

// A locale by its name in English, as wx found one - "Russian", "Russian (Russia)", "german" (as SuSE sets LANG) - among
// the locales ICU has; a region it has not ("Russian (Atlantis)") is its language's.
std::string FromDescription(const std::string& asked)
{
	const ibString description = ibString::FromUTF8(asked);
	for (int32_t i = 0, count = uloc_countAvailable(); i < count; ++i) {
		if (DescriptionOf(uloc_getAvailable(i)).IsSameAs(description, false))
			return uloc_getAvailable(i);
	}
	const size_t region = asked.find(" (");
	return region != std::string::npos ? FromDescription(asked.substr(0, region)) : std::string();
}

// A description rather than a code: a space or a bracket in it, or a word longer than a language's code ("german").
bool IsDescription(const std::string& name)
{
	return name.find_first_of(" (") != std::string::npos
		|| (name.find_first_of("_.@") == std::string::npos && name.size() > 3);
}

// A LOCALE BY ANY OF ITS NAMES, as ICU names it: POSIX ("ru_RU", "ru_RU.UTF-8", "sr_RS@latin", "ru"), BCP 47 ("ru-RU",
// "sr-Latn-RS"), in English ("Russian", "Russian (Russia)"); "C" and "POSIX" are en_US. Empty for a name of no language
// ICU has data for.
std::string IdOf(const std::string& asked)
{
	if (asked.empty())
		return std::string();
	const std::string id = IsDefaultCLocale(asked) ? std::string("en_US")
		: asked.find('-') != std::string::npos ? FromTag(asked)
		: IsDescription(asked) ? FromDescription(asked)
		: FromPosix(asked);
	return !id.empty() && !ibLanguageOf(ibString::FromUTF8(id)).IsEmpty() ? id : std::string();
}

// The name a locale is set by: a language alone stands for the region CLDR finds most likely for it - "ru" is ru_RU,
// "en" en_US, "sr" sr_RS - and the script stays only where the name gave one.
std::string WithRegion(const std::string& id)
{
	if (!RegionOf(id).empty() || !VariantOf(id).empty())
		return id;
	const std::string likely = Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_addLikelySubtags(id.c_str(), b, c, s); });
	const std::string region = RegionOf(likely);
	return !region.empty() ? id + '_' + region : id;
}

#ifdef __IBMSW__
std::string TagOf(const std::string& id)
{
	return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_toLanguageTag(id.c_str(), b, c, false, s); });
}

// wxLanguageInfo::TrySetLocale on Windows: the locale name first, as the CRT takes one; then the language's and its
// country's names in English with the ANSI code page ("Russian_Russia.1251") - asked of Windows by the tag, where wx
// asked by the LANGID.
bool TrySetLocale(const std::string& name)
{
	if (std::setlocale(LC_ALL, name.c_str()) != nullptr)
		return true;

	const ibString tag = ibString::FromUTF8(TagOf(name));
	wchar_t buffer[256] = {};
	if (::GetLocaleInfoEx(tag.wc_str(), LOCALE_SENGLISHLANGUAGENAME, buffer, 256) <= 0)
		return false;
	std::wstring locale = buffer;
	if (::GetLocaleInfoEx(tag.wc_str(), LOCALE_SENGLISHCOUNTRYNAME, buffer, 256) > 0)
		locale += L'_' + std::wstring(buffer);
	if (::GetLocaleInfoEx(tag.wc_str(), LOCALE_IDEFAULTANSICODEPAGE, buffer, 256) > 0 && std::wstring(buffer) != L"0")
		locale += L'.' + std::wstring(buffer);
	return ::_wsetlocale(LC_ALL, locale.c_str()) != nullptr;
}

// A language written only in Unicode has no ANSI code page, and the CRT cannot be set to it; wxLocale::Init did not
// count that a failure - the catalogs are still read, and so are ours.
bool IsUnicodeOnly(const std::string& name)
{
	wchar_t buffer[16] = {};
	return ::GetLocaleInfoEx(ibString::FromUTF8(TagOf(name)).wc_str(), LOCALE_IDEFAULTANSICODEPAGE, buffer, 16) > 0
		&& std::wstring(buffer) == L"0";
}
#else
std::string LanguageOf(const std::string& id) { return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_getLanguage(id.c_str(), b, c, s); }); }
std::string ScriptOf(const std::string& id)   { return Ask([&](char* b, int32_t c, UErrorCode* s) { return uloc_getScript(id.c_str(), b, c, s); }); }

// The C library's name for a locale: the script a modifier, as glibc writes one - sr_Latn_RS is "sr_RS@latin"; a variant
// too - ca_ES_VALENCIA is "ca_ES@valencia".
std::string PosixOf(const std::string& id)
{
	const std::string region = RegionOf(id);
	std::string modifier = VariantOf(id);
	if (const std::string script = ScriptOf(id); !script.empty()) {
		const UScriptCode code = ScriptNamed(script);
		modifier = code != USCRIPT_INVALID_CODE ? uscript_getName(code) : script;
	}
	std::transform(modifier.begin(), modifier.end(), modifier.begin(),
		[](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
	return LanguageOf(id) + (!region.empty() ? '_' + region : std::string()) + (!modifier.empty() ? '@' + modifier : std::string());
}

// wxSetlocaleTryUTF8: the UTF-8 forms first - the charset before a modifier, "sr_RS.UTF-8@latin" - then the name as it is.
bool TrySetUtf8(const std::string& name)
{
	const size_t at = name.find('@');
	const std::string base = name.substr(0, at);
	const std::string modifier = at != std::string::npos ? name.substr(at) : std::string();
	if (base.find('.') == std::string::npos) {
		for (const char* charset : { ".UTF-8", ".utf-8", ".UTF8", ".utf8" }) {
			if (std::setlocale(LC_ALL, (base + charset + modifier).c_str()) != nullptr)
				return true;
		}
	}
	return std::setlocale(LC_ALL, name.c_str()) != nullptr;
}

// wxSetlocaleTryAll: with and without the UTF-8 form, and with and without the region.
bool TrySetAll(const std::string& name)
{
	if (TrySetUtf8(name))
		return true;
	const size_t region = name.find('_');
	if (region == std::string::npos)
		return false;
	const size_t rest = name.find_first_of(".@", region);
	return TrySetUtf8(name.substr(0, region) + (rest != std::string::npos ? name.substr(rest) : std::string()));
}

// wxUILocaleImplUnix::Use: and, since some C libraries (glibc) still use the old ISO 639 codes, by those.
bool TrySetLocale(const std::string& id)
{
	const std::string name = PosixOf(id);
	if (TrySetAll(name))
		return true;

	const size_t end = name.find_first_of("_.@");
	const std::string language = name.substr(0, end);
	const std::string rest = end != std::string::npos ? name.substr(end) : std::string();
	if (language == "he")
		return TrySetAll("iw" + rest);
	if (language == "id")
		return TrySetAll("in" + rest);
	if (language == "yi")
		return TrySetAll("ji" + rest);
	if (language == "nb" || language == "nn")
		return TrySetAll(std::string("no_") + (language == "nb" ? "NO" : "NY"));
	return false;   // nothing else to try
}

// wx's GetLocaleFromEnvVar: "lang[_LANG][.encoding][@modifier]", the encoding dropped; "C" and "POSIX" name none; and
// the old ISO 639 codes made the new ones. A language spelled in full ("german", as SuSE sets LANG) goes on as it is -
// IdOf reads it as a description.
std::string LocaleFromEnvVar(const char* variable)
{
	const char* const value = std::getenv(variable);
	if (value == nullptr || *value == '\0')
		return std::string();
	std::string named(value);
	const size_t at = named.find('@');
	const std::string modifier = at != std::string::npos ? named.substr(at) : std::string();
	const std::string full = named.substr(0, named.find_first_of("@."));
	if (full == "C" || full == "POSIX")
		return std::string();

	const size_t cut = full.find('_');
	const std::string original = full.substr(0, cut);
	std::string region = cut != std::string::npos ? full.substr(cut) : std::string();
	std::string language = original;
	if (original == "iw")
		language = "he";
	else if (original == "in")
		language = "id";
	else if (original == "ji")
		language = "yi";
	else if (original == "no" && region == "_NO")
		language = "nb";
	else if (original == "no" && region == "_NY") {
		language = "nn";
		region = "_NO";
	}
	else if (original == "no")
		language = "nb";
	return language + region + modifier;
}
#endif

#ifdef __IBMSW__
// A list as Windows hands one out (REG_MULTI_SZ, MUI_LANGUAGE_NAME): the names one after another, an empty one ends them.
void AppendLanguages(const wchar_t* list, std::vector<std::string>& preferred)
{
	for (const wchar_t* name = list; *name != L'\0'; name += std::wcslen(name) + 1)
		preferred.push_back(ibString(name).ToUtf8());
}
#endif

// wxUILocaleImpl::GetPreferredUILanguages: the languages the user wants an interface in, in the order wanted.
std::vector<std::string> PreferredUILanguages()
{
	std::vector<std::string> preferred;
#ifdef __IBMSW__
	// As the user's settings list them (wx's GetUserPreferredLanguagesFromRegistry), then as the system answers them.
	const wchar_t* const profile = L"Control Panel\\International\\User Profile";
	DWORD bytes = 0;
	if (::RegGetValueW(HKEY_CURRENT_USER, profile, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &bytes) == ERROR_SUCCESS) {
		std::wstring languages(bytes / sizeof(wchar_t) + 2, L'\0');
		bytes = static_cast<DWORD>(languages.size() * sizeof(wchar_t));
		if (::RegGetValueW(HKEY_CURRENT_USER, profile, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, languages.data(), &bytes) == ERROR_SUCCESS)
			AppendLanguages(languages.c_str(), preferred);
	}
	ULONG count = 0;
	ULONG chars = 0;
	if (::GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &chars)) {
		std::wstring languages(chars + 1, L'\0');
		if (::GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, languages.data(), &chars))
			AppendLanguages(languages.c_str(), preferred);
	}
#else
	// LC_ALL, else LC_MESSAGES - the translations' language - else LANG; then LANGUAGE, gettext's list of them, colon by
	// colon; the names of languages ICU has. None - nothing named, or "C" and "POSIX", which name none - is English.
	std::string tag = LocaleFromEnvVar("LC_ALL");
	if (tag.empty())
		tag = LocaleFromEnvVar("LC_MESSAGES");
	if (tag.empty())
		tag = LocaleFromEnvVar("LANG");
	if (!tag.empty())
		preferred.push_back(tag);
	if (const char* const list = std::getenv("LANGUAGE")) {
		const std::string languages(list);
		for (size_t start = 0; start < languages.size();) {
			const size_t end = std::min(languages.find(':', start), languages.size());
			if (end > start)
				preferred.push_back(languages.substr(start, end - start));
			start = end + 1;
		}
	}
	std::erase_if(preferred, [](const std::string& name) { return IdOf(name).empty(); });
	if (preferred.empty())
		preferred.push_back("en_US");
#endif
	return preferred;
}

} // namespace

ibString ibSystemLanguage()
{
	// wxUILocale::GetSystemLanguage: the first language the user wants that ICU has.
	for (const std::string& name : PreferredUILanguages()) {
		if (const std::string id = IdOf(name); !id.empty())
			return ibString::FromUTF8(id);
	}
#ifdef __IBMSW__
	// …none of them: wxUILocale::GetSystemLocale - the user's default locale. (Elsewhere there is always one: English.)
	wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
	if (::GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) <= 0)
		return ibString();
	return ibString::FromUTF8(IdOf(ibString(name).ToUtf8()));
#else
	return ibString();
#endif
}

ibString ibSetLocale(const ibString& language)
{
	if (language.IsEmpty()) {
		// wxLANGUAGE_DEFAULT: the C library does better on its own than a name given to it (wx).
		if (std::setlocale(LC_ALL, "") == nullptr)
			return ibString();
		const ibString own = ibSystemLanguage();
		return !own.IsEmpty() ? own : ibString(ibT("C"));
	}

	const std::string id = IdOf(language.ToUtf8());
	if (id.empty())
		return ibString();   // wx: "Unknown language" - nothing is set
	const std::string name = WithRegion(id);
	if (TrySetLocale(name))
		return ibString::FromUTF8(name);
#ifdef __IBMSW__
	if (IsUnicodeOnly(name))
		return ibString::FromUTF8(name);
#endif
	return ibString();
}

ibString ibSetProcessLocale(const ibString& wanted)
{
	// NOTHING NAMED, OR A WISH THIS MACHINE CANNOT GRANT, IS THE MACHINE'S OWN - the system's default, named as ICU names
	// it (ibSystemLanguage) - and English only where even that cannot be set (Max, 2026-11-13; from 2026-10-28 it was
	// English, never the machine's: a test that reads an English sentence names English in the backend.conf it writes).
	// A wish not granted is not a refusal (a base names its locale on one machine and is opened on every other); the
	// journal says which. US English: the one a machine nearly always has.
	const ibString granted = !wanted.IsEmpty() ? ibSetLocale(wanted) : ibString();
	ibString set = granted;
	if (set.IsEmpty())
		set = ibSetLocale(ibString());   // the machine's own
	if (set.IsEmpty())
		set = ibSetLocale(ibT("en_US"));
	if (set.IsEmpty())
		return set;

	// …BUT THE LANGUAGE SPOKEN IS THE WISH, WHEN ICU KNOWS IT, whatever the C library has. The engine's words are its
	// catalogs and the calendar's names ICU's data inside core: neither asks the C library, whose locale is the separator
	// printf writes and nothing else. A Linux server with only C.utf8 and en_US generated, named uk_UA in backend.conf,
	// spoke English to every Ukrainian user - the stock commands, the menus, the page's own words (2026-12-25).
	const std::string id = !wanted.IsEmpty() && granted.IsEmpty() ? IdOf(wanted.ToUtf8()) : std::string();
	const ibString spoken = !id.empty() ? ibString::FromUTF8(WithRegion(id)) : set;
	if (!wanted.IsEmpty() && granted.IsEmpty()) {
		if (spoken != set)
			ibJournalWarning(ibT("session.locale"), ibT("the C library of this machine has no locale %s; it writes numbers as %s does, and the process speaks %s"),
				wanted, set, spoken);
		else
			ibJournalWarning(ibT("session.locale"), ibT("the locale %s is not supported on this machine; the process speaks %s"),
				wanted, set);
	}

	// THE ENGINE'S OWN WORDS come through its own catalogs (dictionary.h - they find `lang/` beside the program, or
	// walking up from it in a build tree): one set per language, chosen per thread by the base it works for; the
	// process's language is this one. (wxLocale loaded them a second time for wx's own windows, and its translations
	// object took a process-wide lock on every miss - sixty logins at once kept two thirds of an application server's
	// busy threads waiting on it, 2026-10-06. Neither is here any more.)
	ibDictionary::SetProcessLanguage(spoken);
	return spoken;
}
