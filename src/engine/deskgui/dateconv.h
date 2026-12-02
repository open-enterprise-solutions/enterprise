#ifndef _DESKGUI_DATECONV_H__
#define _DESKGUI_DATECONV_H__

// A DATE ACROSS TO wx's AND BACK — the pickers' wxDateTime, and the pattern they write it in. wx's base only, no widget
// header: the tests that hold the core's date against wx's build without wx's GUI.

#include <wx/datetime.h>

#include "core/fdatetime.h"                  // ibDateTime
#include "core/localization/datePattern.h"   // ibDatePattern - the pattern the language writes a date in
#include "core/localization/dictionary.h"    // ibDictionary::GetProcessLanguage - the language the client speaks

namespace typeConv
{
	// A date crosses by its LOCAL PARTS and by nothing else: the reading 10:30 is the wxDateTime whose local time is
	// 10:30, on whichever machine, and back. The empty date and an invalid wxDateTime are each other's - "no date" on
	// either side - so a NULL column, an unset bound or a cleared picker crosses both ways as itself. The one place
	// this is not an identity is a local time the machine does not have (02:30 on the morning its clocks go forward):
	// wx moves that instant an hour on, and a reading carried across and back has moved with it.
	inline wxDateTime DateTimeToWxDateTime(const ibDateTime& date) {
		if (date.IsEmpty())
			return wxDateTime();
		ibDateTimeParts parts;
		date.ToParts(parts);
		return wxDateTime(static_cast<wxDateTime::wxDateTime_t>(parts.m_day), static_cast<wxDateTime::Month>(parts.m_month - 1),
			parts.m_year, static_cast<wxDateTime::wxDateTime_t>(parts.m_hour), static_cast<wxDateTime::wxDateTime_t>(parts.m_minute),
			static_cast<wxDateTime::wxDateTime_t>(parts.m_second), static_cast<wxDateTime::wxDateTime_t>(parts.m_millisecond));
	}

	inline ibDateTime WxDateTimeToDateTime(const wxDateTime& moment) {
		if (!moment.IsValid())
			return ibDateTime();
		const wxDateTime::Tm tm = moment.GetTm();
		return ibDateTime(tm.year, static_cast<unsigned>(tm.mon) + 1, tm.mday, tm.hour, tm.min, tm.sec, tm.msec);
	}

	// The pattern a language writes a date in (ibDatePattern, core/localization/datePattern.h - the engine's letters)
	// in wx's format letters, for a picker that writes and reads its text through wxDateTime: `dd.MM.yyyy` is
	// `%d.%m.%Y`. Its digits only: a name - a month's, a weekday's, AM or PM - is the core's, and wx would write its own.
	inline wxString DatePatternToWxFormat(const ibString& pattern) {
		wxString format;
		for (size_t i = 0; i < pattern.Len();) {
			const char16_t c = pattern[i];
			if (c == u'\'') {   // quoted text stands as written
				size_t close = i + 1;
				for (; close < pattern.Len() && pattern[close] != u'\''; ++close)
					format += pattern[close] == u'%' ? wxString(wxT("%%")) : wxString(static_cast<wchar_t>(pattern[close]));
				i = close + 1;
				continue;
			}
			size_t run = 1;
			while (i + run < pattern.Len() && pattern[i + run] == c)
				++run;
			switch (c) {
				case u'y': format += run == 2 ? wxT("%y") : wxT("%Y"); break;
				case u'M': wxASSERT_MSG(run <= 2, "a month's name is the core's"); format += wxT("%m"); break;
				case u'd': wxASSERT_MSG(run <= 2, "a weekday's name is the core's"); format += wxT("%d"); break;
				case u'H': format += wxT("%H"); break;
				case u'h': format += wxT("%I"); break;
				case u'm': format += wxT("%M"); break;
				case u's': format += wxT("%S"); break;
				case u't': wxFAIL_MSG("AM or PM is the core's"); break;
				default:
					for (size_t n = 0; n < run; ++n)
						format += c == u'%' ? wxString(wxT("%%")) : wxString(static_cast<wchar_t>(c));
			}
			i += run;
		}
		return format;
	}

	// The short date of the language the client speaks (CLDR's `yMMdd`) in wx's letters - what wxGetUIDateFormat was, by
	// wx's locale ("C" here).
	inline wxString UIDateFormat() {
		return DatePatternToWxFormat(ibDatePattern(ibT("yMMdd"), ibDictionary::GetProcessLanguage()));
	}
}

#endif
