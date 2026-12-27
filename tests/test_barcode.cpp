////////////////////////////////////////////////////////////////////////////
//	Description : a text as the code a scanner reads
////////////////////////////////////////////////////////////////////////////
//
// ibBarcode (core/graphics/barcode.h): what a code of each type carries, the text it is read back with, and the drawing it
// is handed over as. That a scanner reads the bars is zint's own tests' to say; what is asked here is what is ours - the
// text, the refusal, the margin and the sides.

#include <gtest/gtest.h>

#include <string>

#include "core/core_exception.h"
#include "core/graphics/barcode.h"

namespace {

std::string DrawnAs(const ibBarcode& code) { return code.CreatePicture().ToSvg(0).ToUtf8(); }

// What the refusal says; empty - the text was taken.
std::string RefusalOf(ibBarcodeType type, const ibString& text)
{
	try {
		const ibBarcode code(type, text);
		return std::string();
	}
	catch (const ibCoreException& err) {
		return err.GetErrorDescription().ToUtf8();
	}
}

}

// A goods' number is read back with its check digit, given or worked out.
TEST(Barcode, AGoodsNumberHasItsCheckDigit)
{
	EXPECT_EQ(ibBarcode(ibBarcodeType_EAN13, ibT("482000000001")).GetText().ToUtf8(), "4820000000017");
	EXPECT_EQ(ibBarcode(ibBarcodeType_EAN13, ibT("4820000000017")).GetText().ToUtf8(), "4820000000017");
	EXPECT_EQ(ibBarcode(ibBarcodeType_EAN8, ibT("9638507")).GetText().ToUtf8(), "96385074");
	EXPECT_EQ(ibBarcode(ibBarcodeType_UPCA, ibT("03600029145")).GetText().ToUtf8(), "036000291452");
	EXPECT_EQ(ibBarcode(ibBarcodeType_ITF14, ibT("1482000000001")).GetText().ToUtf8().size(), 14u);
}

// …and any other text is the one given.
TEST(Barcode, AnyOtherTextIsReadBackAsGiven)
{
	EXPECT_EQ(ibBarcode(ibBarcodeType_Code128, ibT("SALE-000221")).GetText().ToUtf8(), "SALE-000221");
	EXPECT_EQ(ibBarcode(ibBarcodeType_GS1_128, ibT("(01)04820000000017(10)A7")).GetText().ToUtf8(), "(01)04820000000017(10)A7");
	const ibString word = ibString::FromUTF8("Рахунок № 221");
	EXPECT_TRUE(ibBarcode(ibBarcodeType_QRCode, word).GetText() == word);
}

// A text the type does not carry is refused, the text and the type named.
TEST(Barcode, ATextTheTypeDoesNotCarryIsRefused)
{
	EXPECT_NE(RefusalOf(ibBarcodeType_EAN13, ibT("4820000000018")).find("EAN-13"), std::string::npos) << "a wrong check digit";
	EXPECT_NE(RefusalOf(ibBarcodeType_EAN13, ibT("48A")).find("48A"), std::string::npos) << "a letter in a goods' number";
	EXPECT_NE(RefusalOf(ibBarcodeType_Code128, ibString::FromUTF8("Склад")).find("Code 128"), std::string::npos) << "Cyrillic in bars";
	for (const ibBarcodeType type : { ibBarcodeType_EAN13, ibBarcodeType_Code128, ibBarcodeType_QRCode })
		EXPECT_FALSE(RefusalOf(type, ibString()).empty()) << "nothing to carry";
	EXPECT_FALSE(RefusalOf(static_cast<ibBarcodeType>(0), ibT("1")).empty()) << "no such type";
}

// Every type draws: a picture with a size of its own.
TEST(Barcode, EveryTypeIsDrawn)
{
	const struct { ibBarcodeType type; const ibChar* text; } codes[] = {
		{ ibBarcodeType_EAN13, ibT("4820000000017") }, { ibBarcodeType_EAN8, ibT("96385074") }, { ibBarcodeType_UPCA, ibT("036000291452") },
		{ ibBarcodeType_UPCE, ibT("01234565") }, { ibBarcodeType_Code39, ibT("ABC-123") }, { ibBarcodeType_Code93, ibT("Abc-123") },
		{ ibBarcodeType_Code128, ibT("SALE-000221") }, { ibBarcodeType_GS1_128, ibT("(01)04820000000017(10)A7") },
		{ ibBarcodeType_Interleaved2of5, ibT("123456") }, { ibBarcodeType_ITF14, ibT("1482000000001") }, { ibBarcodeType_Codabar, ibT("A12345B") },
		{ ibBarcodeType_QRCode, ibT("https://bank.gov.ua") }, { ibBarcodeType_DataMatrix, ibT("0104820000000017") },
		{ ibBarcodeType_PDF417, ibT("000221") }, { ibBarcodeType_Aztec, ibT("000221") },
		{ ibBarcodeType_EAN13, ibT("4820000000017+12") }, { ibBarcodeType_GS1DataBar, ibT("0482000000001") },
		{ ibBarcodeType_GS1DataBarExpanded, ibT("(01)04820000000017(10)A7") }, { ibBarcodeType_Code39Extended, ibT("Abc-123") },
		{ ibBarcodeType_GS1QRCode, ibT("(01)04820000000017") }, { ibBarcodeType_GS1DataMatrix, ibT("(01)04820000000017(17)271231") } };
	for (const auto& code : codes) {
		const ibBarcode made(code.type, code.text);
		EXPECT_EQ(made.GetType(), code.type);
		const ibSize size = made.CreatePicture().GetSize();
		EXPECT_TRUE(size.m_width > 0 && size.m_height > 0) << code.type;
		EXPECT_TRUE(made.CreatePicture().Scale(ibSize(200, 100)).IsOk()) << code.type;
	}
}

// A code of squares is square: the light margin is the same on every side.
TEST(Barcode, SquaresAreSquare)
{
	const ibSize square = ibBarcode(ibBarcodeType_QRCode, ibT("A1")).CreatePicture().GetSize();
	EXPECT_EQ(square.m_width, square.m_height);
}

// The text under the bars is written when it is asked for, letter to letter.
TEST(Barcode, TheTextIsWrittenWhenAskedFor)
{
	ibBarcode code(ibBarcodeType_EAN13, ibT("4820000000017"));
	EXPECT_EQ(DrawnAs(code).find("<text"), std::string::npos);
	code.ShowText();
	EXPECT_NE(DrawnAs(code).find("<text"), std::string::npos);
	EXPECT_NE(DrawnAs(code).find(">4</text>"), std::string::npos) << "the first digit stands alone, with no space a drawer would count";
}

// Turned, it is as high as it was wide; by any other number than a quarter it is refused.
TEST(Barcode, ATurnedCodeLiesOnItsSide)
{
	ibBarcode code(ibBarcodeType_Code128, ibT("SALE-000221"));
	const ibSize straight = code.CreatePicture().GetSize();
	code.SetRotation(90);
	const ibSize turned = code.CreatePicture().GetSize();
	EXPECT_TRUE(turned == ibSize(straight.m_height, straight.m_width));
	EXPECT_THROW(code.SetRotation(45), ibCoreException);
	EXPECT_EQ(code.GetRotation(), 90);
}

// The more of a QR code may be lost, the larger it is.
TEST(Barcode, CorrectionMakesAQrCodeLarger)
{
	ibBarcode code(ibBarcodeType_QRCode, ibT("https://bank.gov.ua/ua/payments/project-iban"));
	code.SetErrorCorrection(ibBarcodeErrorCorrection_Low);
	const ibSize low = code.CreatePicture().GetSize();
	code.SetErrorCorrection(ibBarcodeErrorCorrection_High);
	EXPECT_GT(code.CreatePicture().GetSize().m_width, low.m_width);
}
