#include "core/graphics/barcode.h"

#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>

#include "core/core_exception.h"
#include "core/localization/dictionary.h"   // _() — the refusal's words

#include <zint.h>

namespace {

// How a type is asked of zint, and what is its own.
struct ibBarcodeKind {
	ibBarcodeType m_type;
	const char*   m_name;         // the standard's, the same in every language
	int           m_symbology;    // zint's number for it
	int           m_inputMode;    // how zint reads the text
	bool          m_checkDigit;   // the last digit is worked out, or checked: the text is read back with it
};

const int s_parts = GS1_MODE | GS1PARENS_MODE;   // (01)04820000000017(10)A7 — each part's name in brackets

// ⭐ A TEXT IN SQUARES GOES AS ITS UTF-8 BYTES (DATA_MODE), which every telephone reads: told it is a text (UNICODE_MODE),
// zint sets Cyrillic in ISO 8859-5 and marks it so, and half the readers show it as Latin. Bars have no such letters, and
// told it is a text it refuses them.
const ibBarcodeKind s_barcodeKinds[] = {
	{ ibBarcodeType_EAN13,              "EAN-13",                   BARCODE_EAN13,       UNICODE_MODE, true },
	{ ibBarcodeType_EAN8,               "EAN-8",                    BARCODE_EAN8,        UNICODE_MODE, true },
	{ ibBarcodeType_UPCA,               "UPC-A",                    BARCODE_UPCA,        UNICODE_MODE, true },
	{ ibBarcodeType_UPCE,               "UPC-E",                    BARCODE_UPCE,        UNICODE_MODE, true },
	{ ibBarcodeType_ITF14,              "ITF-14",                   BARCODE_ITF14,       UNICODE_MODE, true },
	{ ibBarcodeType_GS1_128,            "GS1-128",                  BARCODE_GS1_128,     s_parts,      false },
	{ ibBarcodeType_GS1DataBar,         "GS1 DataBar",              BARCODE_DBAR_OMN,    UNICODE_MODE, false },
	{ ibBarcodeType_GS1DataBarExpanded, "GS1 DataBar Expanded",     BARCODE_DBAR_EXPSTK, s_parts,      false },
	{ ibBarcodeType_Code128,            "Code 128",                 BARCODE_CODE128,     UNICODE_MODE, false },
	{ ibBarcodeType_Code93,             "Code 93",                  BARCODE_CODE93,      UNICODE_MODE, false },
	{ ibBarcodeType_Code39,             "Code 39",                  BARCODE_CODE39,      UNICODE_MODE, false },
	{ ibBarcodeType_Code39Extended,     "Code 39 Extended",         BARCODE_EXCODE39,    UNICODE_MODE, false },
	{ ibBarcodeType_Interleaved2of5,    "Interleaved 2 of 5",       BARCODE_C25INTER,    UNICODE_MODE, false },
	{ ibBarcodeType_Codabar,            "Codabar",                  BARCODE_CODABAR,     UNICODE_MODE, false },
	{ ibBarcodeType_QRCode,             "QR Code",                  BARCODE_QRCODE,      DATA_MODE,    false },
	{ ibBarcodeType_GS1QRCode,          "GS1 QR Code",              BARCODE_QRCODE,      s_parts,      false },
	{ ibBarcodeType_DataMatrix,         "Data Matrix",              BARCODE_DATAMATRIX,  DATA_MODE,    false },
	{ ibBarcodeType_GS1DataMatrix,      "GS1 DataMatrix",           BARCODE_DATAMATRIX,  s_parts,      false },
	{ ibBarcodeType_PDF417,             "PDF417",                   BARCODE_PDF417,      DATA_MODE,    false },
	{ ibBarcodeType_Aztec,              "Aztec",                    BARCODE_AZTEC,       DATA_MODE,    false },
};

const ibBarcodeKind& KindOf(ibBarcodeType type)
{
	for (const ibBarcodeKind& kind : s_barcodeKinds) {
		if (kind.m_type == type)
			return kind;
	}
	ibCoreException::Error(_("Unknown barcode type: %d"), static_cast<int>(type));
}

struct ibZintDelete {
	void operator()(zint_symbol* symbol) const { ZBarcode_Delete(symbol); }
};
using ibZintSymbol = std::unique_ptr<zint_symbol, ibZintDelete>;

// ⭐ THE LETTERS UNDER THE BARS AS EVERY SIDE DRAWS THEM ALIKE. Zint sets them among line ends, which a drawer counts as a
// space: the first digit of an EAN-13, placed by its right edge, went over the picture's side. And it names faces a server
// has not: the one the program ships stands before the general word.
std::string AdjustText(std::string svg)
{
	for (size_t at = svg.find("<text"); at != std::string::npos; at = svg.find("<text", at + 1)) {
		const size_t from = svg.find('>', at) + 1, end = svg.find("</text>", from);
		const size_t first = svg.find_first_not_of(" \r\n", from), last = svg.find_last_not_of(" \r\n", end - 1);
		if (first < end)
			svg.replace(from, end - from, svg.substr(first, last - first + 1));
	}
	for (const auto& [asked, shipped] : { std::pair(", monospace\"", ", Liberation Mono, monospace\""), std::pair(", Arial, sans-serif\"", ", Liberation Sans, Arial, sans-serif\"") }) {
		for (size_t at = svg.find(asked); at != std::string::npos; at = svg.find(asked, at + std::strlen(shipped)))
			svg.replace(at, std::strlen(asked), shipped);
	}
	return svg;
}

// The code laid, not drawn yet — or refused in words: the text, the type, and what zint says is wrong.
ibZintSymbol LayCode(const ibBarcodeKind& kind, const ibString& text, ibBarcodeErrorCorrection correction)
{
	const std::string bytes = text.ToUtf8();
	if (bytes.empty())
		ibCoreException::Error(_("A barcode carries a text, and none was given"));

	ibZintSymbol symbol(ZBarcode_Create());
	if (symbol == nullptr)
		throw std::bad_alloc();
	symbol->symbology = kind.m_symbology;
	symbol->input_mode = kind.m_inputMode;
	symbol->output_options |= BARCODE_QUIET_ZONES | COMPLIANT_HEIGHT | BARCODE_MEMORY_FILE;   // the standard's margins and height
	if (kind.m_symbology == BARCODE_QRCODE)
		symbol->option_1 = static_cast<int>(correction);

	if (ZBarcode_Encode(symbol.get(), reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<int>(bytes.size())) >= ZINT_ERROR)
		ibCoreException::Error(_("%s does not carry '%s': %s"), ibString::FromUTF8(kind.m_name), text, ibString::FromUTF8(symbol->errtxt));
	return symbol;
}

}

ibBarcode::ibBarcode(ibBarcodeType type, const ibString& text) : m_type(type), m_text(text)
{
	const ibBarcodeKind& kind = KindOf(type);
	const ibZintSymbol symbol = LayCode(kind, text, m_errorCorrection);
	if (kind.m_checkDigit)
		m_text = ibString::FromUTF8(reinterpret_cast<const char*>(symbol->text), static_cast<size_t>(symbol->text_length));
}

void ibBarcode::SetRotation(int degrees)
{
	if (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270)
		ibCoreException::Error(_("A barcode is turned by 0, 90, 180 or 270 degrees, not by %d"), degrees);
	m_rotation = degrees;
}

ibPicture ibBarcode::CreatePicture() const
{
	const ibBarcodeKind& kind = KindOf(m_type);
	const ibZintSymbol symbol = LayCode(kind, m_text, m_errorCorrection);
	symbol->show_hrt = m_showText ? 1 : 0;
	std::strcpy(symbol->outfile, "barcode.svg");
	if (ZBarcode_Print(symbol.get(), m_rotation) >= ZINT_ERROR)
		ibCoreException::Error(_("The barcode '%s' could not be drawn: %s"), m_text, ibString::FromUTF8(symbol->errtxt));

	const std::string svg(reinterpret_cast<const char*>(symbol->memfile), static_cast<size_t>(symbol->memfile_size));
	return ibPicture::FromSvg(ibString::FromUTF8(AdjustText(svg)));
}
