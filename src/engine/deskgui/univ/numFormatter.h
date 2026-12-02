#ifndef _DESKGUI_UNIV_NUMFORMATTER_H_
#define _DESKGUI_UNIV_NUMFORMATTER_H_

// ibNumberFormatter - a number as the text of the library's editors and back, in the separators of the language the
// client speaks: the core's (ibDecimalSeparator / ibGroupSeparator, CLDR's by ICU), where wxNumberFormatter, whose
// verbs these are, asked wx's locale - "C" here, a point in every language. Written for the library, not taken from
// wx: no currencies, and a group is three digits, as the engine's Format groups them.

#include "deskgui/deskgui.h"

class DESKGUI_API ibNumberFormatter {
public:
	enum Style {
		Style_None             = 0x00,
		Style_WithThousandsSep = 0x01,
		Style_NoTrailingZeroes = 0x02,   // a fraction's only
		Style_SignPlus         = 0x04,
		Style_SignSpace        = 0x08
	};

	// The text of a whole number, and of a fraction with `precision` digits after its separator.
	static wxString ToString(long val, int style = Style_WithThousandsSep);
#ifdef wxHAS_LONG_LONG_T_DIFFERENT_FROM_LONG
	static wxString ToString(wxLongLong_t val, int style = Style_WithThousandsSep);
#endif
	static wxString ToString(wxULongLong_t val, int style = Style_WithThousandsSep);
	static wxString ToString(double val, int precision, int style = Style_WithThousandsSep);
	// A fraction by a printf format, with the language's separator in it.
	static wxString Format(const wxString& format, double val);

	// The number a text holds, its groups' separators taken out; false for a text that holds none. An unsigned one
	// refuses a minus.
	static bool FromString(wxString s, long* val);
#ifdef wxHAS_LONG_LONG_T_DIFFERENT_FROM_LONG
	static bool FromString(wxString s, wxLongLong_t* val);
#endif
	static bool FromString(wxString s, wxULongLong_t* val);
	static bool FromString(wxString s, double* val);

	// The character between the whole and the fraction.
	static wxChar GetDecimalSeparator();
};

#endif
