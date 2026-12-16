#ifndef __SHEET_FORMAT_XLSX_H__
#define __SHEET_FORMAT_XLSX_H__

/////////////////////////////////////////////////////////////////////////////
// ibSheetFormatXlsx — the Excel workbook (2007 and later), read and written
// with what the tree already has: a ZIP stream and an XML parser.
//
// ⭐ NOTHING VENDORED. An .xlsx IS a zip of XML parts: the zip is the core's
// (core/zip/zip.h, over zlib), the XML is the core's own
// (core/xml/xmlDocument.h, over expat). What is written here is the mapping
// between those parts and our own document — which is the part no library could
// have supplied anyway.
//
// ⚠ THE OLD .xls IS A DIFFERENT ANIMAL and is deliberately not here: it is an
// OLE2 compound file (a filesystem inside a file) carrying a stream of BIFF
// records — its own string table, its own palette, its own formats. That is an
// arc of its own, or a third-party library and its licence. Excel itself has
// read and written .xlsx since 2007, so the practical loss is a conversion step
// on files somebody else sent (Max, 2026-08-26: "the second one is not needed
// for now").
/////////////////////////////////////////////////////////////////////////////

#include "backend/sheetFormat/sheetFormat.h"

// ⭐ EXCEL'S PAPER BY ITS NUMBER — pageSetup's paperSize (ECMA-376, ST_PaperSize): the pages of g_pageSizes that have
// one, upright, in millimetres as ours are. Any other paper goes by its size (paperWidth, paperHeight).
struct ibXlsxPaper {
	int m_code;
	int m_width;
	int m_height;
};

inline constexpr ibXlsxPaper g_xlsxPapers[] = {
	{ 9, 210, 297 },    // A4
	{ 8, 297, 420 },    // A3
	{ 11, 148, 210 },   // A5
	{ 70, 105, 148 },   // A6
	{ 12, 250, 353 },   // B4
	{ 13, 176, 250 },   // B5
	{ 1, 216, 279 },    // Letter
	{ 5, 216, 356 },    // Legal
	{ 7, 184, 267 },    // Executive
	{ 3, 279, 432 }     // Tabloid
};

class BACKEND_API ibSheetFormatXlsx : public ibSheetFormat {
public:

	virtual ibString GetName() const override { return _("Excel workbook"); }
	virtual ibString GetExtension() const override { return ibT("xlsx"); }

	// ⭐ EVERY SHEET OF THE WORKBOOK, ONE AFTER ANOTHER, with a page break between
	// them — see ibSheetFormat for why that is the right shape for us rather than
	// a loss. A single-sheet workbook therefore reads back with no break at all.
	virtual bool Read(std::istream& input, ibSpreadsheetDescription& sheet) const override;

	// …and out again as ONE sheet. The document's page breaks travel as Excel's
	// own row breaks, so a document that came from a three-sheet workbook prints
	// in three pages there too. A sheet alone goes on our default paper, as a PDF's.
	virtual bool Write(std::ostream& output, const ibSpreadsheetDescription& sheet) const override;

	// ⭐ THE DOCUMENT WHOLE — how it goes on paper is kept in the workbook, as Excel keeps it: the paper, its turn, the
	// margins and the scale (pageSetup, pageMargins, sheetPr's fitToPage). Read from the FIRST sheet, as its frozen
	// panes are — the document has one paper; what the file leaves out is our default. Written so, Excel prints the
	// workbook as the document says, and it comes back with it.
	virtual bool Read(std::istream& input, ibSpreadsheetObject& document) const override;
	virtual bool Write(std::ostream& output, const ibSpreadsheetObject& document) const override;
};

#endif // !__SHEET_FORMAT_XLSX_H__
