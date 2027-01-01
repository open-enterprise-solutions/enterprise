////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : system objects 
////////////////////////////////////////////////////////////////////////////

#include "systemManager.h"

#include "backend/metaCollection/metaFormObject.h"
#include "backend/metadataApplication.h"
#include "backend/metadataSerialization.h"           // a value as text and back — the application's door

#include "backend/backend_mainFrame.h"
#include "backend/backend_form.h"

#include "core/compiler/translateCode.h"
#include "backend/compiler/procUnit.h"
#include "backend/compiler/similarNames.h"   // ibSimilarNames - what FillPropertyValues names beside a missing member
#include "backend/system/value/valueArray.h"         // StrConcat — the parts it joins
#include "backend/appData.h"
#include "backend/session/session.h"
#include "backend/settings/settingsCustom.h"         // SaveSettings, RestoreSettings
#include "backend/backend_localization.h"            // Tstr — the language a caption is read in

#include "systemManagerEnum.h"

#include "core/serialize/provider/jsonProvider.h"          // a value as text — the two verbs below
#include "backend/metaCollection/metaIntrospect.h"   // …and the type names the writing needs

#include "backend/debugger/debugServer.h"            // …and up to whoever is debugging this run
#include "backend/logger/logger.h"                   // the registration journal — the durable channel
#include "backend/job/jobManager.h"                  // ibBackgroundRun — keeps what a windowless run says
#include "protocol/protocol.h"                       // ibStyle — a message's buttons and picture, and the one pressed

#include <algorithm>                                  // FillPropertyValues — whether a name is left out
#include <random>                                     // Rand

//--- Basic:
bool ibValueSystemFunction::Boolean(const ibValue& cValue)
{
	return cValue.GetBoolean();
}

ibNumber ibValueSystemFunction::Number(const ibValue& cValue)
{
	return cValue.GetNumber();
}

ibDateTime ibValueSystemFunction::Date(const ibValue& cValue)
{
	return cValue.GetDate();
}

ibDateTime ibValueSystemFunction::Date(int year, int month, int day, int hour, int minute, int second)
{
	// REFUSED RATHER THAN ROLLED OVER. wxDateTime happily takes a 13th month and answers with
	// January of the next year — a date nobody wrote, in a figure somebody will reconcile against.
	// The month is named because that is the one people get wrong by writing the day first.
	if (month < 1 || month > 12)
		ibBackendRuntimeException::Error(_("Date: '%s' is not a month"), ibString::Format(ibT("%d"), month));

	if (year < 1 || year > 9999)
		ibBackendRuntimeException::Error(_("Date: '%s' is not a year"), ibString::Format(ibT("%d"), year));

	if (day < 1 || day > static_cast<int>(ibDateTime::DaysInMonth(year, static_cast<unsigned>(month))))
		ibBackendRuntimeException::Error(_("Date: %s has no day %s"),
			ibDateTime::MonthName(static_cast<unsigned>(month)) + ibString::Format(ibT(" %d"), year),
			ibString::Format(ibT("%d"), day));

	if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
		ibBackendRuntimeException::Error(_("Date: '%s' is not a time of day"),
			ibString::Format(ibT("%d:%02d:%02d"), hour, minute, second));

	// The reading of these parts (fdatetime.h) - the same on every machine, `Date(1, 1, 1)` the empty
	// date among them.
	return ibDateTime(year, static_cast<unsigned>(month), static_cast<unsigned>(day),
		static_cast<unsigned>(hour), static_cast<unsigned>(minute), static_cast<unsigned>(second));
}

ibString ibValueSystemFunction::String(const ibValue& cValue)
{
	return cValue.GetString();
}

//--- Math:
ibNumber ibValueSystemFunction::Round(const ibValue& cValue, int precision, ibRoundMode mode)
{
	ibNumber fNumber = cValue.GetNumber();
	if (precision > MAX_PRECISION_NUMBER) precision = MAX_PRECISION_NUMBER;

	// ibNumber::Round sends a half away from zero, which IS Round15as20.
	if (mode == ibRoundMode::ibRoundMode_Round15as20)
		return fNumber.Round(precision);

	// ⭐ ROUND15AS10 DIFFERS ON ONE INPUT ONLY: AN EXACT HALF, which goes towards zero (1.5 → 1, -1.5 → -1).
	// Past the half the number goes away as in the other mode (1.6 → 2, 1.51 → 2). It used to be
	// approximated by taking 0.4 of the last place off before rounding, which moved the threshold to .9:
	// 1.6 came out 1, against the help's own words.
	ibNumber shifted = fNumber;
	shifted.ShiftDecimal(precision);   // the kept places become the whole part — exactly, no division
	ibNumber kept = shifted.Trunc();
	ibNumber half(5);
	half.ShiftDecimal(-1);
	const ibNumber dropped = shifted - kept;
	if (dropped == half || dropped == -half) {
		kept.ShiftDecimal(-precision);
		return kept;
	}
	return fNumber.Round(precision);
}

ibValue ibValueSystemFunction::Int(const ibValue& cValue)
{
	return ibValue(cValue.GetNumber().Trunc());
}

ibNumber ibValueSystemFunction::Log10(const ibValue& cValue)
{
	return cValue.GetNumber().Log(ibNumber(10));
}

ibNumber ibValueSystemFunction::Ln(const ibValue& cValue)
{
	return cValue.GetNumber().Ln();   // high-precision exact-tier ln (was std::log → double)
}

// ⚠ THE ADVANCE BELONGS TO THE LOOP, NOT TO THE BRANCH. Both of these used to
// carry the increment inside the comparison — `maxValue = paParams[i++];` — so
// the index moved only when the candidate WON. `Max(3, 5)` therefore worked and
// `Max(5, 3)` hung forever: the test fails, i stays 1, and the condition is
// re-evaluated on the same argument for as long as the process lives. Neither
// function had a test, and a hang reports nothing at all — the application is
// simply "frozen", with no failing call to point at.
ibValue ibValueSystemFunction::Max(ibValue** paParams, const long lSizeArray)
{
	ibValue* maxValue = paParams[0];
	for (long i = 1; i < lSizeArray; ++i) {
		if (paParams[i]->GetNumber() > maxValue->GetNumber())
			maxValue = paParams[i];
	}

	// ⚠ DEREFERENCED — a COPY of the winning value, not the pointer to it.
	// `return maxValue;` selects `ibValue(ibValue*)`, which builds a TYPE_REFFER
	// and calls IncrRef on the target. The target here is a SLOT OF THE CALL
	// FRAME, not a ref-counted object, so the returned value took ownership of
	// memory it does not own and the matching release corrupted the heap
	// (_CrtIsValidHeapPointer). Same in Min.
	return *maxValue;
}

ibValue ibValueSystemFunction::Min(ibValue** paParams, const long lSizeArray)
{
	ibValue* minValue = paParams[0];
	for (long i = 1; i < lSizeArray; ++i) {
		if (paParams[i]->GetNumber() < minValue->GetNumber())
			minValue = paParams[i];
	}
	return *minValue;   // a copy — see the note in Max
}

ibValue ibValueSystemFunction::Sqrt(const ibValue& cValue)
{
	// Was broken after the ttmath removal: ttmath's Sqrt() returned a status
	// (0 = ok) and mutated in place, so `if (Sqrt() == 0) return fNumber;`
	// made sense. The self-contained ibNumber::Sqrt() returns the *value*, so
	// that guard threw "Incorrect argument" for every non-zero input. Now we
	// reject only a negative argument (no real root) and return the root.
	ibNumber fNumber = cValue.GetNumber();
	if (fNumber.IsSign())
		ibBackendRuntimeException::Error(_("Incorrect argument value for built-in function (Sqrt)"));
	return ibValue(fNumber.Sqrt());
}

ibValue ibValueSystemFunction::Abs(const ibValue& cValue)
{
	return ibValue(cValue.GetNumber().Abs());
}

//--- Strings:
int ibValueSystemFunction::StrLen(const ibValue& cValue)
{
	return static_cast<int>(cValue.GetString().Length());
}

bool ibValueSystemFunction::IsBlankString(const ibValue& cValue)
{
	return cValue.GetString().IsBlank();
}

ibString ibValueSystemFunction::TrimL(const ibValue& cValue)
{
	return ibString(cValue.GetString()).Trim(false);   // Trim works in place, on a copy here
}

ibString ibValueSystemFunction::TrimR(const ibValue& cValue)
{
	return ibString(cValue.GetString()).Trim(true);    // Trim works in place, on a copy here
}

ibString ibValueSystemFunction::TrimAll(const ibValue& cValue)
{
	return cValue.GetString().TrimAll();
}

ibString ibValueSystemFunction::Left(const ibValue& cValue, unsigned int nCount)
{
	return cValue.GetString().Left(nCount);
}

ibString ibValueSystemFunction::Right(const ibValue& cValue, unsigned int nCount)
{
	return cValue.GetString().Right(nCount);
}

// ⚠ 1-BASED, AND THE LENGTH IS OPTIONAL — both changed on 2026-09-04 (Max's call).
// The start used to be handed straight to ibString::Mid, which counts from zero,
// while Find answers from one, so `Mid(s, Find(s, x))` was off by a character —
// two functions of the same family disagreeing about what "position" means. And
// an omitted length used to mean ONE character rather than the rest of the
// string, which is not what anybody writing `Mid(s, 5)` intends.
ibString ibValueSystemFunction::Mid(const ibValue& cValue, size_t nFirst, size_t nCount)
{
	if (nFirst < 1) nFirst = 1;   // position 0 reads as the first character
	return cValue.GetString().Mid(nFirst - 1, nCount);
}

unsigned int ibValueSystemFunction::Find(const ibValue& cValue, const ibValue& cValue2, unsigned int nStart)
{
	if (nStart < 1) nStart = 1;
	// npos + 1 wraps to 0 — same "not found → 0" contract as the old wxString.find path.
	return static_cast<unsigned int>(cValue.GetString().find(cValue2.GetString(), nStart - 1) + 1);
}

ibString ibValueSystemFunction::StrReplace(const ibValue& cSource, const ibValue& cValue1, const ibValue& cValue2)
{
	ibString result(cSource.GetString());   // mutable copy of the source
	result.Replace(cValue1.GetString(), cValue2.GetString());
	return result;
}

// ⚠ THIS COUNTED NOTHING. It was `return Find(sub);` — the POSITION of the first
// occurrence, under a name that promises how many there are. The two agree only
// when the answer is 0/npos, so a caller checking `> 0` saw "found" and a caller
// using the figure got a position. Non-overlapping occurrences, which is what
// "how many times does this appear" means.
int ibValueSystemFunction::StrCountOccur(const ibValue& cSource, const ibValue& cValue1)
{
	const ibString src = cSource.GetString();
	const ibString sub = cValue1.GetString();

	// An empty needle has no meaningful count — it "occurs" between every pair of
	// characters. Zero, rather than a loop that never ends.
	if (sub.Length() == 0)
		return 0;

	int count = 0;
	for (size_t pos = src.find(sub); pos != ibString::npos; pos = src.find(sub, pos + sub.Length()))
		count++;
	return count;
}

// ⚠ AND THIS ONE COUNTED NOTHING EITHER: `Find('\n') + 1` is the position of the
// FIRST line break, plus one. A single-line text (no break at all) gave npos + 1
// == 0 — a text with no lines — and "a\nb\nc" gave 2 whichever way you read it.
// The line breaks are counted the way StrGetLine walks them, CRLF as ONE break,
// so the two functions agree about what a line is.
int ibValueSystemFunction::StrLineCount(const ibValue& cSource)
{
	const ibString src = cSource.GetString();

	int lines = 1;   // text always has a first line, empty included
	for (size_t pos = 0; pos < src.length(); ++pos) {
		const ibChar ch = src[pos];
		if (ch == ibT('\r')) {
			if (pos + 1 < src.length() && src[pos + 1] == ibT('\n'))
				++pos;   // CRLF is a single break
			++lines;
		}
		else if (ch == ibT('\n')) {
			++lines;
		}
	}
	return lines;
}

// The parts of a text between its separators. Each CHARACTER of `separators` is one, so ",;" cuts at a comma and
// at a semicolon alike. An empty part - two separators side by side, or one at an end - is kept unless
// includeBlank is false; with no separator in the text the whole text is the one part.
std::vector<ibValue> ibValueSystemFunction::StrSplit(const ibValue& cSource, const ibValue& cSeparators, bool includeBlank)
{
	const ibString src = cSource.GetString();
	const ibString separators = cSeparators.GetString();

	std::vector<ibValue> parts;
	size_t from = 0;
	while (true) {
		const size_t at = src.find_first_of(separators, from);
		const size_t end = at == ibString::npos ? src.length() : at;
		if (includeBlank || end > from)
			parts.emplace_back(src.substr(from, end - from));
		if (at == ibString::npos)
			return parts;
		from = at + 1;
	}
}

// The template with its places filled: %N is the Nth value after it, counted from 1; %(N) is the same place where a
// digit follows it ("%(1)0"); %% is a percent sign. A % that opens none of them is written as it stands ("50% off").
// A place with no value is refused by name - a message with a part missing says the wrong thing quietly.
ibString ibValueSystemFunction::StrTemplate(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		ibBackendRuntimeException::Error(_("StrTemplate takes a template and the values of its places"));

	const ibString text = paParams[0]->GetString();
	ibString result;
	size_t pos = 0;
	while (pos < text.length()) {
		if (text[pos] != ibT('%') || pos + 1 == text.length()) {
			result += text[pos++];
			continue;
		}
		if (text[pos + 1] == ibT('%')) {
			result += ibT('%');
			pos += 2;
			continue;
		}
		const bool bracketed = text[pos + 1] == ibT('(');
		const size_t digits = pos + (bracketed ? 2 : 1);
		size_t end = digits, number = 0;
		for (; end < text.length() && text[end] >= ibT('0') && text[end] <= ibT('9'); ++end)
			if (number < 100000)   // past any count of values a call can pass - and no overflow
				number = number * 10 + static_cast<size_t>(text[end] - ibT('0'));
		if (end == digits || (bracketed && (end == text.length() || text[end] != ibT(')')))) {
			result += text[pos++];   // not a place: the % as it stands
			continue;
		}
		const size_t after = end + (bracketed ? 1 : 0);
		if (number == 0 || number >= static_cast<size_t>(lSizeArray))
			ibBackendRuntimeException::Error(_("StrTemplate: the place %s has no value - %s given"),
				text.substr(pos, after - pos), ibString::Format(ibT("%ld"), lSizeArray - 1));
		result += String(*paParams[number]);
		pos = after;
	}
	return result;
}

// StrSplit the other way: the parts, each as String gives it, with the separator between them. What is joined is an
// array - anything else is refused by what it is, not read as one part.
ibString ibValueSystemFunction::StrConcat(const ibValue& cSource, const ibString& separator)
{
	ibValueArray* parts = nullptr;
	if (!cSource.ConvertToValue(parts) || parts == nullptr)
		ibBackendRuntimeException::Error(_("StrConcat joins an array, and was given %s"), cSource.GetClassName());

	ibString result;
	bool first = true;
	for (const ibValue& part : parts->Values()) {
		if (!first)
			result += separator;
		first = false;
		result += String(part);
	}
	return result;
}

// Asked as Find asks - the case counts. An empty start or end is where every string starts and ends.
bool ibValueSystemFunction::StrStartsWith(const ibValue& cSource, const ibValue& cStart)
{
	return cSource.GetString().StartsWith(cStart.GetString());
}

bool ibValueSystemFunction::StrEndsWith(const ibValue& cSource, const ibValue& cEnd)
{
	return cSource.GetString().EndsWith(cEnd.GetString());
}

ibString ibValueSystemFunction::StrGetLine(const ibValue& cValue, unsigned int nLine)
{
	if (nLine == 0) return ibEmptyString;

	const ibString src = cValue.GetString();
	if (src.IsEmpty()) return ibEmptyString;

	// Per-thread cache: callers usually iterate lines sequentially (1, 2, 3...);
	// remember where the last requested line started so the next call resumes
	// from there instead of rescanning from offset 0. Worker-pool-safe: no
	// shared static state across threads.
	struct Cache {
		ibString     source;
		size_t       startPos = 0;
		unsigned int line     = 1;
	};
	thread_local Cache cache;

	size_t       pos     = 0;
	unsigned int curLine = 1;
	if (cache.source == src && cache.line <= nLine) {
		pos     = cache.startPos;
		curLine = cache.line;
	}

	const size_t len = src.length();
	while (true) {
		// Find next line break — handles \r\n, \n, and lone \r.
		const size_t brk = src.find_first_of(ibT("\r\n"), pos);
		const size_t lineEnd = (brk == ibString::npos) ? len : brk;

		if (curLine == nLine) {
			// Refresh cache for the most likely next call (line nLine+1).
			cache.source   = src;
			cache.startPos = pos;
			cache.line     = curLine;
			return src.Mid(pos, lineEnd - pos);
		}

		if (brk == ibString::npos) return ibEmptyString; // beyond last line

		// Advance past the line break (handle CRLF as a single break).
		pos = brk + 1;
		if (src[brk] == ibT('\r') && pos < len && src[pos] == ibT('\n'))
			++pos;
		++curLine;
	}
}

ibString ibValueSystemFunction::Upper(const ibValue& cSource)
{
	return cSource.GetString().Upper();
}

ibString ibValueSystemFunction::Lower(const ibValue& cSource)
{
	return cSource.GetString().Lower();
}

ibString ibValueSystemFunction::Chr(short nCode)
{
	return ibString(static_cast<wchar_t>(nCode));
}

short ibValueSystemFunction::Asc(const ibValue& cSource)
{
	const ibString& s = cSource.GetString();
	if (s.IsEmpty()) return 0;
	return static_cast<short>(s[0]);
}

// Tstr — pick ONE language out of a text that carries several.
//
// 🛑 A STRING IT DOES NOT RECOGNISE MUST NOT VANISH. The source is expected in the every-language
// form (`en = 'Total'; ru = 'Itogo'; uk = 'Razom';`), and GetTranslateGetRawLocText answers with
// an EMPTY string for anything else — a plain caption, a name assembled at run time, a text whose
// languages were never written. So `Tstr("Total", "uk")` printed nothing at all, and printing
// nothing is the one failure a person cannot see: the message is simply absent, and the code that
// produced it looks fine.
//
// The syntax helper had already promised the right behaviour in as many words - "the translation,
// or the source text when there is none" - and the function did not keep it (2026-09-09; the
// helper's own example, `Message(Tstr("Total", "uk"));`, showed an empty line).
//
// Since 2026-09-21 the reading itself says so — a source in no format is itself — and this function
// no longer adds it back by hand.
//
// 🛑 NO LANGUAGE NAMED READ THE FIRST ONE WRITTEN. An empty code matches no language, so the reading
// fell back to the first written, and `Tstr(text)` showed every user the same language whatever
// theirs was (#612). Left unsaid, the language is the one every caption on the screen is read in.
ibString ibValueSystemFunction::TStr(const ibValue& cSource, const ibValue& cLanguage)
{
	const ibString& language = cLanguage.GetString();
	return ibBackendLocalization::GetTranslateGetRawLocText(
		!language.IsEmpty() ? language : ibBackendLocalization::GetUserLanguage(), cSource.GetString());
}

//--- Number in words: the core's (core/localization/numberInWords.h) - the format's L names the language, the user's when
// it names none.
#include "core/formatString.h"                  // ibFormatString - the format: L, FS, AU
#include "core/localization/numberInWords.h"   // ibNumberInWords

ibString ibValueSystemFunction::NumberInWords(const ibValue& number, const ibString& format, const ibString& subject)
{
	ibFormatString formatString = ibFormatString::Parse(format);
	if (!formatString.m_date.m_language.has_value())
		formatString.m_date.m_language = ibBackendLocalization::GetUserLanguage();
	return ibNumberInWords(number.GetNumber(), formatString, subject);
}

//--- Date and time:
//
// ⭐ THE CALENDAR IS THE DATE'S OWN (fdatetime.h). Every function below asks the date, and gets the
// answer a query's BEGINOFPERIOD / ENDOFPERIOD / DATEADD / YEAR gives over the same value - one
// calendar for the script, the query and the server. An EndOf* is the LAST SECOND of its period, so
// `date <= EndOfQuart(d)` keeps the quarter's last day; a week runs Monday to Sunday; a month after
// the 31st of January is the last day of February, at the same time of day.
ibValue ibValueSystemFunction::CurrentDate()
{
	return ibValue(ibDateTime::Now());   // the machine's clock, read as what it shows (fdatetime.h)
}

ibValue ibValueSystemFunction::WorkingDate() {
	// Session-aware via ibSession::Current() — when a worker scope is
	// active the session's m_workDate is used; otherwise process-wide
	// ms_workDate (codeRunner / pre-Connect bootstrap).
	const ibDateTime d = ibSession::Current() != nullptr
		? ibSession::Current()->GetWorkDate()
		: ms_workDate;
	return ibValue(d.BeginOfPeriod(ibTotalsPeriod::Day));
}

ibValue ibValueSystemFunction::AddMonth(const ibValue& cData, int nMonthAdd)
{
	return ibValue(cData.GetDate().AddPeriods(ibTotalsPeriod::Month, nMonthAdd));
}

ibValue ibValueSystemFunction::BegOfMonth(const ibValue& cData)  { return ibValue(cData.GetDate().BeginOfPeriod(ibTotalsPeriod::Month)); }
ibValue ibValueSystemFunction::EndOfMonth(const ibValue& cData)  { return ibValue(cData.GetDate().EndOfPeriod(ibTotalsPeriod::Month)); }
ibValue ibValueSystemFunction::BegOfQuart(const ibValue& cData)  { return ibValue(cData.GetDate().BeginOfPeriod(ibTotalsPeriod::Quarter)); }
ibValue ibValueSystemFunction::EndOfQuart(const ibValue& cData)  { return ibValue(cData.GetDate().EndOfPeriod(ibTotalsPeriod::Quarter)); }
ibValue ibValueSystemFunction::BegOfYear(const ibValue& cData)   { return ibValue(cData.GetDate().BeginOfPeriod(ibTotalsPeriod::Year)); }
ibValue ibValueSystemFunction::EndOfYear(const ibValue& cData)   { return ibValue(cData.GetDate().EndOfPeriod(ibTotalsPeriod::Year)); }
ibValue ibValueSystemFunction::BegOfWeek(const ibValue& cData)   { return ibValue(cData.GetDate().BeginOfPeriod(ibTotalsPeriod::Week)); }
ibValue ibValueSystemFunction::EndOfWeek(const ibValue& cData)   { return ibValue(cData.GetDate().EndOfPeriod(ibTotalsPeriod::Week)); }
ibValue ibValueSystemFunction::BegOfDay(const ibValue& cData)    { return ibValue(cData.GetDate().BeginOfPeriod(ibTotalsPeriod::Day)); }
ibValue ibValueSystemFunction::EndOfDay(const ibValue& cData)    { return ibValue(cData.GetDate().EndOfPeriod(ibTotalsPeriod::Day)); }
ibValue ibValueSystemFunction::BegOfHour(const ibValue& cData)   { return ibValue(cData.GetDate().BeginOfPeriod(ibTotalsPeriod::Hour)); }
ibValue ibValueSystemFunction::EndOfHour(const ibValue& cData)   { return ibValue(cData.GetDate().EndOfPeriod(ibTotalsPeriod::Hour)); }

int ibValueSystemFunction::GetYear(const ibValue& cData)         { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Year)); }
int ibValueSystemFunction::GetMonth(const ibValue& cData)        { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Month)); }
int ibValueSystemFunction::GetDay(const ibValue& cData)          { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Day)); }
int ibValueSystemFunction::GetHour(const ibValue& cData)         { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Hour)); }
int ibValueSystemFunction::GetMinute(const ibValue& cData)       { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Minute)); }
int ibValueSystemFunction::GetSecond(const ibValue& cData)       { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Second)); }
ibNumber ibValueSystemFunction::GetMillisecond(const ibValue& cData) { return ibNumber(cData.GetDate().GetValue()); }
int ibValueSystemFunction::GetWeekOfYear(const ibValue& cData)   { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Week)); }
int ibValueSystemFunction::GetDayOfYear(const ibValue& cData)    { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::DayOfYear)); }
int ibValueSystemFunction::GetDayOfWeek(const ibValue& cData)    { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::WeekDay)); }
int ibValueSystemFunction::GetQuartOfYear(const ibValue& cData)  { return static_cast<int>(cData.GetDate().GetPart(ibDatePart::Quarter)); }

//--- File operations: 

#include <fstream>             // GetTempFileName — the file it makes

#include "core/fileSystem.h"   // ibCopyFile, ibRemoveFile, ibPathOf

bool ibValueSystemFunction::CopyFile(const ibString& src, const ibString& dst)
{
	return ibCopyFile(src, dst);
}

bool ibValueSystemFunction::DeleteFile(const ibString& file)
{
	return ibRemoveFile(file);
}

ibString ibValueSystemFunction::GetTempDir()
{
	// The system's folder for them, without a separator at its end - as wxFileName::GetTempDir gave it.
	std::error_code error;
	std::filesystem::path folder = std::filesystem::temp_directory_path(error);
	if (!folder.has_filename() && folder.has_relative_path())
		folder = folder.parent_path();
	return ibTextOf(folder);
}

ibString ibValueSystemFunction::GetTempFileName(const ibString& extension)
{
	// A NEW EMPTY FILE in that folder, under a name no file there has - what wxFileName::CreateTempFileName made;
	// empty when none could be made. Its extension the one asked (a leading dot or none), else .tmp: a file whose
	// format is read off its name (a sheet's Write) needs the name to say it.
	static thread_local std::mt19937 engine{ std::random_device{}() };
	const ibString suffix = extension.StartsWith(ibT(".")) ? extension.Mid(1) : extension;
	const std::filesystem::path folder = ibPathOf(GetTempDir());
	for (int attempt = 0; attempt < 100; ++attempt) {
		const std::filesystem::path name = folder
			/ ibPathOf(ibString::Format(ibT("oes%08x.%s"), static_cast<unsigned>(engine()),
				suffix.IsEmpty() ? ibString(ibT("tmp")) : suffix));
		std::error_code error;
		if (std::filesystem::exists(name, error) || error)
			continue;
		if (std::ofstream(name, std::ios::binary).is_open())
			return ibTextOf(name);
	}
	return ibString();
}

//--- Window operations:
ibBackendValueForm* ibValueSystemFunction::ActiveWindow()
{
	auto* frame = ibSession::CurrentFrame();
	return frame != nullptr ? frame->ActiveWindow() : nullptr;
}

//--- Special:

// ⭐⭐ THE DURABLE CHANNEL, and the only one a background run has. `Message` below is addressed to
// whoever is watching a window; a background session is tied to nobody, so its messages reach no one
// at all — measured, and the reason this exists (Max, 2026-09-06: *"a background job cannot send a
// message… but you can add yourself a function like writing to the registration journal"*).
//
// ⚠ THE ARGUMENTS ARE THE ROW'S OWN COLUMNS. The journal already stores a level, a category, a text
// and the OBJECT a line is about; nothing here is a shape invented for the occasion. The session is
// NOT among them — the logger stamps it, because a caller naming its own session could name somebody
// else's.
void ibValueSystemFunction::WriteJournalEvent(const ibString& strMessage, ibStatusMessage status,
	const ibString& strEvent, const ibValue& objectValue)
{
	ibLogger* const logger = ibApplicationInstance::GetLogger();
	if (logger == nullptr)
		return;             // no journal in this process — saying so is not this function's business

	// The category a caller did not give: "script" is where code written in the application lands,
	// which is what a person filters by when they want to see what an assistant's run did.
	const ibString source = ibT("script");
	const ibString event  = strEvent.IsEmpty() ? ibString(ibT("script.event")) : strEvent;

	// ⭐⭐ THE OBJECT GOES INTO THE TEXT, as its presentation — visible, findable by `contains`, and honest
	// about being text rather than a link. `Audit`'s details overload would store the value itself, and
	// it FORCES the row's level to audit: a caller writing
	// `WriteJournalEvent(text, StatusMessage.Error, …, obj)` would not find their line under
	// `level: error`. An argument stated and then ignored is worse than one refused, so the level is
	// honoured always. (Error / Warn / Info take no value; one that did is what a link here would need.)
	const ibString text = objectValue.IsEmpty()
		? strMessage
		: ibString::Format(ibT("%s [%s]"), strMessage, objectValue.GetString());

	switch (status) {
	case ibStatusMessage::ibStatusMessage_Error:   logger->Error(source, event, text); break;
	case ibStatusMessage::ibStatusMessage_Warning: logger->Warn (source, event, text); break;
	default:                                       logger->Info (source, event, text); break;
	}
}

void ibValueSystemFunction::Message(const ibString& strMessage, ibStatusMessage status)
{
	// 🛑⭐⭐ IN EVAL MODE IT USED TO GO NOWHERE, AND THAT IS WHY A SANDBOX PRINTED INTO SILENCE.
	// Returning here is right for what eval mode was built for — a watch expression, a tooltip, an
	// autocomplete probe must not talk to the person, or hovering over a variable would fill their
	// window with its own evaluation. The sandbox is evaluation by the same machinery, so its
	// `Message` calls hit this line and stopped (measured 2026-09-02: nothing arrived anywhere,
	// and I blamed a dead channel that turned out to be innocent).
	//
	// ⭐ SO THEY LEAVE BY A CHANNEL OF THEIR OWN — the results of a sandbox, read by whoever asked
	// for it and dropped by the studio. The person is debugging their own work and has no reason
	// to read somebody else's probe; the assistant cannot see into that run any other way.
	if (ibBackendException::IsEvalMode()) {

		if (debugServer != nullptr && debugServer->IsDebugging())
			debugServer->SendEvalMessage(strMessage);

		return;
	}

	// ⭐ NOTHING IS INTERCEPTED HERE, deliberately. A message needs to be readable
	// by more than the person looking at the pane — but the place to keep it is
	// the FRAME it is already handed to, which records it as data on the way to
	// the window (ibFrontendMainFrameStudio::Message). A collector here would be
	// a second road to the same fact, and second roads diverge: this one would
	// have missed everything the debugger reports, which never passes through
	// here at all.
	//
	// Frame is responsible for thread safety. Web's ibWebFrame::Message
	// queues under a mutex; desktop's eventual override (if it ever
	// touches wx UI) must marshal to the main thread itself. The old
	// `wxIsMainThread() return` guard blocked legitimate calls from the
	// per-session worker thread on web.
	if (auto* frame = ibSession::CurrentFrame())
		frame->Message(strMessage, status);
	// ⭐ …AND WITH NO WINDOW, THE BACKGROUND RUN KEEPS IT. A background session is tied to nobody, so what its
	// code said reached nothing at all — a trial run could not be heard, only its result read. The run this
	// thread is doing keeps the lines for whoever asks about it (code_status). Not a second road beside the
	// frame: where there is no frame there was no first one.
	else if (ibBackgroundRun* const run = ibBackgroundRun::Current())
		run->Say(strMessage, status);

	// ⭐⭐ AND UP THE DEBUG CHANNEL, WHEN SOMEBODY IS ATTACHED. The road has been there all along —
	// `CommandId_MessageFromServer`, which the studio parses and hands to every bridge on it —
	// and nothing ever sent one: SendErrorToClient had no callers at all (measured 2026-09-02,
	// looking for why a sandbox's printed lines never arrived). What a running application says is
	// exactly what somebody debugging it needs to read, and they are not sitting in front of its
	// window.
	//
	// (⛔ AN ORDINARY MESSAGE DOES NOT GO UP THE DEBUG CHANNEL. It was sent there for one build, and
	//  the objection is the right one: every line a running application says would storm whoever is
	//  attached, to tell them things they can already see in the window in front of them. Only
	//  EVALUATED code takes the channel — above — because that is the output nobody can see
	//  otherwise.)
}

void ibValueSystemFunction::Alert(const ibString& strMessage) //Alert
{
	// ⭐ A DIALOG THAT CANNOT OPEN STILL SAID SOMETHING. Evaluated code raising an alert gets no
	// window — correctly: a probe must not stop the person's session with a box they did not ask
	// for. But the TEXT is the whole content of that alert, and it is exactly what whoever ran the
	// code needs to read, so it goes up the eval channel MARKED for what it was: a modal the code
	// tried to open (Max, 2026-09-02).
	if (ibBackendException::IsEvalMode()) {

		if (debugServer != nullptr && debugServer->IsDebugging())
			debugServer->SendEvalMessage(ibT("(alert, not shown) ") + strMessage);

		return;
	}

	// Frontend-owned: frame knows whether to pop a wx-modal (desktop)
	// or emit a toast/HTTP notification (web). ShowModalMessage on web
	// waits in the session's pool (ibWorkerPool::Await) until the client
	// replies, running the session's work meanwhile.
	if (auto* frame = ibSession::CurrentFrame())
		frame->ShowModalMessage(strMessage, _("Warning"),
			ibProtocol::ibRequest::ibMessage::ibStyle::IconWarning | ibProtocol::ibRequest::ibMessage::ibStyle::OK);
}

ibValue ibValueSystemFunction::Question(const ibString& strMessage, ibQuestionMode mode)//Question
{
	// …AND THE SAME FOR A QUESTION, whose answer nobody can give here: the code gets the empty
	// return code it always got, and the person who ran it learns that the code STOPPED TO ASK —
	// which is often the finding itself, since a question in the middle of a calculation is why
	// the calculation never finished.
	if (ibBackendException::IsEvalMode()) {

		if (debugServer != nullptr && debugServer->IsDebugging())
			debugServer->SendEvalMessage(ibT("(question, not asked) ") + strMessage);

		return ibValue::CreateObject<ibValueEnumQuestionReturnCode>();
	}

	namespace style = ibProtocol::ibRequest::ibMessage::ibStyle;
	int wndStyle = 0;

	if (mode == ibQuestionMode::ibQuestionMode_OK)
		wndStyle = style::OK;
	else if (mode == ibQuestionMode::ibQuestionMode_OKCancel)
		wndStyle = style::OK | style::Cancel;
	else if (mode == ibQuestionMode::ibQuestionMode_YesNo)
		wndStyle = style::Yes | style::No;
	else if (mode == ibQuestionMode::ibQuestionMode_YesNoCancel)
		wndStyle = style::Yes | style::No | style::Cancel;

	// Route through the frame's MessageBox virtual so backend stays
	// wx-free here. No frame = script is running in a context without
	// UI (appserver, codeRunner) — default to "Cancel" to keep flows that
	// assume success conservative.
	auto* frame = ibSession::CurrentFrame();
	int retCode = frame != nullptr
		? frame->ShowModalMessage(strMessage, _("Question"), wndStyle | style::IconQuestion)
		: style::Cancel;

	ibQuestionReturnCode code = ibQuestionReturnCode::ibQuestionReturnCode_Yes;
	switch (retCode) {
	case style::OK:
		code = ibQuestionReturnCode::ibQuestionReturnCode_OK;
		break;
	case style::Cancel:
		code = ibQuestionReturnCode::ibQuestionReturnCode_Cancel;
		break;
	case style::Yes:
		code = ibQuestionReturnCode::ibQuestionReturnCode_Yes;
		break;
	case style::No:
		code = ibQuestionReturnCode::ibQuestionReturnCode_No;
		break;
	}

	// 🛑 MADE BY ITS REGISTERED CTOR, which fills the members' names (ibCtorEnumType::CreateObject). A bare `new`
	// left them empty, and naming the answer threw (std::map::at) — after the person had answered: the question
	// was asked and the script ended there, silently (found over the protocol, 2026-10-06).
	return ibValue::CreateEnumObject<ibValueEnumQuestionReturnCode>(code);
}

#include "backend/fileRequest.h"                     // ibRequestSaveFile, ibRequestLoadFile — a file put where the person keeps it, and one of theirs
#include "backend/system/value/valueBinaryData.h"     // SaveFile's source: bytes, or a file read whole; LoadFile's answer

bool ibValueSystemFunction::SaveFile(const ibValue& source, const ibString& name)
{
	// THE SOURCE AS A MAIL ATTACHMENT TAKES IT (InternetMailAttachments.Add): BinaryData as it is, or a file of the
	// server's read now, whole — offered under `name`, else the file's own name, bytes without one as "file".
	ibString offered = name;
	ibMemoryBuffer bytes;
	if (const ibValueBinaryData* const data = dynamic_cast<ibValueBinaryData*>(source.GetRef())) {
		bytes = data->GetBuffer();
		if (offered.IsEmpty())
			offered = !data->GetName().IsEmpty() ? data->GetName() : ibString(ibT("file"));
	}
	else if (source.GetType() == ibValueTypes::TYPE_STRING) {
		const ibString path = source.GetString();
		ibValueBinaryData::ReadWholeFile(path, ibT("SaveFile"), bytes);
		if (offered.IsEmpty())
			offered = ibTextOf(ibPathOf(path).filename());
	}
	else
		ibBackendRuntimeException::Error(_("SaveFile: the source is BinaryData or a file's name"));

	// …and, as Question, not offered where nobody can answer: evaluated code gets False, and whoever ran it learns why.
	if (ibBackendException::IsEvalMode()) {

		if (debugServer != nullptr && debugServer->IsDebugging())
			debugServer->SendEvalMessage(ibT("(file, not offered) ") + offered);

		return false;
	}

	return ibRequestSaveFile(bytes, offered);
}

ibValue ibValueSystemFunction::LoadFile(const ibString& filter)
{
	// Not asked where nobody can answer, as SaveFile is not offered: evaluated code gets what a cancel gives.
	if (ibBackendException::IsEvalMode()) {

		if (debugServer != nullptr && debugServer->IsDebugging())
			debugServer->SendEvalMessage(ibT("(file, not asked for) ") + filter);

		return ibValue();
	}

	ibMemoryBuffer bytes;
	ibString name;
	if (!ibRequestLoadFile(filter, bytes, name))
		return ibValue();   // cancelled — Undefined: a file of no bytes is a file
	const ibValuePtr<ibValueBinaryData> loaded(new ibValueBinaryData(bytes));
	loaded->SetName(name);
	return loaded;
}

void ibValueSystemFunction::SetStatus(const ibString& sStatus)
{
	if (ibBackendException::IsEvalMode())
		return;

	// Frame override owns thread safety; web's SetStatusText just stores
	// a wxString under no lock (single owner). See Message() above for
	// the reasoning behind dropping the wxIsMainThread() guard.
	if (auto* frame = ibSession::CurrentFrame())
		frame->SetStatusText(sStatus);
	// …and with no window, the background run's activity, as Message is its lines: where the run has got to, what
	// code_status and Active Users read (#646).
	else if (ibBackgroundRun* const run = ibBackgroundRun::Current())
		run->Activity(sStatus);
}

void ibValueSystemFunction::ClearMessage()
{
	if (ibBackendException::IsEvalMode())
		return;

	if (auto* frame = ibSession::CurrentFrame())
		frame->ClearMessage();
}

// ⭐⭐ THE ERROR TRIO ASKS *WHICH KIND* OF EVALUATION, NOT WHETHER IT IS ONE.
//
// A WATCH must stay out of this entirely: it runs because a tooltip appeared, it changes nothing,
// and `GetLastError` DRAINS the chain — so a watch touching these would steal the description from
// the code that is actually running, or raise an error nobody asked for.
//
// A SANDBOX is the code that is actually running. It writes, it fires handlers, and the whole of it
// is rolled back afterwards — the platform already says so and already asks this question in that
// shape elsewhere (`!IsEvalMode() || IsEvalSandbox()`, commonObject.cpp). Its `except` block has the
// same right to ask what failed as any other.
//
// 🛑 IT DID NOT, AND THE SILENCE WAS TOTAL: every `except { Message(ErrorDescription()) }` in a
// sandbox printed empty brackets — a division by zero, a query naming a table that is not there, a
// posting refused by a stock control, all identical and all blank (measured 2026-09-03: three
// probes, three empty strings). What made it hard to see is that `Raise` still threw, because THAT
// is an opcode and never came through here — so the code looked like it was working normally right
// up to the point where it had to say why it stopped.
static bool ErrorsAreSilencedHere()
{
	return ibBackendException::IsEvalMode() && !ibBackendException::IsEvalSandbox();
}

void ibValueSystemFunction::SetError(const ibString& strError)
{
	if (ErrorsAreSilencedHere())
		return;

	ibBackendRuntimeException::Error(strError);
}

void ibValueSystemFunction::Raise(const ibString& strError)
{
	if (ErrorsAreSilencedHere())
		return;

	ibBackendRuntimeException::Error(strError);
}

ibString ibValueSystemFunction::ErrorDescription()
{
	if (ErrorsAreSilencedHere())
		return ibEmptyString;

	// What the handler caught, not what the thread failed with last: undoing a transaction in a handler makes failures of its own
	// and swallows them.
	const ibProcUnitState* const state = ibSession::GetPUState();
	return state != nullptr && !state->m_caughtError.IsEmpty() ? state->m_caughtError : ibBackendException::GetLastError();
}

bool ibValueSystemFunction::IsEmptyValue(const ibValue& cData)
{
	return cData.IsEmpty();
}

void ibValueSystemFunction::SaveSettings(const ibString& strName, const ibValue& cData)
{
	ibSaveCustomSettings(strName, cData);
}

ibValue ibValueSystemFunction::RestoreSettings(const ibString& strName)
{
	return ibRestoreCustomSettings(strName);
}

// SQL / explicit NULL test (TYPE_NULL only). Distinct from IsEmptyValue / ValueIsFilled: an EMPTY
// reference or Undefined is NOT a NULL.
bool ibValueSystemFunction::IsNull(const ibValue& cData)
{
	return cData.IsNull();
}

// "Filled" = carries a real value: false for Undefined, NULL, an EMPTY reference (type chosen, no
// guid), "", 0, empty date (the value-is-filled predicate). An empty reference is "not filled"
// yet NOT IsNull — it stays a typed empty reference, matching the composite value model.
bool ibValueSystemFunction::ValueIsFilled(const ibValue& cData)
{
	return !cData.IsEmpty();
}

// ⭐ A VALUE'S PROPERTIES FILLED FROM ANOTHER'S, BY NAME (#300) — through the doors an assignment takes,
// `receiver.Name = source.Name`: a name found by each value's own lookup (a structure's keys whatever their case), read
// where it is readable, written where it is writable. With no list it fills what both sides have and the receiver can
// take, and passes over the rest; a list is asked for, so a name it gives is refused as the assignment would refuse
// it. `exclude` is found as the source finds a name. Nothing is added to the receiver.
void ibValueSystemFunction::FillPropertyValues(ibValue& receiver, ibValue& source, const ibString& list, const ibString& exclude)
{
	const auto namesOf = [](const ibString& text) {
		std::vector<ibString> names;
		for (const ibValue& part : StrSplit(ibValue(text), ibValue(ibString(ibT(","))), false)) {
			const ibString name = TrimAll(part);
			if (!name.IsEmpty())
				names.push_back(name);
		}
		return names;
	};
	const std::vector<ibString> excluded = namesOf(exclude);
	const auto isExcluded = [&](long from) {
		return std::any_of(excluded.begin(), excluded.end(),
			[&](const ibString& name) { return source.FindProp(name) == from; });
	};
	const auto copy = [&](long from, long to) {
		ibValue value;
		if (source.GetPropVal(from, value))
			receiver.SetPropVal(to, value);
	};

	const std::vector<ibString> listed = namesOf(list);
	if (!listed.empty()) {
		for (const ibString& name : listed) {
			const long from = source.FindProp(name);
			if (from >= 0 && isExcluded(from))
				continue;
			const long to = receiver.FindProp(name);
			if (from < 0 || to < 0) {
				// The side that has no such member, named as the interpreter names it (procUnit.cpp, RaiseMemberNotFound).
				const ibValue& lacking = from < 0 ? source : receiver;
				ibString type;
				try {
					type = lacking.GetClassName();
				}
				catch (const ibCoreException&) {
					type = _("this value");
				}
				const ibString similarNames = ibSimilarNames(name, lacking);
				ibBackendRuntimeException::Error(ibScriptError_MemberNotFound, name, similarNames.IsEmpty() ? type
					: ibString::Format(_("%s - a member with a similar name: %s"), type, similarNames));
			}
			if (!source.IsPropReadable(from))
				ibBackendRuntimeException::Error(ibScriptError_PropNotReadable, name);
			if (!receiver.IsPropWritable(to))
				ibBackendRuntimeException::Error(ibScriptError_PropNotWritable, name);
			copy(from, to);
		}
		return;
	}

	for (long from = 0; from < source.GetNProps(); ++from) {
		const long to = receiver.FindProp(source.GetPropName(from));
		if (to >= 0 && !isExcluded(from) && source.IsPropReadable(from) && receiver.IsPropWritable(to))
			copy(from, to);
	}
}

namespace {

// A type's name in a text, as the running application knows it - what it does not know it refuses.
ibClassId LookupType(const ibString& name)
{
	return activeMetaData != nullptr ? activeMetaData->GetIdObjectFromString(name) : ibClassId(0);
}

} // namespace

// ⭐⭐ A VALUE, AS TEXT — WRITTEN WHERE THE VALUE IS. Everything under this was already built: a
// value packs itself into an ibDataNode, the application's door adds the types only it can make
// (references, enum members), and a provider writes that node as JSON. What was missing is the one
// thing that matters in practice — a way to ask for it FROM SCRIPT, at the line where the value
// exists (Max, 2026-09-02: *"the point is that you write it as a CALL — you have a selection there
// and you see straight away what it is made of"*).
//
// Printing answers what a value LOOKS like; this answers what it IS. A structure survives the trip,
// which is the difference between reading a report and reading a sentence about one. Coverage grows
// with the types: whatever learns to pack itself is in here the day it does, with nothing to add.
ibString ibValueSystemFunction::JSONString(const ibValue& cData)
{
	// THE APPLICATION IS THE RUNNING ONE — the same one every other function in this file asks
	// for. A value's references mean nothing without it: their types exist in its registry alone.
	if (activeMetaData == nullptr || !activeMetaData->IsOpen())
		ibBackendRuntimeException::Error(_("There is no open application to write this value against"));

	ibDataNode node;
	ibSerializeValue(cData, node);   // raises on a value that cannot travel

	ibJsonProvider provider;
	provider.SetTypeResolver(ibMetaTypeResolver(activeMetaData));

	ibWriterMemory writer;
	if (!provider.Write(node, writer))
		ibBackendRuntimeException::Error(_("This value could not be written as JSON"));

	return ibString::FromUTF8(reinterpret_cast<const char*>(writer.pointer()), writer.size());
}

// …AND BACK, which is the half that lets a value be MADE from outside. Text arrives — typed by
// hand, produced by the function above, sent in over the debugger's sandbox — and becomes a value
// this application understands.
//
// ⚠ NOT EVERY WRITING SURVIVES THE RETURN TRIP. The JSON view is a rendering: a date becomes an
// ISO string, a type description is written out by name, and fields and properties flatten into one
// set (serialize/provider/jsonProvider.h says so in its own words). What comes back is what the text can
// carry, so a value that must return EXACTLY as it left travels as the binary form instead. Said
// here rather than discovered: a lossy round trip that nobody warned about is read as a defect in
// whatever used it next.
ibValue ibValueSystemFunction::JSONValue(const ibString& strJson)
{
	if (activeMetaData == nullptr || !activeMetaData->IsOpen())
		ibBackendRuntimeException::Error(_("There is no open application to read this value against"));

	ibJsonProvider provider;
	provider.SetTypeLookup(LookupType);

	const std::string utf8 = strJson.ToUtf8();

	const ibMemoryBuffer bytes(utf8.data(), utf8.length());

	ibReaderMemory reader(bytes);

	ibDataNode node;
	if (!provider.Read(reader, node))
		ibBackendRuntimeException::Error(_("This text is not JSON a value can be read from"));

	return ibDeserializeValue(node, activeMetaData);
}

#include "core/serialize/provider/xmlProvider.h"   // the node as XML — the twins of the two verbs above

// ⭐ A VALUE AS XML — JSONString's twin, with the XML provider where that one has the JSON view: the value packs
// itself into a node, the application's door adds what only it can make (references, enumeration members), and
// the provider writes the node. The XML form keeps every kind the node holds, so XMLValue reads the value back as
// it went - a structure or an array too, its elements read through the application (ibDeserializeValue), a
// reference among them. A value that cannot pack itself is refused by the door; the
// provider refuses on its own what it cannot write or read.
ibString ibValueSystemFunction::XMLString(const ibValue& value)
{
	if (activeMetaData == nullptr || !activeMetaData->IsOpen())
		ibBackendRuntimeException::Error(_("There is no open application to write this value against"));

	ibDataNode node;
	ibSerializeValue(value, node);   // raises on a value that cannot travel

	ibXmlProvider provider;
	provider.SetTypeResolver(ibMetaTypeResolver(activeMetaData));
	provider.SetTypeLookup(LookupType);   // a value's type by name only where the name reads back as it
	ibString text;
	provider.Write(node, text);
	return text;
}

// …AND BACK: the text XMLString wrote, read into a node and the node into a value — of the type the node names, as
// JSONValue reads its own.
ibValue ibValueSystemFunction::XMLValue(const ibString& text)
{
	if (activeMetaData == nullptr || !activeMetaData->IsOpen())
		ibBackendRuntimeException::Error(_("There is no open application to read this value against"));

	ibXmlProvider provider;
	provider.SetTypeLookup(LookupType);

	ibDataNode node;
	provider.Read(text, node);
	return ibDeserializeValue(node, activeMetaData);
}

ibValue ibValueSystemFunction::Evaluate(const ibString& strExpression)
{
	ibValue retValue;
	if (strExpression.IsEmpty())
		return retValue;

	// In the kind of run that asked: ordinary work writes, a watch stays a watch. A failure is an error, not a value.
	if (!ibProcUnit::Evaluate(strExpression, nullptr, retValue, false, ibBackendException::GetEvalMode()))
		ibBackendException::Error(ibT("%s"), retValue.GetString());
	return retValue;
}

void ibValueSystemFunction::Execute(const ibString& strExpression)
{
	if (ibBackendException::IsEvalMode() || strExpression.IsEmpty())
		return;

	// ⭐ ORDINARY WORK, NOT A WATCH: left to Evaluate's default the scope was a watch's, where a write answers false and
	// changes nothing. A failure is an error.
	ibValue retValue;
	if (!ibProcUnit::Evaluate(strExpression, nullptr, retValue, true, ibBackendException::GetEvalMode()))   // a test's stays a test's
		ibBackendException::Error(ibT("%s"), retValue.GetString());
}

#include "core/formatString.h"
#include <array>

// THE FORMAT STRING IS A VALUE of its own now (formatString.h) — read once, and applied by the same
// code the format string constructor prints its sample with. The reading here was the only one.
//
// ⭐ …ONCE FOR A LOOP, NOT ONCE A CALL: a script formats line after line by the few strings it is written with, and the
// reading was two thirds of the call (sampled 2026-12-23). The thread keeps the last eight it read, the oldest given up
// first. A format is held by its own count while it is applied: presenting a value may read the base, and another
// session's run may ask this thread for a format meanwhile.
ibString ibValueSystemFunction::Format(ibValue& cData, const ibString& fmt)
{
	struct ibReadFormat {
		ibString m_text;
		std::shared_ptr<const ibFormatString> m_format;
	};
	thread_local std::array<ibReadFormat, 8> s_read;
	thread_local size_t s_oldest = 0;

	std::shared_ptr<const ibFormatString> format;
	for (const ibReadFormat& one : s_read) {
		if (one.m_format && one.m_text == fmt) {
			format = one.m_format;
			break;
		}
	}
	if (!format) {
		format = std::make_shared<const ibFormatString>(ibFormatString::Parse(fmt));
		s_read[s_oldest] = { fmt, format };
		s_oldest = (s_oldest + 1) % s_read.size();
	}
	return format->Apply(cData);
}

#include "backend/system/value/valueType.h"

ibValue ibValueSystemFunction::Type(const ibValue& cTypeName)
{
	if (cTypeName.GetType() != ibValueTypes::TYPE_STRING) {
		ibBackendRuntimeException::Error(_("Cannot convert value"));
		return ibValue();
	}

	const ibString& strTypeName = cTypeName.GetString();
	if (activeMetaData == nullptr || !activeMetaData->IsRegisterCtor(strTypeName))   // no application: no such type
		ibBackendRuntimeException::Error(_("Type not found '%s'"), strTypeName);

	return new ibValueType(strTypeName);
}

ibValue ibValueSystemFunction::TypeOf(const ibValue& cData)
{
	return new ibValueType(cData);
}

int ibValueSystemFunction::Rand()
{
	// Seeded per thread: rand() was never seeded (the wxModule meant to do it was never registered), so every
	// process drew the same numbers, and its one state was shared by every session. The range stays rand()'s.
	static thread_local std::mt19937 engine{ std::random_device{}() };
	return std::uniform_int_distribution<int>(0, RAND_MAX)(engine);
}

#include "core/startProcess.h"   // ibStartProcess - a script on the server runs on a fiber, where wxExecute asserts
#include "core/system.h"         // the command line, the computer's name

int ibValueSystemFunction::ArgCount()//ArgCount
{
	return static_cast<int>(ibCommandLineArguments().size());
}

ibString ibValueSystemFunction::ArgValue(int n)//ArgValue
{
	const std::vector<ibString> args = ibCommandLineArguments();
	if (n < 0 || n >= static_cast<int>(args.size()))
		ibBackendRuntimeException::Error(_("Invalid argument index"));
	return args[n];
}

ibString ibValueSystemFunction::ComputerName()//ComputerName
{
	return ibHostName();
}

void ibValueSystemFunction::RunApp(const ibString& sCommand)//RunApp
{
	if (ibBackendException::IsEvalMode())
		return;
	if (ibBackendException::IsEvalSandbox())
		ibBackendSandboxException::Error(ibT("RunApp"));
	ibStartProcess(sCommand);
}

void ibValueSystemFunction::SetAppTitle(const ibString& sTitle)//SetAppTitle
{
	if (ibBackendException::IsEvalMode())
		return;
	if (auto* frame = ibSession::CurrentFrame())
		frame->SetTitle(sTitle);
}

ibString ibValueSystemFunction::UserDir() {
	return ibEmptyString;
}

ibString ibValueSystemFunction::UserName() {
	return appData->GetUserName();
}

ibString ibValueSystemFunction::UserPassword() {
	return appData->GetUserPassword();
}

bool ibValueSystemFunction::SingleUserMode() {
	return appData->SingleUserMode();
}

bool ibValueSystemFunction::TestingMode() {
	return ibBackendException::IsEvalSandbox();
}

void ibValueSystemFunction::SetSingleUserMode(bool on) {
	// Acquire/release single-user mode for the calling session. Throws
	// ibBackendRuntimeException with a localized reason on rejection — the
	// script's try/except is the natural retry point.
	auto* s = ibSession::Current();
	if (s == nullptr)
		ibBackendRuntimeException::Error(_("No active session"));
	s->SetSingleUser(on);
}

// The language in force — the user's own, else the application's: the one every caption is read in. Asked of the user's
// record it was empty for a user with none of their own, and in a base with no users at all.
ibString ibValueSystemFunction::GeneralLanguage() {
	return ibBackendLocalization::GetUserLanguage();
}

#include "backend/metaData.h"

void ibValueSystemFunction::EndJob(bool force) //EndJob
{
	// "End the job" ends the session, which means closing the window that
	// holds it. EndJob(False) and the user clicking [X] are therefore the
	// same event — both run the window's close path, so BeforeExit and
	// unsaved documents get their say and a refusal leaves everything
	// exactly as it was. EndJob(True) does not ask.
	if (auto* session = ibSession::Current())
		session->Close(force);
}

void ibValueSystemFunction::UserInterruptProcessing()
{
	// THE PERSON'S BREAK IS THE SESSION'S CANCEL (ibSession::Cancel), heard here as the interpreter hears it between
	// opcodes. The keyboard this process could read is the server's, not the person's.
	const ibSession* session = ibSession::Current();
	if (session != nullptr && ibRunCancelled(session->RunState()))
		ibBackendInterruptException::Error();
}

bool ibValueSystemFunction::AccessRight(const ibString& strRoleName, const ibValue& cData)
{
	const ibValueMetaObject* creator = cData.ConvertToType<ibValueMetaObject>();
	return creator != nullptr ?
		creator->AccessRight(strRoleName) : false;
}

bool ibValueSystemFunction::IsInRole(const ibValue& cData)
{
	const ibValueMetaObject* creator = activeMetaData->FindAnyObjectByFilter(cData.GetString(), g_metaRoleCLSID);
	if (creator == nullptr) return false;

	if (creator != nullptr) {
		for (const auto& role : appData->GetUserRoleArray()) {
			if (role.m_miRoleId == creator->GetAppMetaId())
				return true;
		}
	}

	return false;
}

ibValue ibValueSystemFunction::GetSharedForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl, ibValueGuid* unique)
{
	if (!request.m_formName.IsEmpty()) {

		const ibValueMetaObjectSharedForm* creator =
			activeMetaData->FindAnyObjectByFilter<ibValueMetaObjectSharedForm>(request.m_formName, g_metaSharedFormCLSID);

		if (creator != nullptr)
			return creator->GetObjectForm(ibFormRequest(ibString(), unique ? ((ibGuid)*unique) : ibGuid()), ownerControl);
	}

	ibBackendRuntimeException::Error(_("Shared form not found '%s'"), request.m_formName);
	return ibEmptyValue;
}

void ibValueSystemFunction::ShowSharedForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl, ibValueGuid* unique)
{
	if (ibBackendException::IsEvalMode())
		return;

	const ibValue& cValue = GetSharedForm(request, ownerControl, unique);

	ibBackendValueForm* valueForm = dynamic_cast<ibBackendValueForm*>(cValue.GetRef());
	if (valueForm != nullptr) valueForm->ShowForm();
}

#include "backend/system/value/valueSpreadsheet.h"

ibValue ibValueSystemFunction::GetSharedTemplate(const ibString& strTemplateName)
{
	if (!strTemplateName.IsEmpty()) {

		const ibValueMetaObjectSharedTemplate* creator =
			activeMetaData->FindAnyObjectByFilter<ibValueMetaObjectSharedTemplate>(strTemplateName, g_metaSharedTemplateCLSID);

		if (creator != nullptr)
			return creator->GetTemplateProvider().GetDataValue(creator->GetTemplateDesc(), creator->GetMetaData());
	}

	// ⭐⭐ AN EDITOR WORKING OUT WHAT IS AT A CARET IS NOT ASKING FOR THIS TEMPLATE — it is asking
	// what a template OFFERS, and a name that is not there yet is the ordinary state of a text
	// somebody is still typing. Raising turns that question into an error and leaves the asker with
	// nothing, so an EMPTY template is handed back: same type, same surface, no content (Max,
	// 2026-09-07: *"instead of undefined just return an empty table"*).
	//
	// ⚠ AND IT IS THE PRECOMPILE KIND SPECIFICALLY, not eval mode at large. A WATCH is a question
	// about a run in progress and its answer has to be exact — handing a debugger an empty template
	// where the script named a missing one would hide the very fault it is watching for. The two
	// only differ here, which is why the kind exists (backend_core.h, eval_complete).
	if (ibBackendException::IsEvalComplete())
		return new ibValueSpreadsheetDocument();

	ibBackendRuntimeException::Error(_("Shared template not found '%s'"), strTemplateName);
	return ibEmptyValue;
}

void ibValueSystemFunction::BeginTransaction()
{
	if (ibBackendException::IsEvalMode())
		return;

	ses_query->BeginTransaction();
}

void ibValueSystemFunction::CommitTransaction()
{
	if (ibBackendException::IsEvalMode())
		return;

	ses_query->Commit();
}

void ibValueSystemFunction::RollBackTransaction()
{
	if (ibBackendException::IsEvalMode())
		return;

	ses_query->RollBack();
}

//****************************************************************************
//*                                  Jobs                                    *
//****************************************************************************

int ibValueSystemFunction::RunScheduledJobs()
{
	// Evaluating a watch expression in the debugger must not start work — the
	// same guard the transaction verbs above use.
	if (ibBackendException::IsEvalMode())
		return 0;

	ibJobManager* const manager = ibApplicationInstance::GetJobManager();
	if (manager == nullptr)
		return 0;   // no appData (launcher / pre-bootstrap) — nothing scheduled

	// Returns as soon as the due jobs are handed to their sessions. Waiting here
	// would block the caller — and the common caller is a form's idle handler.
	return manager->Tick();
}

bool ibValueSystemFunction::RunJob(const ibString& strJobName)
{
	if (ibBackendException::IsEvalMode())
		return false;

	ibJobManager* const manager = ibApplicationInstance::GetJobManager();
	if (manager == nullptr)
		return false;

	return manager->Execute(strJobName);
}

#include "backend/system/value/valueArray.h"
#include "backend/system/value/valueBackgroundJob.h"

ibValue ibValueSystemFunction::RunBackground(const ibString& strProcedureName, ibValue* pArgs,
	const ibString& strKey, const ibString& strDescription)
{
	// Starting work from a watch expression would be a side effect of LOOKING at
	// something — the same reason the transaction verbs guard on this.
	if (ibBackendException::IsEvalMode())
		return ibEmptyValue;

	ibJobManager* const manager = ibApplicationInstance::GetJobManager();
	if (manager == nullptr)
		ibBackendRuntimeException::Error(_("Background job: the application is not running"));

	// Flatten the Array into positional arguments. Anything else non-empty is a
	// caller mistake worth naming — silently treating it as "no arguments" would
	// start a procedure with the wrong signature and fail deep inside it.
	std::vector<ibValue> args;
	if (pArgs != nullptr && !pArgs->IsEmpty()) {
		ibValueArray* const array = pArgs->ConvertToType<ibValueArray>();
		if (array == nullptr)
			ibBackendRuntimeException::Error(_("Background job: the second argument must be an Array"));

		ibValue count;
		array->CallAsFunc(array->FindMethod(ibT("Count")), count, nullptr, 0);
		const long n = count.GetInteger();
		args.reserve(static_cast<std::size_t>(n > 0 ? n : 0));
		for (long i = 0; i < n; ++i) {
			ibValue item, index(static_cast<signed int>(i));
			ibValue* params[] = { &index, nullptr };
			array->CallAsFunc(array->FindMethod(ibT("Get")), item, params, 1);
			args.push_back(item);
		}
	}

	// StartBackground gates the arguments and throws on a mutable one, so a bad
	// call lands here, on the caller's stack, with the script's try/except as the
	// natural handling point. So does a key still held by an active run of the same procedure.
	ibBackgroundRequest request;
	request.m_method = strProcedureName;
	request.m_key = strKey;
	request.m_description = strDescription;
	return new ibValueBackgroundJob(manager->StartBackground(request, args));
}