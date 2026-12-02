#include <wx/wxprec.h>

#include "deskgui/univ/numFormatter.h"

#include "core/localization/dictionary.h"        // ibDictionary::GetProcessLanguage - the language the client speaks
#include "core/localization/numberSeparator.h"   // ibDecimalSeparator, ibGroupSeparator - its separators, CLDR's

namespace {

wxChar GroupSeparator()
{
	return static_cast<wxChar>(ibGroupSeparator(ibDictionary::GetProcessLanguage()));
}

// The groups of three digits of the whole part, after a sign; nothing for a number in an exponent's form.
void AddGroupSeparators(wxString& s)
{
	if (s.find_first_of(wxT("eE")) != wxString::npos)
		return;
	const size_t start = s.find_first_of(wxT("0123456789"));
	if (start == wxString::npos)
		return;
	size_t end = s.find(ibNumberFormatter::GetDecimalSeparator());
	if (end == wxString::npos)
		end = s.length();
	const wxString separator(GroupSeparator());
	for (size_t at = end; at > start + 3; at -= 3)
		s.insert(at - 3, separator);
}

// A fraction's zeros at its end, and its separator with them when nothing is left after it.
void RemoveTrailingZeroes(wxString& s)
{
	if (s.find_first_of(wxT("eE")) != wxString::npos)
		return;
	const size_t separator = s.find(ibNumberFormatter::GetDecimalSeparator());
	if (separator == wxString::npos)
		return;
	size_t last = s.find_last_not_of(wxT('0'));
	if (last == separator)
		--last;
	s.erase(last + 1);
	if (s == wxT("-0"))
		s = wxT("0");
}

void AddSignPrefix(wxString& s, int style)
{
	wxASSERT_MSG(!(style & ibNumberFormatter::Style_SignPlus) || !(style & ibNumberFormatter::Style_SignSpace),
		"Style_SignPlus and Style_SignSpace are one or the other");
	if (s.empty() || s[0] == wxT('-'))
		return;
	if (style & ibNumberFormatter::Style_SignPlus)
		s.insert(0, wxT('+'));
	else if (style & ibNumberFormatter::Style_SignSpace)
		s.insert(0, wxT(' '));
}

wxString WholeNumber(wxString s, int style)
{
	wxASSERT_MSG(!(style & ibNumberFormatter::Style_NoTrailingZeroes), "a whole number has no trailing zeros");
	if (style & ibNumberFormatter::Style_WithThousandsSep)
		AddGroupSeparators(s);
	AddSignPrefix(s, style);
	return s;
}

void RemoveGroupSeparators(wxString& s)
{
	s.Replace(wxString(GroupSeparator()), wxString());
}

} // namespace

wxString ibNumberFormatter::ToString(long val, int style)
{
	return WholeNumber(wxString::Format(wxT("%ld"), val), style);
}

#ifdef wxHAS_LONG_LONG_T_DIFFERENT_FROM_LONG
wxString ibNumberFormatter::ToString(wxLongLong_t val, int style)
{
	return WholeNumber(wxString::Format(wxT("%") wxLongLongFmtSpec wxT("d"), val), style);
}
#endif

wxString ibNumberFormatter::ToString(wxULongLong_t val, int style)
{
	return WholeNumber(wxString::Format(wxT("%") wxLongLongFmtSpec wxT("u"), val), style);
}

wxString ibNumberFormatter::ToString(double val, int precision, int style)
{
	// The C locale's point - not the process's, which the language set - then the language's separator for it.
	wxString s = wxString::FromCDouble(val, precision);
	s.Replace(wxT("."), wxString(GetDecimalSeparator()), false);
	if (style & Style_WithThousandsSep)
		AddGroupSeparators(s);
	if (style & Style_NoTrailingZeroes)
		RemoveTrailingZeroes(s);
	AddSignPrefix(s, style);
	return s;
}

wxString ibNumberFormatter::Format(const wxString& format, double val)
{
	// printf writes the C library's separator, whichever it is; the language's stands in for it.
	wxString s = wxString::Format(format, val);
	const wxChar separator = GetDecimalSeparator();
	if (s.find(separator) == wxString::npos) {
		const size_t other = s.find_first_of(wxT(".,"));
		if (other != wxString::npos)
			s[other] = separator;
	}
	return s;
}

bool ibNumberFormatter::FromString(wxString s, long* val)
{
	RemoveGroupSeparators(s);
	return s.ToLong(val);
}

#ifdef wxHAS_LONG_LONG_T_DIFFERENT_FROM_LONG
bool ibNumberFormatter::FromString(wxString s, wxLongLong_t* val)
{
	RemoveGroupSeparators(s);
	return s.ToLongLong(val);
}
#endif

bool ibNumberFormatter::FromString(wxString s, wxULongLong_t* val)
{
	RemoveGroupSeparators(s);
	// ToULongLong takes a minus, as strtoull does; an unsigned number here does not.
	for (const auto c : s) {
		if (c == wxT('-'))
			return false;
		if (c != wxT(' ') && c != wxT('\t'))
			break;
	}
	return s.ToULongLong(val);
}

bool ibNumberFormatter::FromString(wxString s, double* val)
{
	RemoveGroupSeparators(s);
	s.Replace(wxString(GetDecimalSeparator()), wxT("."), false);
	return s.ToCDouble(val);
}

wxChar ibNumberFormatter::GetDecimalSeparator()
{
	return static_cast<wxChar>(ibDecimalSeparator(ibDictionary::GetProcessLanguage()));
}
