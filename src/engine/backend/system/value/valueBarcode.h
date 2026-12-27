#ifndef __VALUE_BARCODE_H__
#define __VALUE_BARCODE_H__

#include "backend/compiler/value.h"
#include "core/graphics/barcode.h"

// ⭐ A TEXT AS THE CODE A SCANNER READS, made by a script: a goods' number under its bars, a payment's text as a QR code.
//
//     code = New Barcode(BarcodeType.EAN13, "482000000001");
//     code.Text;            // 4820000000017 - with the check digit, worked out
//     code.ShowText = True;               // …written under the bars
//     tag.Picture = code.GetPicture();   // a drawing of a sheet, a picture on a form
//
// The type and the text are the code's from the first: a text it does not carry is refused as it is built, in words. How it
// is drawn is said after, before its picture is asked for.
void ibValueBarcode_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

class BACKEND_API ibValueBarcode : public ibValueStaticMembers<&ibValueBarcode_BindNames> {
	enum Prop {
		enType,
		enText,
		enShowText,
		enErrorCorrection,
		enRotation,
	};
	enum Func {
		enGetPicture,
	};
public:

	ibValueBarcode();

	virtual bool IsEmpty() const override { return !m_barcode.IsOk(); }
	virtual ibString GetString() const override { return m_barcode.GetText(); }

	virtual bool Init() override;                                             // refused: a code is built for a type and a text
	virtual bool Init(ibValue** paParams, const long lSizeArray) override;   // New Barcode(type, text)

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

private:
	ibBarcode m_barcode;
};

#pragma region enumeration
#include "backend/compiler/enumUnit.h"

class ibValueEnumBarcodeType : public ibValueEnumeration<ibBarcodeType> {
public:
	ibValueEnumBarcodeType() : ibValueEnumeration() {}

	// A code is its standard's name, the same in every language - not a catalog entry.
	virtual void CreateEnumeration() override {
		AddEnumeration(ibBarcodeType_EAN13,              ibT("EAN13"),               ibT("EAN-13"));
		AddEnumeration(ibBarcodeType_EAN8,               ibT("EAN8"),                ibT("EAN-8"));
		AddEnumeration(ibBarcodeType_UPCA,               ibT("UPCA"),                ibT("UPC-A"));
		AddEnumeration(ibBarcodeType_UPCE,               ibT("UPCE"),                ibT("UPC-E"));
		AddEnumeration(ibBarcodeType_ITF14,              ibT("ITF14"),               ibT("ITF-14"));
		AddEnumeration(ibBarcodeType_GS1_128,            ibT("GS1_128"),             ibT("GS1-128"));
		AddEnumeration(ibBarcodeType_GS1DataBar,         ibT("GS1DataBar"),          ibT("GS1 DataBar"));
		AddEnumeration(ibBarcodeType_GS1DataBarExpanded, ibT("GS1DataBarExpanded"),  ibT("GS1 DataBar Expanded"));
		AddEnumeration(ibBarcodeType_Code128,            ibT("Code128"),             ibT("Code 128"));
		AddEnumeration(ibBarcodeType_Code93,             ibT("Code93"),              ibT("Code 93"));
		AddEnumeration(ibBarcodeType_Code39,             ibT("Code39"),              ibT("Code 39"));
		AddEnumeration(ibBarcodeType_Code39Extended,     ibT("Code39Extended"),      ibT("Code 39 Extended"));
		AddEnumeration(ibBarcodeType_Interleaved2of5,    ibT("Interleaved2of5"),     ibT("Interleaved 2 of 5"));
		AddEnumeration(ibBarcodeType_Codabar,            ibT("Codabar"),             ibT("Codabar"));
		AddEnumeration(ibBarcodeType_QRCode,             ibT("QRCode"),              ibT("QR Code"));
		AddEnumeration(ibBarcodeType_GS1QRCode,          ibT("GS1QRCode"),           ibT("GS1 QR Code"));
		AddEnumeration(ibBarcodeType_DataMatrix,         ibT("DataMatrix"),          ibT("Data Matrix"));
		AddEnumeration(ibBarcodeType_GS1DataMatrix,      ibT("GS1DataMatrix"),       ibT("GS1 DataMatrix"));
		AddEnumeration(ibBarcodeType_PDF417,             ibT("PDF417"),              ibT("PDF417"));
		AddEnumeration(ibBarcodeType_Aztec,              ibT("Aztec"),               ibT("Aztec"));
	}
};

class ibValueEnumBarcodeErrorCorrection : public ibValueEnumeration<ibBarcodeErrorCorrection> {
public:
	ibValueEnumBarcodeErrorCorrection() : ibValueEnumeration() {}

	virtual void CreateEnumeration() override {
		AddEnumeration(ibBarcodeErrorCorrection_Low,      ibT("Low"),      ibTRANSLATE("Low (7 %)"));
		AddEnumeration(ibBarcodeErrorCorrection_Medium,   ibT("Medium"),   ibTRANSLATE("Medium (15 %)"));
		AddEnumeration(ibBarcodeErrorCorrection_Quartile, ibT("Quartile"), ibTRANSLATE("Quartile (25 %)"));
		AddEnumeration(ibBarcodeErrorCorrection_High,     ibT("High"),     ibTRANSLATE("High (30 %)"));
	}
};
#pragma endregion

#endif // !__VALUE_BARCODE_H__
