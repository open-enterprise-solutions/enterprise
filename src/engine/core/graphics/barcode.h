#ifndef __CORE_BARCODE_H__
#define __CORE_BARCODE_H__

////////////////////////////////////////////////////////////////////////////
// ibBarcode — A TEXT AS THE CODE A SCANNER READS: the bars of a goods' number, the squares of a QR code.
////////////////////////////////////////////////////////////////////////////
//
// The code is a drawing (ibPicture, an SVG), so it goes wherever a picture does — into a sheet's drawing, onto paper, into
// a PDF, onto a form, to a browser — and each side draws it at the size it takes there: there is no width nor height to
// give it here. What a scanner needs is in the drawing itself: the light margin round the code, its ground white under
// whatever it is put on.
//
// THE CODES ARE ZINT'S (src/3rdparty/zint, a submodule taken as it is released, as lunasvg is for SVG): it lays the bars and
// the squares by each code's own standard, and says what a code does not carry. Read in barcode.cpp alone.
//
////////////////////////////////////////////////////////////////////////////

#include "core/core.h"
#include "core/fstring.h"
#include "core/graphics/picture.h"

// The number is what a value of a script is stored by: appended, never inserted.
enum ibBarcodeType {
	// Goods, in bars.
	ibBarcodeType_EAN13 = 1,         // 13 digits, the last one the check digit; `+12` after them, a magazine's issue
	ibBarcodeType_EAN8,              // …8 of them, for a small packing
	ibBarcodeType_UPCA,              // …12, North America's
	ibBarcodeType_UPCE,              // …the same, shortened
	ibBarcodeType_ITF14,             // …14: a carton of goods, printed on the carton itself
	ibBarcodeType_GS1_128,           // named parts - (01) a goods' number, (10) a lot, (17) a date - in one Code 128
	ibBarcodeType_GS1DataBar,        // …a goods' number alone, in less room: loose goods, a coupon
	ibBarcodeType_GS1DataBarExpanded,// …and its parts, in rows
	// A number of one's own, in bars.
	ibBarcodeType_Code128,           // Latin letters, digits and signs, digits in pairs
	ibBarcodeType_Code93,            // …set wider
	ibBarcodeType_Code39,            // capital letters and digits
	ibBarcodeType_Code39Extended,    // …and every Latin letter and sign, two for one
	ibBarcodeType_Interleaved2of5,   // digits, an even number of them
	ibBarcodeType_Codabar,           // digits between letters A to D: libraries, blood banks, parcels
	// Any text in UTF-8, in squares.
	ibBarcodeType_QRCode,
	ibBarcodeType_GS1QRCode,         // …named parts, as GS1_128's
	ibBarcodeType_DataMatrix,        // the smallest: a mark on a part, a medicine, an excise stamp
	ibBarcodeType_GS1DataMatrix,     // …named parts
	ibBarcodeType_PDF417,            // rows of bars: documents, tickets
	ibBarcodeType_Aztec              // tickets on a telephone's screen
};

// How much of a QR code may be lost - dirt, a fold, a logo over its middle - and be read still.
enum ibBarcodeErrorCorrection {
	ibBarcodeErrorCorrection_Low = 1,    // 7 %
	ibBarcodeErrorCorrection_Medium,     // 15 %
	ibBarcodeErrorCorrection_Quartile,   // 25 %
	ibBarcodeErrorCorrection_High        // 30 %
};

class CORE_API ibBarcode {
public:

	ibBarcode() = default;
	// Refused in words when a code of the type does not carry the text (ibCoreException).
	ibBarcode(ibBarcodeType type, const ibString& text);

	bool IsOk() const { return !m_text.IsEmpty(); }

	ibBarcodeType GetType() const { return m_type; }
	// The text the code carries: a goods' number with its check digit, worked out when it was left off.
	const ibString& GetText() const { return m_text; }

	// The text written under the bars, for a person to type when the scanner fails. A code of squares has none.
	void ShowText(bool show = true) { m_showText = show; }
	bool IsTextShown() const { return m_showText; }

	// …of a QR code; another code takes its standard's own, and keeps this unread.
	void SetErrorCorrection(ibBarcodeErrorCorrection correction) { m_errorCorrection = correction; }
	ibBarcodeErrorCorrection GetErrorCorrection() const { return m_errorCorrection; }

	// Turned clockwise, in degrees: 0, 90, 180 or 270 - any other is refused.
	void SetRotation(int degrees);
	int GetRotation() const { return m_rotation; }

	// The code, drawn.
	ibPicture CreatePicture() const;

private:
	ibBarcodeType            m_type = ibBarcodeType_EAN13;
	ibString                 m_text;
	bool                     m_showText = false;
	ibBarcodeErrorCorrection m_errorCorrection = ibBarcodeErrorCorrection_Medium;
	int                      m_rotation = 0;
};

#endif // !__CORE_BARCODE_H__
