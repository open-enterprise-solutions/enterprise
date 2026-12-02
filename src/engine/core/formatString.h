#ifndef __FORMAT_STRING_H__
#define __FORMAT_STRING_H__

////////////////////////////////////////////////////////////////////////////
// The FORMAT STRING — `NFD=2; NGS= ; BT=Yes` — as a value.
////////////////////////////////////////////////////////////////////////////
//
// What `Format(value, format)` reads, and what the format string constructor edits. The text is
// how a format is WRITTEN DOWN; what it IS is below: which codes there are (ibFormatCode), which
// values each applies to (ibFormatKind — the constructor's tabs) and one structure per kind with a
// field per code. The text is read once, in Parse, and written once, in Render; Apply is the
// function itself, so the constructor's sample line prints exactly what a running module prints.
//
// ⚠ AN ABSENT CODE AND AN EMPTY ONE ARE DIFFERENT, which is why every field is optional: no `NZ`
// prints a zero as a number, `NZ=` prints it as nothing at all.
//
// ⚠ A CODE THIS ENGINE DOES NOT READ IS KEPT, not dropped (m_other): somebody wrote it, and a window
// that rewrites the string must not lose it on the way through.
//
////////////////////////////////////////////////////////////////////////////

#include <optional>
#include <utility>
#include <vector>

#include "core/fdatetime.h"
#include "core/fnumber.h"
#include "core/core.h"    // ibValueTypes, ibDateFractions — what a type description is asked

class ibVariant;

// Which values a code applies to.
enum class ibFormatKind {
	Number,
	Date,
	Boolean,
};

// Every code Format reads. The names they are written with are in the table behind CodeName.
enum class ibFormatCode {
	NumberDigits,              // ND  - total significant digits, trailing zeros trimmed
	NumberFractionDigits,      // NFD - digits after the point, always that many
	NumberDecimalSeparator,    // NDS - the character between the whole and the fraction
	NumberGroupSeparator,      // NGS - the character between digit groups (groups of three unless NG)
	NumberGroupSize,           // NG  - digits per group
	NumberZero,                // NZ  - what a zero prints as
	DatePattern,               // DF  - yyyy/yy/y year, MMMM/MMM/MM/M month, dddd/ddd/dd/d day,
	                           //       HH/H hours (hh/h on a 12-hour clock), mm/m minutes, ss/s seconds, tt AM/PM
	DateEmpty,                 // DE  - what an empty date prints as
	BooleanTrue,               // BT  - what True prints as
	BooleanFalse,              // BF  - what False prints as
	// Appended, never inserted: a code's position is the order of the constructor's tabs.
	NumberLeadingZero,         // NLZ - pad the whole part with zeros up to ND - NFD digits
	DateLocalFormat,           // DLF - a preset: D, DD, T, DT, DDT (date, long date, time, both, long date and time)
	Language,                  // L   - the language the names are said in (ru, uk_UA), the thread's when absent; and the
	                           //       one whose separators a number is written with, a point and a no-break space when absent
};

// The patterns a date pattern is usually one of. `Custom` is any other.
enum class ibDatePreset {
	Custom,
	Date,                      // dd.MM.yyyy
	DateTime,                  // dd.MM.yyyy HH:mm:ss
	Time,                      // HH:mm:ss
	HoursMinutes,              // HH:mm
	MonthYear,                 // MM.yyyy
	Year,                      // yyyy
	Sortable,                  // yyyy-MM-dd
};

struct CORE_API ibNumberFormat {
	std::optional<int>       m_digits;             // ND
	std::optional<int>       m_fractionDigits;     // NFD
	std::optional<ibChar> m_decimalSeparator;   // NDS
	std::optional<ibChar> m_groupSeparator;     // NGS
	std::optional<int>       m_groupSize;          // NG
	std::optional<ibString>  m_zero;               // NZ
	std::optional<ibString>  m_leadingZero;        // NLZ (present = pad; the value is not read)

	bool operator == (const ibNumberFormat& other) const;
};

struct CORE_API ibDateFormat {
	std::optional<ibString>  m_pattern;            // DF
	std::optional<ibString>  m_empty;              // DE
	std::optional<ibString>  m_localFormat;        // DLF - used when DF is absent
	std::optional<ibString>  m_language;           // L   - the language of the names MMMM, MMM, dddd, ddd, tt spell, a
	                                               //       number's separators and its words (numberInWords.h)

	bool operator == (const ibDateFormat& other) const;
};

struct CORE_API ibBooleanFormat {
	std::optional<ibString>  m_true;               // BT
	std::optional<ibString>  m_false;              // BF

	bool operator == (const ibBooleanFormat& other) const;
};

class CORE_API ibFormatString {
public:

	ibNumberFormat  m_number;
	ibDateFormat    m_date;
	ibBooleanFormat m_boolean;

	// The codes Format does not read, each as written - kept, and written back after the others.
	std::vector<std::pair<ibString, ibString>> m_other;

	// The text read and written: `CODE=value` pairs separated by `;`. A value that is all space is a
	// space (`NGS= ` groups digits with one), any other is trimmed.
	static ibFormatString Parse(const ibString& text);
	// …written into `formatString` in place, the codes the text names. False when it names none.
	static bool Parse(const ibString& text, ibFormatString& formatString);
	ibString Render() const;

	// ⭐ THE FORMAT A TYPE DESCRIPTION GIVES, written into `formatString` in place — for a number `NFD=2`
	// from Number(15,2), as many digits after the point as the type keeps, so the figures of a column line
	// up; for a date the pattern its fractions keep (date, time, both). False for a type that gives none:
	// nothing is written (docs/private/format-property.md). The description is its owner's — the engine's,
	// the client's — asked the same questions of either.
	template <class TypeDesc>
	static bool FromTypeDesc(const TypeDesc& type, ibFormatString& formatString) {
		bool written = false;

		// A number: as many digits after the point as the type keeps — `5.00`, not `5`. A number nobody bounded
		// (precision 0, "no limit" — an average, a product) keeps no count of its own and is shown as it is.
		if (type.ContainType(ibValueTypes::TYPE_NUMBER) && type.GetPrecision() > 0) {
			formatString.m_number.m_fractionDigits = type.GetScale();
			written = true;
		}

		// A date: what its fractions keep — a date alone shows no time, a time no date.
		if (type.ContainType(ibValueTypes::TYPE_DATE)) {
			switch (type.GetDateFraction()) {
			case ibDateFractions::ibDateFractions_Date:
				formatString.m_date.m_pattern = PresetPattern(ibDatePreset::Date);
				break;
			case ibDateFractions::ibDateFractions_Time:
				formatString.m_date.m_pattern = PresetPattern(ibDatePreset::Time);
				break;
			default:
				formatString.m_date.m_pattern = PresetPattern(ibDatePreset::DateTime);
				break;
			}
			written = true;
		}

		return written;
	}

	// What Format(value, this) prints: a number, a date and a boolean each by their own codes, any
	// other value as its plain string. The value is a variant — the engine's ibValue is one, the client's too —
	// asked what every value answers (variant.h: its kind, its number, date, flag, emptiness and text).
	ibString Apply(const ibVariant& value) const;

	// …THE SAME TEXT, WRITTEN INTO `result` — the form a caller showing many values uses (a column of a
	// report goes through here once per cell): a string reused row after row grows once, an ordinary
	// amount is laid out on the stack (ibNumber::ToString) and a date straight from its pattern. False when
	// the value shows as nothing.
	bool Apply(const ibVariant& value, ibString& result) const;

	// A value that can be written at all: `;` ends a pair and `=` is not kept in one, so neither
	// can stand in a text.
	static bool IsWritable(const ibString& text);

	// ONE CODE AT A TIME — the door Parse and Render go through themselves, open to a caller that edits
	// the string by code (the MCP verb `format_string`). Get answers the value in the form it is written
	// in, and nothing when the code is absent; Set reads a value exactly as Parse does; Clear removes it.
	std::optional<ibString> Get(ibFormatCode code) const;
	void Set(ibFormatCode code, const ibString& value);
	void Clear(ibFormatCode code);

	// Every code, in the order of the tabs; a code by the name it is written with; its spelling; the
	// values it applies to.
	static const std::vector<ibFormatCode>& Codes();
	static bool FindCode(const ibString& name, ibFormatCode& code);
	static const ibChar* CodeName(ibFormatCode code);
	static ibFormatKind KindOf(ibFormatCode code);

	// A preset's pattern (empty for Custom), and the preset a pattern is (Custom when none).
	static ibString PresetPattern(ibDatePreset preset);
	static ibDatePreset PresetOf(const ibString& pattern);

	bool operator == (const ibFormatString& other) const;
};

#endif
