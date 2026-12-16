#ifndef __PRINT_PARAMETERS_H__
#define __PRINT_PARAMETERS_H__

/////////////////////////////////////////////////////////////////////////////
// Name:        core/print/printParameters.h
// Purpose:     how a document goes on paper - the page, its turn, the margins, the scale
/////////////////////////////////////////////////////////////////////////////

#include "core/core.h"
#include "core/fstring.h"

// ⭐ HOW A DOCUMENT GOES ON PAPER — settings, not content. Not in our own sheet's layout: how it will be printed is not
// known until it is, by whom, on what. A script says it for a sheet (SpreadsheetDocument.PageSize, PageWidth,
// PageHeight, PageOrientation, the four margins, PrintScale), the PDF a server writes reads it, the client's print
// window opens with it and a person's Page Setup there is the document's from then on, printed or not — kept, if the
// document names a key, in the settings storage under it (SpreadsheetDocument.PrintParametersKey,
// backend/settings/settingsPrint.h). An Excel workbook keeps its own, as Excel does: read with the file and written
// back into it (sheetFormatXlsx.h). A text's are the program's page setup (deskgui/docview/print/printout.h), where a
// scale does not act. The node travels on the client protocol and in the settings, nowhere else. Values are appended,
// never inserted: a script's enumeration holds their numbers.

// A paper by its name, upright, in millimetres. Papers are many: a page is its width and height, a name is how a
// script and a person call the ones everybody has — a label or a till roll is Custom, its size said in numbers.
struct ibPageSize {
	const ibChar* m_name;
	int m_width;
	int m_height;
};

// ISO 216 and the North American sizes
inline constexpr ibPageSize g_pageSizes[] = {
	{ ibT("A3"), 297, 420 },
	{ ibT("A4"), 210, 297 },
	{ ibT("A5"), 148, 210 },
	{ ibT("A6"), 105, 148 },
	{ ibT("B4"), 250, 353 },
	{ ibT("B5"), 176, 250 },
	{ ibT("Letter"), 216, 279 },
	{ ibT("Legal"), 216, 356 },
	{ ibT("Executive"), 184, 267 },
	{ ibT("Tabloid"), 279, 432 }
};

// the name of a page whose size is its numbers
inline constexpr const ibChar* g_customPageSize = ibT("Custom");

enum ibPageOrientation {
	ibPageOrientation_Portrait = 0,
	ibPageOrientation_Landscape
};

// How big the sheet is drawn on the page — as a spreadsheet program asks it. A fit never shrinks the sheet below
// g_scalePercentMin: what does not fit at it goes on to the next pages, as a spreadsheet program's does.
enum ibPrintScale {
	ibPrintScale_Actual = 0,   // as it is: wider or longer than a page, it goes on to the next
	ibPrintScale_FitPage,      // the sheet whole on one page
	ibPrintScale_FitWidth,     // its columns across one page, its rows on as many as they take
	ibPrintScale_FitHeight,    // its rows down one page, its columns on as many as they take
	ibPrintScale_Percent       // the percent it holds (m_scalePercent)
};

// the percents m_scalePercent takes; a fit's least scale is the smallest
inline constexpr int g_scalePercentMin = 10;
inline constexpr int g_scalePercentMax = 400;

struct ibPrintParameters {

	bool operator==(const ibPrintParameters& rhs) const = default;

	// The page by its name: the size of g_pageSizes it is, else Custom.
	ibString GetPageSize() const {
		for (const ibPageSize& known : g_pageSizes) {
			if (known.m_width == m_pageWidth && known.m_height == m_pageHeight)
				return known.m_name;
		}
		return g_customPageSize;
	}

	// …and set by it: a name of g_pageSizes sets the width and the height, Custom keeps the ones it holds;
	// false — a name it does not know, the page as it was.
	bool SetPageSize(const ibString& name) {
		if (name.IsSameAs(g_customPageSize, false))
			return true;
		for (const ibPageSize& known : g_pageSizes) {
			if (name.IsSameAs(known.m_name, false)) {
				m_pageWidth = known.m_width;
				m_pageHeight = known.m_height;
				return true;
			}
		}
		return false;
	}

	// The paper's size in millimetres, turned as it is printed.
	int GetPaperWidth() const { return m_orientation == ibPageOrientation_Landscape ? m_pageHeight : m_pageWidth; }
	int GetPaperHeight() const { return m_orientation == ibPageOrientation_Landscape ? m_pageWidth : m_pageHeight; }

	// …and the scale the sheet is drawn at, for a page whose room for the sheet is pageWidth × pageHeight and a sheet
	// of sheetWidth × sheetHeight, in the same units: 1 as it is; a fit never enlarges, nor goes below g_scalePercentMin.
	double GetScale(double pageWidth, double pageHeight, double sheetWidth, double sheetHeight) const {
		const double across = sheetWidth > pageWidth && sheetWidth > 0 ? pageWidth / sheetWidth : 1.0;
		const double down = sheetHeight > pageHeight && sheetHeight > 0 ? pageHeight / sheetHeight : 1.0;
		double fit = 1.0;
		switch (m_scale) {
		case ibPrintScale_FitPage: fit = across < down ? across : down; break;
		case ibPrintScale_FitWidth: fit = across; break;
		case ibPrintScale_FitHeight: fit = down; break;
		case ibPrintScale_Percent: return m_scalePercent > 0 ? m_scalePercent / 100.0 : 1.0;
		default: return 1.0;
		}
		constexpr double least = g_scalePercentMin / 100.0;
		return fit < least ? least : fit;
	}

	// the page upright, in millimetres — A4
	int m_pageWidth = 210;
	int m_pageHeight = 297;

	ibPageOrientation m_orientation = ibPageOrientation_Portrait;

	// in millimetres
	int m_marginLeft = 10;
	int m_marginTop = 10;
	int m_marginRight = 10;
	int m_marginBottom = 10;

	ibPrintScale m_scale = ibPrintScale_Actual;
	int m_scalePercent = 100;
};

class CORE_API ibPrintParametersMemory {
public:
	// node form — only what differs from the default is written, as a cell does
	static bool ReadNode(const class ibDataValue& value, ibPrintParameters& printParams);
	static bool WriteNode(class ibDataValue& value, const ibPrintParameters& printParams);
};

#endif // !__PRINT_PARAMETERS_H__
