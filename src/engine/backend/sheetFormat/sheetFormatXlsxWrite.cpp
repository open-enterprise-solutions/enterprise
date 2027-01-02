////////////////////////////////////////////////////////////////////////////
//	Description : our document, written out as an Excel workbook
////////////////////////////////////////////////////////////////////////////

// ⭐ AN .xlsx IS A ZIP OF XML PARTS, and this file writes the six a workbook
// cannot do without:
//
//   [Content_Types].xml          what each part is
//   _rels/.rels                  where the workbook is
//   xl/workbook.xml              the one sheet, named
//   xl/_rels/workbook.xml.rels   where the sheet and the styles are
//   xl/styles.xml                the fonts, fills, borders and alignments used
//   xl/worksheets/sheet1.xml     the cells themselves
//
// Text goes inline (`t="inlineStr"`), so there is no shared-string table to keep
// in step — a table that buys nothing until a document repeats the same string
// thousands of times, and costs a second index that can disagree with the cells.

#include "backend/sheetFormat/sheetFormatXlsx.h"
#include "backend/backend_localization.h"   // a caption goes out in one language

#include "core/fnumber.h"                    // ibNumber - a cell's text read as a number
#include "core/localization/numberSeparator.h"   // ibGroupSeparator, ibDecimalSeparator - as its language writes one
#include "core/zip/zip.h"                    // ibZipWriter - the package
#include "core/spreadsheet/spreadsheetObject.h"   // a document written whole — its sheet, and how it goes on paper

#include <algorithm>
#include <functional>   // a band's sizes, asked as a picture's place is measured (Drawing)
#include <map>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// XML text — the four characters that would otherwise end the element early.
// ⚠ AND THE CONTROL CHARACTERS. A cell can hold anything a person typed; XML 1.0
// simply has no way to express most codes below 0x20, and Excel rejects the file
// rather than the cell. They are dropped, not escaped.
// ---------------------------------------------------------------------------
ibString XmlText(const ibString& text)
{
	ibString out;
	out.reserve(text.length() + 16);

	for (const ibChar ch : text) {
		switch (ch) {
		case '&':  out += ibT("&amp;");  break;
		case '<':  out += ibT("&lt;");   break;
		case '>':  out += ibT("&gt;");   break;
		case '"':  out += ibT("&quot;"); break;
		case '\'': out += ibT("&apos;"); break;
		default:
			if (ch >= 0x20 || ch == '\t' || ch == '\n' || ch == '\r')
				out += ch;
			break;
		}
	}
	return out;
}

// A1 / B12 / AA3 — the column letters Excel addresses cells by, zero-based in, one-based out.
ibString CellRef(int row, int col)
{
	ibString letters;
	for (int rest = col; ; rest = rest / 26 - 1) {
		letters.Prepend(ibString(static_cast<ibChar>(ibT('A') + rest % 26)));
		if (rest < 26)
			break;
	}
	return letters + ibString::Format(ibT("%d"), row + 1);
}

// #RRGGBB -> the ARGB hex Excel wants. Alpha is always FF: our colours have no
// transparency, and a zero alpha there reads as an invisible fill.
ibString ArgbOf(const ibColour& colour)
{
	return ibString::Format(ibT("FF%02X%02X%02X"), colour.m_red, colour.m_green, colour.m_blue);
}

// 🛑 A FRACTION AS XML WRITES IT — with a point, whatever the locale. Formatted by printf (`%.2f`), it took the
// process's: an application in Russian wrote `defaultColWidth="10,00"`, and Excel — and our own reader — took every
// width and margin for none (seen on the stand, 2026-12-16). ibNumber's text is digits, a sign and a point.
ibString DecimalOf(double value, int places)
{
	return ibNumber(value).Round(places).ToString();
}

// ⚠ IS THIS TEXT A NUMBER — asked so a number reaches Excel AS a number, which is
// what makes it summable there; `number` is the text written for it, the number's own
// (ibNumber::ToString). A cell holds a text of any kind, so it is a number only in the
// shape a number is shown in: the language's separators put as ibNumber::FromString
// knows them, a group's space before three digits and a point — `450,000.00`,
// `450 000,00` — or a literal. "1 2", "1,2,3" or "12%" stay text rather than becoming
// a silently different value: not ibNumberFromString, which is asked for a number.
bool NumberOf(const ibString& text, ibString& number)
{
	if (text.IsEmpty())
		return false;

	// ⭐⭐ A LEADING ZERO MEANS IT IS NOT A NUMBER. `00000000001` parses perfectly and is not one: the
	// zeros are part of the VALUE, and written as a number it reaches Excel as `1`, right-aligned, with
	// the document it names no longer findable by its number (Max, 2026-08-30, from the opened sheet).
	//
	// Every identifier a business system prints looks like this — document numbers, codes, article
	// numbers, account numbers — so the rule is about a whole CLASS of columns, not about one column.
	// A single `0` is still zero; a leading `+`/`-` is stepped over first.
	size_t at = 0;
	if (text[at] == ibT('+') || text[at] == ibT('-'))
		at++;
	if (at + 1 < text.length() && text[at] == ibT('0') && text[at + 1] != ibT('.') && text[at + 1] != ibT(','))
		return false;

	ibNumber read;
	const auto isNumber = [&read](const ibString& written) {
		size_t length = 0;
		return read.FromString(written, length) && length == written.length();
	};
	ibString shown = text;
	shown.Replace(ibString(ibGroupSeparator()), ibString(static_cast<ibChar>(0x00A0)));
	shown.Replace(ibString(ibDecimalSeparator()), ibT("."));
	if (!isNumber(shown) && !isNumber(text))
		return false;
	number = read.ToString();
	return true;
}

// ⭐ EXCEL NAMES A LINE, WE DESCRIBE ONE — a pen style and a width against a closed
// vocabulary of nine names. Both halves are read, because "dotted" and "thick" are
// different answers to different questions and a cell can say both.
ibString BorderStyleOf(const ibSpreadsheetBorderDescription& border)
{
	const bool heavy = border.m_width >= 3;
	const bool bold  = border.m_width == 2;

	switch (border.m_style) {
	case ibPenStyle_Transparent: return ibEmptyString;
	case ibPenStyle_Dot:         return bold || heavy ? ibT("mediumDashDotDot") : ibT("dotted");
	case ibPenStyle_ShortDash:
	case ibPenStyle_LongDash:    return bold || heavy ? ibT("mediumDashed") : ibT("dashed");
	case ibPenStyle_DotDash:     return bold || heavy ? ibT("mediumDashDot") : ibT("dashDot");
	default: break;
	}
	return heavy ? ibT("thick") : (bold ? ibT("medium") : ibT("thin"));
}

// The style of one cell, as the small set of things Excel keeps per cell. Cells
// that look alike share one entry — a sheet has thousands of cells and a handful
// of looks.
//
// ⭐⭐ EVERY PROPERTY THE CELL INSPECTOR SHOWS TRAVELS (Max, 2026-08-30: *"these
// properties must move over"*, over the panel: alignment, orientation, font,
// background, text colour, four borders and their colour). The two it does not
// carry are the two that are not a LOOK at all: `Fill type` and `Details parameter`
// are what a TEMPLATE says about where a cell's text comes from — there is no
// template on the far side, only the text the fill produced.
struct CellStyle {
	ibString m_fontFace;
	int      m_fontSize = 8;
	bool     m_bold = false;
	bool     m_italic = false;
	bool     m_underlined = false;
	bool     m_struck = false;
	ibString m_textColour;    // ARGB, empty = automatic
	ibString m_fillColour;    // ARGB, empty = none
	ibString m_alignHorz;     // "", "center", "right"
	ibString m_alignVert;     // "", "center", "bottom"
	int      m_rotation = 0;  // degrees, 90 = the vertical orientation
	bool     m_wrapText = false;
	bool     m_locked = false;
	ibString m_borderStyle[4];   // left, right, top, bottom — empty = no edge
	ibString m_borderColour[4];

	bool operator<(const CellStyle& o) const
	{
		if (m_fontFace != o.m_fontFace)         return m_fontFace < o.m_fontFace;
		if (m_fontSize != o.m_fontSize)         return m_fontSize < o.m_fontSize;
		if (m_bold != o.m_bold)                 return m_bold < o.m_bold;
		if (m_italic != o.m_italic)             return m_italic < o.m_italic;
		if (m_underlined != o.m_underlined)     return m_underlined < o.m_underlined;
		if (m_struck != o.m_struck)             return m_struck < o.m_struck;
		if (m_textColour != o.m_textColour)     return m_textColour < o.m_textColour;
		if (m_fillColour != o.m_fillColour)     return m_fillColour < o.m_fillColour;
		if (m_alignHorz != o.m_alignHorz)       return m_alignHorz < o.m_alignHorz;
		if (m_alignVert != o.m_alignVert)       return m_alignVert < o.m_alignVert;
		if (m_rotation != o.m_rotation)         return m_rotation < o.m_rotation;
		if (m_wrapText != o.m_wrapText)         return m_wrapText < o.m_wrapText;
		if (m_locked != o.m_locked)             return m_locked < o.m_locked;
		for (int i = 0; i < 4; i++) {
			if (m_borderStyle[i] != o.m_borderStyle[i])   return m_borderStyle[i] < o.m_borderStyle[i];
			if (m_borderColour[i] != o.m_borderColour[i]) return m_borderColour[i] < o.m_borderColour[i];
		}
		return false;
	}
};

// The column of the cell whose run across selection (row, col) lies in — itself, where it holds the text — ibNOT_FOUND
// for none: walked left over the flagged empty cells to the one that holds it, whose run is GetCellAcrossCols.
int AcrossOwnerOf(const ibSpreadsheetDescription& sheet, int row, int col)
{
	for (int at = col; at >= 0; at--) {
		if (!sheet.IsCellAcrossSelection(row, at))
			return ibNOT_FOUND;
		if (sheet.IsEmptyCell(row, at))
			continue;
		int spanCols = 1;
		sheet.GetCellSize(row, at, nullptr, &spanCols);
		const int run = sheet.GetCellAcrossCols(row, at, sheet.GetNumberCols());
		return run > 0 && (col == at || (col >= at + spanCols && col < at + spanCols + run)) ? at : ibNOT_FOUND;
	}
	return ibNOT_FOUND;
}

// The column whose text (row, col) carries in the file — its own, but in a run across selection aligned to the right,
// which Excel has no form for: there the text goes into the run's LAST cell, aligned right in it, so Excel puts it at the
// run's right edge, where we draw it — the last cell carries the text's, and the cell that holds it carries none
// (ibNOT_FOUND).
int TextColOf(const ibSpreadsheetDescription& sheet, int row, int col)
{
	const int owner = AcrossOwnerOf(sheet, row, col);
	if (owner == ibNOT_FOUND || sheet.GetCell(row, owner)->m_style->m_alignHorz != ibAlignmentHorz_Right)
		return col;
	int spanCols = 1;
	sheet.GetCellSize(row, owner, nullptr, &spanCols);
	const int last = owner + spanCols + sheet.GetCellAcrossCols(row, owner, sheet.GetNumberCols()) - 1;
	return col == last ? owner : col == owner ? ibNOT_FOUND : col;
}

CellStyle StyleOf(const ibSpreadsheetDescription& sheet, const ibSpreadsheetCellDescription& cell)
{
	CellStyle style;

	// The text's look is the text's cell's (TextColOf) — the last cell of a run to the right takes it; the fill, the edges
	// and the lock stay the cell's own.
	const int textCol = TextColOf(sheet, cell.m_row, cell.m_col);
	const ibSpreadsheetCellDescription& text = textCol != ibNOT_FOUND && textCol != cell.m_col
		? *sheet.GetCell(cell.m_row, textCol) : cell;

	const ibFont& font = text.m_style->m_font;
	if (font.IsOk()) {
		style.m_fontFace   = font.m_faceName;
		style.m_fontSize   = font.GetPointSize();
		style.m_bold       = font.m_weight >= ibFONTWEIGHT_BOLD;
		style.m_italic     = font.m_style == ibFONTSTYLE_ITALIC;
		style.m_underlined = font.m_underlined;
		style.m_struck     = font.m_strikethrough;
	}

	if (text.m_style->m_textColour.IsOk())
		style.m_textColour = ArgbOf(text.m_style->m_textColour);
	if (cell.m_style->m_backgroundColour.IsOk())
		style.m_fillColour = ArgbOf(cell.m_style->m_backgroundColour);

	switch (text.m_style->m_alignHorz) {
	case ibAlignmentHorz_Center: style.m_alignHorz = ibT("center"); break;
	case ibAlignmentHorz_Right:  style.m_alignHorz = ibT("right");  break;
	default: break;
	}

	// ⭐ A CENTRED RUN ACROSS SELECTION IS EXCEL'S OWN `centerContinuous`: written on the cell that holds the text and
	// on every cell of its run, which is how Excel tells the run. Aligned left, Excel spills the text over the empty
	// cells after it as it stands; to the right it has no run, and the text goes into the run's last cell (TextColOf).
	const int acrossOwner = AcrossOwnerOf(sheet, cell.m_row, cell.m_col);
	if (acrossOwner != ibNOT_FOUND && sheet.GetCell(cell.m_row, acrossOwner)->m_style->m_alignHorz == ibAlignmentHorz_Center)
		style.m_alignHorz = ibT("centerContinuous");

	switch (text.m_style->m_alignVert) {
	case ibAlignmentVert_Center: style.m_alignVert = ibT("center"); break;
	case ibAlignmentVert_Bottom: style.m_alignVert = ibT("bottom"); break;
	default: break;
	}

	// TEXT ORIENTATION — ours is a direction, Excel's is an ANGLE, and the direction we
	// have is the angle it calls 90.
	if (text.m_style->m_textOrient == ibOrient_Vertical)
		style.m_rotation = 90;

	// ⚠ FIT MODE IS CARRIED AS THE NEAREST TRUE THING, and it is not the same thing.
	// `Auto` that runs on is exactly Excel's default — text spills right while the neighbour
	// is empty; `Auto` that breaks into lines (IsCellWrapped) goes as `wrapText`, and its row,
	// written without `ht`, is fitted to the lines by the reader as ours is — it comes back
	// as `Wrap`, which is all the file says. `Wrap` is exactly Excel's `wrapText`, and that
	// pair goes both ways without loss. `Clip`, the three ellipsize modes and `Mask` still
	// have no counterpart — Excel has no "cut it off", and fills a cell with `#` only for a
	// number, by itself — so they keep travelling as `wrapText`: the boundary survives the
	// trip and the manner of confining does not, which is the lesser of the two lies available.
	//
	// …save in a run across selection: Excel breaks `wrapText` at the cell's own width, and the run's text would be
	// confined to its first column — there it goes only for a cell that says Wrap.
	style.m_wrapText = acrossOwner != ibNOT_FOUND ? text.m_style->m_fitMode == ibSpreadsheetCellDescription::Mode_Wrap
		: cell.m_style->m_fitMode != ibSpreadsheetCellDescription::Mode_Auto || sheet.IsCellWrapped(cell.m_row, cell.m_col);

	// READ-ONLY is Excel's `locked`, which only bites once a sheet is protected — ours is
	// not, so this carries the fact rather than enforcing it, and a round trip keeps it.
	style.m_locked = cell.m_isReadOnly;

	// FOUR EDGES, each with its own line and its own colour — the inspector offers one
	// colour for all four, the model holds one per edge, and the wider of the two is what
	// is written.
	for (int i = 0; i < 4; i++) {
		const ibSpreadsheetBorderDescription& border = cell.m_style->m_borderAt[i];
		style.m_borderStyle[i] = BorderStyleOf(border);
		if (!style.m_borderStyle[i].IsEmpty())
			style.m_borderColour[i] = ArgbOf(border.m_colour);
	}

	return style;
}

// --- the parts ------------------------------------------------------------

// A part that did not go out fails the writer, and its Close says so.
void AddPart(ibZipWriter& zip, const ibString& name, const ibString& body)
{
	const std::string utf8 = body.ToUTF8();
	if (zip.PutNextEntry(name))
		zip.Write(utf8.data(), utf8.length());
}

ibString ContentTypes(bool drawn)
{
	return ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">")
		ibT("<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>")
		ibT("<Default Extension=\"xml\" ContentType=\"application/xml\"/>")
		ibT("<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>")
		ibT("<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>")
		ibT("<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>")
		+ ibString(drawn ? ibT("<Default Extension=\"png\" ContentType=\"image/png\"/>")
			ibT("<Override PartName=\"/xl/drawings/drawing1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.drawing+xml\"/>") : ibT(""))
		+ ibT("</Types>");
}

ibString RootRels()
{
	return ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">")
		ibT("<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>")
		ibT("</Relationships>");
}

ibString Workbook()
{
	return ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"")
		ibT(" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">")
		ibT("<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets>")
		ibT("</workbook>");
}

ibString WorkbookRels()
{
	return ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">")
		ibT("<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>")
		ibT("<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>")
		ibT("</Relationships>");
}


// --- the pictures over the cells ----------------------------------------------
//
// ⭐ A PICTURE IS A WORKBOOK'S ANCHORED DRAWING (xdr:twoCellAnchor) — two corners, each a cell and an offset in EMU, as
// ours are a cell and an offset in the sheet's units. Those are measured as the workbook measures the lines they stand
// on: a column's width goes as characters of 7 pixels, so across the columns a unit is a pixel (9525 EMU at 96 dpi); a
// row's height goes as points (ht), so down the rows a unit is a point (12700 EMU). A workbook stretches a picture over
// its anchors, so it is anchored where ours DRAWS it inside its box (ibSpreadsheetPictureDescription::GetDrawRect). An
// offset past its cell is walked on into the next ones (ibSpreadsheetDescription::GetAnchorPoint) — a workbook reads it
// inside the cell it names; a picture goes as the PNG of it at twice the size it is drawn at, or at its own when that is
// larger (ibPicture::Scale) — as a PDF takes it (ibPdfDocument::DrawPicture).
constexpr long long kEmuPerPixel = 9525;    // across the columns
constexpr long long kEmuPerPoint = 12700;   // down the rows

// The corners of an anchor, as the workbook's drawing writes them.
ibString DrawingCorners(const ibSpreadsheetAnchor& from, const ibSpreadsheetAnchor& to)
{
	return ibString::Format(ibT("<xdr:from><xdr:col>%d</xdr:col><xdr:colOff>%lld</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%lld</xdr:rowOff></xdr:from>")
		ibT("<xdr:to><xdr:col>%d</xdr:col><xdr:colOff>%lld</xdr:colOff><xdr:row>%d</xdr:row><xdr:rowOff>%lld</xdr:rowOff></xdr:to>"),
		from.m_col, from.m_colOffset * kEmuPerPixel, from.m_row, from.m_rowOffset * kEmuPerPoint,
		to.m_col, to.m_colOffset * kEmuPerPixel, to.m_row, to.m_rowOffset * kEmuPerPoint);
}

// A PICTURE OF THE DRAWING — anchored where it is drawn in its box (`place`, the sheet's units), its PNG put in `media`;
// none: nothing of it is drawn.
ibString DrawingPicture(const ibSpreadsheetDescription& sheet, const ibSpreadsheetDrawingDescription& drawing, const ibSize& place,
	size_t id, std::vector<ibMemoryBuffer>& media)
{
	const ibSpreadsheetPictureDescription& picture = drawing.m_picture;
	ibRect drawn;
	if (!picture.GetDrawRect(place, drawn) || drawn.m_width <= 0 || drawn.m_height <= 0)
		return ibString();
	const ibPicture png = picture.m_picture.ScaleForPrint(ibSize(drawn.m_width, drawn.m_height));
	// …and the part of it inside its place: one at its own size larger than the place is cut at the place's right and
	// bottom edges, as the screen and the PDF cut it — a workbook crops a picture by the share of it left out
	// (a:srcRect, in thousandths of a percent) and stretches the rest over its anchors.
	const int shownWidth = std::min(drawn.m_width, place.m_width - std::max(0, drawn.m_x));
	const int shownHeight = std::min(drawn.m_height, place.m_height - std::max(0, drawn.m_y));
	if (!png.IsOk() || shownWidth <= 0 || shownHeight <= 0)
		return ibString();
	const long long cutRight = (long long)(drawn.m_width - shownWidth) * 100000 / drawn.m_width;
	const long long cutBottom = (long long)(drawn.m_height - shownHeight) * 100000 / drawn.m_height;
	media.push_back(png.GetData());
	// The corners of what is drawn: from the box's top left corner, on by where it is drawn and by its size.
	ibSpreadsheetAnchor from = drawing.m_from, to = drawing.m_from;
	from.m_colOffset += drawn.m_x, from.m_rowOffset += drawn.m_y;
	to.m_colOffset += drawn.m_x + shownWidth, to.m_rowOffset += drawn.m_y + shownHeight;
	const size_t number = media.size();
	const ibString cut = cutRight > 0 || cutBottom > 0
		? ibString::Format(ibT("<a:srcRect r=\"%lld\" b=\"%lld\"/>"), cutRight, cutBottom) : ibString();
	return ibT("<xdr:twoCellAnchor editAs=\"twoCell\">") + DrawingCorners(sheet.GetAnchorPoint(from), sheet.GetAnchorPoint(to))
		+ ibString::Format(ibT("<xdr:pic><xdr:nvPicPr><xdr:cNvPr id=\"%zu\" name=\"%s\"/><xdr:cNvPicPr/></xdr:nvPicPr>")
			ibT("<xdr:blipFill><a:blip r:embed=\"rId%zu\"/>%s<a:stretch><a:fillRect/></a:stretch></xdr:blipFill>")
			ibT("<xdr:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%lld\" cy=\"%lld\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></xdr:spPr>")
			ibT("</xdr:pic><xdr:clientData/></xdr:twoCellAnchor>"),
			id, XmlText(drawing.m_name.IsEmpty() ? ibString::Format(ibT("Picture %zu"), number) : drawing.m_name), number,
			cut, (long long)shownWidth * kEmuPerPixel, (long long)shownHeight * kEmuPerPoint);
}

// …AND THE LINE ROUND ITS BOX, over it, with nothing in it too — a rectangle over the whole box, its line dashed as the
// drawing names a dash (a:prstDash), filled only where the drawing is a rectangle with a ground; A LINE is a workbook's
// own (prst "line"), from the box's top left corner to its bottom right one, turned over when it rises (flipV). None: it
// has neither a line nor a ground.
ibString DrawingShape(const ibSpreadsheetDescription& sheet, const ibSpreadsheetDrawingDescription& drawing, const ibSize& place, size_t id)
{
	const auto fillOf = [](const ibColour& colour) {
		return ibString::Format(ibT("<a:solidFill><a:srgbClr val=\"%02X%02X%02X\"/></a:solidFill>"), colour.m_red, colour.m_green, colour.m_blue); };
	const ibSpreadsheetBorderDescription& border = drawing.m_border;
	const bool lined = border.m_style != ibPenStyle_Transparent;
	const bool filled = drawing.m_type == ibDrawingType_Rectangle && drawing.m_shape.m_backgroundColour.IsOk();
	if (!lined && !filled)
		return ibString();
	const ibChar* dash = ibT("solid");
	switch (border.m_style) {
	case ibPenStyle_Dot:       dash = ibT("sysDot"); break;
	case ibPenStyle_ShortDash: dash = ibT("sysDash"); break;
	case ibPenStyle_DotDash:   dash = ibT("dashDot"); break;
	case ibPenStyle_LongDash:  dash = ibT("lgDash"); break;
	default: break;
	}
	const ibColour colour = border.m_colour.IsOk() ? border.m_colour : ibDefaultSpreadsheetTextColour();
	return ibT("<xdr:twoCellAnchor editAs=\"twoCell\">") + DrawingCorners(sheet.GetAnchorPoint(drawing.m_from), sheet.GetAnchorPoint(drawing.m_to))
		+ ibString::Format(ibT("<xdr:sp macro=\"\" textlink=\"\"><xdr:nvSpPr><xdr:cNvPr id=\"%zu\" name=\"Line %zu\"/><xdr:cNvSpPr/></xdr:nvSpPr>")
			ibT("<xdr:spPr><a:xfrm%s><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%lld\" cy=\"%lld\"/></a:xfrm><a:prstGeom prst=\"%s\"><a:avLst/></a:prstGeom>%s")
			ibT("<a:ln w=\"%lld\">%s</a:ln></xdr:spPr></xdr:sp><xdr:clientData/></xdr:twoCellAnchor>"),
			id, id, drawing.m_type == ibDrawingType_Line && drawing.m_shape.m_rising ? ibT(" flipV=\"1\"") : ibT(""),
			(long long)place.m_width * kEmuPerPixel, (long long)place.m_height * kEmuPerPoint,
			drawing.m_type == ibDrawingType_Line ? ibT("line") : ibT("rect"),
			filled ? fillOf(drawing.m_shape.m_backgroundColour) : ibString(ibT("<a:noFill/>")),
			(long long)std::max(border.m_width, 1) * kEmuPerPixel,
			lined ? fillOf(colour) + ibString::Format(ibT("<a:prstDash val=\"%s\"/>"), dash) : ibString(ibT("<a:noFill/>")));
}

// The drawing part, and the pictures' PNGs in their order — `xl/media/image<N>.png`; empty where nothing is drawn.
ibString Drawing(const ibSpreadsheetDescription& sheet, std::vector<ibMemoryBuffer>& media)
{
	const auto rowSize = [&sheet](int row) { return sheet.GetRowSize(row); };
	const auto colSize = [&sheet](int col) { return sheet.GetColSize(col); };
	const auto lineStart = [](int line, const std::function<int(int)>& sizeOf) {
		int at = 0;
		for (int i = 0; i < line; i++) at += sizeOf(i);
		return at;
	};
	ibString body = ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<xdr:wsDr xmlns:xdr=\"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing\"")
		ibT(" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"")
		ibT(" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");
	size_t id = 0;   // each drawn thing's in the part — the pictures' and the lines round the boxes
	for (int idx = 0; idx < sheet.GetDrawingCount(); idx++) {
		const ibSpreadsheetDrawingDescription& drawing = *sheet.GetDrawingByIdx(idx);
		const int x = lineStart(drawing.m_from.m_col, colSize) + drawing.m_from.m_colOffset;
		const int y = lineStart(drawing.m_from.m_row, rowSize) + drawing.m_from.m_rowOffset;
		const ibSize place(lineStart(drawing.m_to.m_col, colSize) + drawing.m_to.m_colOffset - x,
			lineStart(drawing.m_to.m_row, rowSize) + drawing.m_to.m_rowOffset - y);
		// …what it shows, by its type
		const ibString drawn = drawing.m_type == ibDrawingType_Picture ? DrawingPicture(sheet, drawing, place, id + 1, media) : ibString();
		if (!drawn.IsEmpty())
			body += drawn, id++;
		const ibString shape = DrawingShape(sheet, drawing, place, id + 1);
		if (!shape.IsEmpty())
			body += shape, id++;
	}
	return id > 0 ? body + ibT("</xdr:wsDr>") : ibString();
}

ibString DrawingRels(size_t count)
{
	ibString body = ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
	for (size_t at = 1; at <= count; at++)
		body += ibString::Format(ibT("<Relationship Id=\"rId%zu\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" Target=\"../media/image%zu.png\"/>"), at, at);
	return body + ibT("</Relationships>");
}

ibString SheetRels()
{
	return ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">")
		ibT("<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/drawing\" Target=\"../drawings/drawing1.xml\"/>")
		ibT("</Relationships>");
}

// ⚠ INDEX ZERO OF EVERY LIST IS RESERVED. Excel requires a default font, two
// default fills (none and gray125 — the second is never used and must still be
// there) and an empty border; a file whose indices start at the real entries
// opens as damaged.
ibString Styles(const std::vector<CellStyle>& styles)
{
	ibString xml = ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");

	// fonts
	xml += ibString::Format(ibT("<fonts count=\"%u\">"), static_cast<unsigned>(styles.size() + 1));
	// 🛑 FONT ZERO IS THE WHOLE SHEET'S DEFAULT, AND IT WAS A CONSTANT THAT CONTRADICTED OURS.
	// Excel draws every cell with no style of its own in this font, so declaring Calibri 11 while
	// this platform's own default is EIGHT POINT (ibDefaultSpreadsheetFont) made an exported blank
	// come back three points larger everywhere the layout had not been given an explicit font —
	// with the row heights and column widths still exactly right, so the text simply no longer fit
	// them. A blank that reads properly here looked broken the moment it was opened in Excel
	// (Max, 2026-09-05, on the delivery note imported from his own file: base font Arial 8 in,
	// Calibri 11 out).
	//
	// ⚠ TAKEN FROM THE DEFAULT ITSELF rather than written out again: a number repeated in a second
	// file is a number that stops agreeing the day the first one changes.
	const ibFont ordinary = ibDefaultSpreadsheetFont();
	const int defaultSize = ordinary.m_pointSize > 0
		? ordinary.GetPointSize() : 8;

	const ibString defaultFace = ordinary.m_faceName.IsEmpty()
		? ibString(ibT("Arial")) : ibString(ordinary.m_faceName);

	xml += ibString::Format(ibT("<font><sz val=\"%d\"/><name val=\"%s\"/></font>"),
		defaultSize, XmlText(defaultFace));

	for (const CellStyle& style : styles) {
		xml += ibT("<font>");
		// …and the same default where a cell names no size of its own, for the same reason.
		xml += ibString::Format(ibT("<sz val=\"%d\"/>"),
			style.m_fontSize > 0 ? style.m_fontSize : defaultSize);
		if (style.m_bold)       xml += ibT("<b/>");
		if (style.m_italic)     xml += ibT("<i/>");
		if (style.m_underlined) xml += ibT("<u/>");
		if (style.m_struck)     xml += ibT("<strike/>");
		if (!style.m_textColour.IsEmpty())
			xml += ibString::Format(ibT("<color rgb=\"%s\"/>"), style.m_textColour);
		xml += ibString::Format(ibT("<name val=\"%s\"/>"),
			XmlText(style.m_fontFace.IsEmpty() ? defaultFace : style.m_fontFace));
		xml += ibT("</font>");
	}
	xml += ibT("</fonts>");

	// fills
	xml += ibString::Format(ibT("<fills count=\"%u\">"), static_cast<unsigned>(styles.size() + 2));
	xml += ibT("<fill><patternFill patternType=\"none\"/></fill>");
	xml += ibT("<fill><patternFill patternType=\"gray125\"/></fill>");
	for (const CellStyle& style : styles) {
		if (style.m_fillColour.IsEmpty())
			xml += ibT("<fill><patternFill patternType=\"none\"/></fill>");
		else
			xml += ibString::Format(
				ibT("<fill><patternFill patternType=\"solid\"><fgColor rgb=\"%s\"/><bgColor indexed=\"64\"/></patternFill></fill>"),
				style.m_fillColour);
	}
	xml += ibT("</fills>");

	// borders
	xml += ibString::Format(ibT("<borders count=\"%u\">"), static_cast<unsigned>(styles.size() + 1));
	xml += ibT("<border><left/><right/><top/><bottom/><diagonal/></border>");
	for (const CellStyle& style : styles) {
		const ibChar* const names[4] = { ibT("left"), ibT("right"), ibT("top"), ibT("bottom") };
		xml += ibT("<border>");
		for (int i = 0; i < 4; i++) {
			if (!style.m_borderStyle[i].IsEmpty())
				xml += ibString::Format(ibT("<%s style=\"%s\"><color rgb=\"%s\"/></%s>"),
					names[i], style.m_borderStyle[i],
					style.m_borderColour[i].IsEmpty() ? ibString(ibT("FF000000")) : style.m_borderColour[i],
					names[i]);
			else
				xml += ibString::Format(ibT("<%s/>"), names[i]);
		}
		xml += ibT("<diagonal/></border>");
	}
	xml += ibT("</borders>");

	xml += ibT("<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>");

	xml += ibString::Format(ibT("<cellXfs count=\"%u\">"), static_cast<unsigned>(styles.size() + 1));
	xml += ibT("<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>");
	for (size_t i = 0; i < styles.size(); i++) {
		const CellStyle& style = styles[i];
		const unsigned at = static_cast<unsigned>(i + 1);
		xml += ibString::Format(
			ibT("<xf numFmtId=\"0\" fontId=\"%u\" fillId=\"%u\" borderId=\"%u\" xfId=\"0\"")
			ibT(" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\""),
			at, at + 1, at);

		// ⚠ THE `apply*` FLAGS ARE NOT DECORATION — an `<alignment>` written without
		// `applyAlignment="1"` is present in the file and ignored by Excel, which is the
		// worst of the three possible outcomes: it looks written and behaves unwritten.
		const bool hasAlign = !style.m_alignHorz.IsEmpty() || !style.m_alignVert.IsEmpty()
			|| style.m_rotation != 0 || style.m_wrapText;

		if (hasAlign)      xml += ibT(" applyAlignment=\"1\"");
		if (style.m_locked) xml += ibT(" applyProtection=\"1\"");

		if (hasAlign || style.m_locked) {
			xml += ibT(">");
			if (hasAlign) {
				xml += ibT("<alignment");
				if (!style.m_alignHorz.IsEmpty())
					xml += ibString::Format(ibT(" horizontal=\"%s\""), style.m_alignHorz);
				if (!style.m_alignVert.IsEmpty())
					xml += ibString::Format(ibT(" vertical=\"%s\""), style.m_alignVert);
				if (style.m_rotation != 0)
					xml += ibString::Format(ibT(" textRotation=\"%d\""), style.m_rotation);
				if (style.m_wrapText)
					xml += ibT(" wrapText=\"1\"");
				xml += ibT("/>");
			}
			if (style.m_locked)
				xml += ibT("<protection locked=\"1\"/>");
			xml += ibT("</xf>");
		}
		else {
			xml += ibT("/>");
		}
	}
	xml += ibT("</cellXfs>");

	xml += ibT("</styleSheet>");
	return xml;
}

// ⭐ HOW THE SHEET GOES ON PAPER, as Excel keeps it — the margins in inches; the paper by its number when Excel has one
// (g_xlsxPapers), else by its size; its turn; the scale a percent, or the pages a fit goes to — 1 × 1 the page, 1 × 0
// across, 0 × 1 down — which sheetPr switches on (FitsToPage). Excel's header and footer are not ours: its default.
ibString PageSetupOf(const ibPrintParameters& printParams)
{
	ibString xml = ibString::Format(
		ibT("<pageMargins left=\"%s\" right=\"%s\" top=\"%s\" bottom=\"%s\" header=\"0.3\" footer=\"0.3\"/>"),
		DecimalOf(printParams.m_marginLeft / 25.4, 4), DecimalOf(printParams.m_marginRight / 25.4, 4),
		DecimalOf(printParams.m_marginTop / 25.4, 4), DecimalOf(printParams.m_marginBottom / 25.4, 4));

	xml += ibT("<pageSetup");
	ibString paper = ibString::Format(ibT(" paperWidth=\"%dmm\" paperHeight=\"%dmm\""),
		printParams.m_pageWidth, printParams.m_pageHeight);
	for (const ibXlsxPaper& known : g_xlsxPapers) {
		if (known.m_width == printParams.m_pageWidth && known.m_height == printParams.m_pageHeight) {
			paper = ibString::Format(ibT(" paperSize=\"%d\""), known.m_code);
			break;
		}
	}
	xml += paper;

	switch (printParams.m_scale) {
	case ibPrintScale_FitPage: xml += ibT(" fitToWidth=\"1\" fitToHeight=\"1\""); break;
	case ibPrintScale_FitWidth: xml += ibT(" fitToWidth=\"1\" fitToHeight=\"0\""); break;
	case ibPrintScale_FitHeight: xml += ibT(" fitToWidth=\"0\" fitToHeight=\"1\""); break;
	case ibPrintScale_Percent: xml += ibString::Format(ibT(" scale=\"%d\""), printParams.m_scalePercent); break;
	default: break;
	}

	xml += printParams.m_orientation == ibPageOrientation_Landscape
		? ibT(" orientation=\"landscape\"/>") : ibT(" orientation=\"portrait\"/>");
	return xml;
}

// …and whether the scale is a fit: sheetPr's switch for the pages pageSetup names.
bool FitsToPage(const ibPrintParameters& printParams)
{
	return printParams.m_scale == ibPrintScale_FitPage || printParams.m_scale == ibPrintScale_FitWidth
		|| printParams.m_scale == ibPrintScale_FitHeight;
}

} // namespace

// The workbook written: the sheet, on the paper printParams says.
static bool WriteWorkbook(std::ostream& output, const ibSpreadsheetDescription& sheet,
	const ibPrintParameters& printParams)
{
	// --- the styles the cells actually use, gathered before anything is written --
	std::map<CellStyle, size_t> styleAt;
	std::vector<CellStyle>      styles;

	const int cellCount = sheet.GetCellCount();
	for (int i = 0; i < cellCount; i++) {
		const ibSpreadsheetCellDescription* cell = sheet.GetCellByIdx(i);
		if (cell == nullptr)
			continue;

		const CellStyle style = StyleOf(sheet, *cell);
		if (styleAt.try_emplace(style, styles.size()).second)
			styles.push_back(style);
	}

	// --- the sheet itself --------------------------------------------------------
	ibString body = ibT("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
		ibT("<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"")
		ibT(" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">");

	const int numCols = sheet.GetNumberCols();
	const int numRows = sheet.GetNumberRows();

	// ⭐⭐ THE OUTLINE BUTTON BELONGS TO THE LINE ABOVE ITS GROUP, and Excel assumes the opposite.
	// Its default is `summaryBelow` — the group's heading is the line AFTER the range, so the +/-
	// lands at the FOOT of every group (Max, 2026-08-30: *"the plus is at the end"*). Ours is a
	// report: the heading comes FIRST and the detail hangs under it, which is what `flatten` below
	// already says when it marks `group.m_start - 1` as the collapsed line.
	//
	// So the sheet is told which way it reads, once, instead of every group being shifted by one to
	// fit the other convention — the same fact, said where it belongs. `sheetPr` is the FIRST child
	// the schema allows, before `sheetViews`. …and, the scale a fit, that it fits (`pageSetUpPr` after `outlinePr`).
	body += ibT("<sheetPr><outlinePr summaryBelow=\"0\" summaryRight=\"0\"/>")
		+ ibString(FitsToPage(printParams) ? ibT("<pageSetUpPr fitToPage=\"1\"/>") : ibT("")) + ibT("</sheetPr>");

	// ⭐⭐ FROZEN PANES FIRST — the worksheet's children are ORDERED BY THE SCHEMA, and `sheetViews`
	// stands before `cols`: `sheetPr → dimension → sheetViews → sheetFormatPr → cols → sheetData`.
	//
	// 🛑 IT WAS APPENDED AFTER THE COLUMNS, and Excel does not report a misplaced element — it
	// declares the whole PART unreadable, throws `/xl/worksheets/sheet1.xml` away and rebuilds an
	// empty one: "Excel was able to open the file by repairing or removing the unreadable content."
	// Everything the sheet carried went with it — fills, fonts, borders, merges — which reads as "the
	// styles are not being written" while styles.xml is sitting in the archive, complete and correct
	// (Max, 2026-08-30: *"make the fill, the font, the borders be written into the Excel file"* —
	// they were; the part holding them was being discarded).
	//
	// ⚠ AND THE POSITION IS REPORTED USELESSLY: the document is written as ONE line, so every error
	// Excel finds is "line 1", whatever it is. The order is checked by reading the schema, not the log.
	if (sheet.GetRowFreeze() > 0 || sheet.GetColFreeze() > 0) {
		const ibString topLeft = CellRef(sheet.GetRowFreeze(), sheet.GetColFreeze());
		ibString pane = ibT("<pane");
		if (sheet.GetColFreeze() > 0) pane += ibString::Format(ibT(" xSplit=\"%d\""), sheet.GetColFreeze());
		if (sheet.GetRowFreeze() > 0) pane += ibString::Format(ibT(" ySplit=\"%d\""), sheet.GetRowFreeze());
		pane += ibString::Format(ibT(" topLeftCell=\"%s\" activePane=\"bottomRight\" state=\"frozen\"/>"), topLeft);

		body += ibT("<sheetViews><sheetView workbookViewId=\"0\">") + pane + ibT("</sheetView></sheetViews>");
	}

	// ⭐⭐ THE GROUPINGS TRAVEL — Excel calls them an OUTLINE and says the same thing a different way:
	// we hold a RANGE with a depth (`AddRowGroup(start, end, level)`), it holds the depth ON EACH LINE
	// (`outlineLevel`) and works the ranges out from the runs. So the ranges are flattened here, once,
	// into a level per row and per column (Max, 2026-08-30: *"we have groupings now — Excel supports
	// them too; teach it to carry them"*).
	//
	// A COLLAPSED group is two more facts and both are needed or the sheet opens wrong: the lines
	// inside it are `hidden`, and the SUMMARY line — the one before the range, where the button sits —
	// is `collapsed`. Written without the second, Excel shows a folded group with no way to open it.
	std::vector<int>  rowLevel(static_cast<size_t>(numRows) + 2, 0), colLevel(static_cast<size_t>(numCols) + 2, 0);
	std::vector<bool> rowHidden(rowLevel.size(), false), colHidden(colLevel.size(), false);
	std::vector<bool> rowCollapsed(rowLevel.size(), false), colCollapsed(colLevel.size(), false);
	int maxRowLevel = 0, maxColLevel = 0;

	const auto flatten = [](const ibSpreadsheetGroupDescription& group, std::vector<int>& level,
	                        std::vector<bool>& hidden, std::vector<bool>& collapsed, int& deepest) {
		for (unsigned int at = group.m_start; at <= group.m_end && at + 1 < level.size(); at++) {
			level[at] = std::max<int>(level[at], static_cast<int>(group.m_level));
			deepest   = std::max<int>(deepest, level[at]);
			if (group.m_collapsed)
				hidden[at] = true;
		}
		// …and the summary line, which stands BEFORE the range — the same line the grid hangs the
		// button on (ibGrid::NormalizeRowGroups).
		if (group.m_collapsed && group.m_start > 0 && group.m_start - 1 < collapsed.size())
			collapsed[group.m_start - 1] = true;
	};

	for (int i = 0; i < sheet.GetGroupNumberRows(); i++)
		if (const ibSpreadsheetGroupDescription* group = sheet.GetRowGroupByIdx(i))
			flatten(*group, rowLevel, rowHidden, rowCollapsed, maxRowLevel);
	for (int i = 0; i < sheet.GetGroupNumberCols(); i++)
		if (const ibSpreadsheetGroupDescription* group = sheet.GetColGroupByIdx(i))
			flatten(*group, colLevel, colHidden, colCollapsed, maxColLevel);

	// ⭐⭐ THE SHEET DECLARES ITS OWN DEFAULTS, and that is what makes the two programs agree about a
	// size. Excel's default row is 15 POINTS and ours is 15 — the same number in a different unit
	// (Max, 2026-08-30: *"the cell height is 15, yes — but the grid and Excel see them differently"*).
	//
	// ⭐ SO THE UNITS ARE TREATED AS THE SAME ONE, because at the default they already are: what both
	// numbers mean is ONE LINE OF THE DEFAULT FONT — 15px of an 8pt face here, 15pt of an 11pt face
	// there. Converted by 72/96 instead, a row of ours came out at 11.25 while every row that had no
	// height of its own stayed at Excel's 15, so a sheet ended up with two different "defaults" in it.
	// Written 1:1 against a declared default, a row twice the default height is twice it in both.
	//
	// ⚠ AND IT IS WRITTEN UNCONDITIONALLY: the anchor is needed whether or not the sheet has an
	// outline. Without it the numbers are read against Excel's defaults rather than against ours.
	body += ibString::Format(
		ibT("<sheetFormatPr defaultRowHeight=\"%d\" defaultColWidth=\"%s\" outlineLevelRow=\"%d\" outlineLevelCol=\"%d\"/>"),
		s_defaultRowHeight, DecimalOf(s_defaultColWidth / 7.0, 2), maxRowLevel, maxColLevel);

	// COLUMN WIDTHS — Excel counts them in characters, we in pixels; the ratio it
	// uses for the default font is 7 pixels to the character.

	// ⚠ AND A COLUMN IS WRITTEN FOR EITHER REASON — a width of its own OR a place in the outline. Kept
	// on the width alone, a grouped column of ordinary width had no `<col>` to carry its level and the
	// grouping stopped at the sheet's edge.
	//
	// ⚠ AN EMPTY `<cols/>` IS INVALID — the element requires at least one child — so the entries are
	// built first and the container is written only if there are any.
	{
		ibString cols;
		for (int col = 0; col <= numCols; col++) {
			const int width = sheet.GetColSize(col);
			const int level = (static_cast<size_t>(col) < colLevel.size()) ? colLevel[col] : 0;
			const bool sized = (width != s_defaultColWidth);
			if (!sized && level == 0)
				continue;

			// ⭐ A HIDDEN COLUMN IS A ZERO WIDTH HERE — that is what «Hide» does in the editor
			// (`ibGridEditor::OnHideCell` → `SetColSize(col, 0)`) — and it is `hidden` there. Said as a
			// width of nothing it depends on the reader's mood; said as the flag it is what it means.
			const bool hidden = (sized && width == 0)
				|| (static_cast<size_t>(col) < colHidden.size() && colHidden[col]);

			cols += ibString::Format(ibT("<col min=\"%d\" max=\"%d\""), col + 1, col + 1);
			if (sized && width > 0)
				cols += ibString::Format(ibT(" width=\"%s\" customWidth=\"1\""), DecimalOf(width / 7.0, 2));
			if (level > 0)
				cols += ibString::Format(ibT(" outlineLevel=\"%d\""), level);
			if (hidden)
				cols += ibT(" hidden=\"1\"");
			if (static_cast<size_t>(col) < colCollapsed.size() && colCollapsed[col])
				cols += ibT(" collapsed=\"1\"");
			cols += ibT("/>");
		}
		if (!cols.IsEmpty())
			body += ibT("<cols>") + cols + ibT("</cols>");
	}

	body += ibT("<sheetData>");

	for (int row = 0; row <= numRows; row++) {
		ibString cells;

		for (int col = 0; col <= numCols; col++) {
			const ibSpreadsheetCellDescription* cell = sheet.GetCell(row, col);
			if (cell == nullptr)
				continue;

			// A CELL COVERED BY A MERGE carries no value of its own — the span is
			// written once, by its owner, in <mergeCells> below.
			int spanRows = 1, spanCols = 1;
			if (cell->GetSize(&spanRows, &spanCols) == -1)
				continue;

			const auto found = styleAt.find(StyleOf(sheet, *cell));
			const unsigned styleIndex = found != styleAt.end()
				? static_cast<unsigned>(found->second + 1) : 0u;

			// The text, not the stored form: a caption written in every language goes out in one,
			// read the way the grid and the printout read it (a printed document's cells are text
			// already — a template's are not). The text of the cell it carries (TextColOf): a run to the right's is
			// in the run's last cell.
			const int textCol = TextColOf(sheet, row, col);
			const ibString value = textCol == ibNOT_FOUND ? ibString()
				: ibBackendLocalization::GetTranslateGetRawLocText(sheet.GetCell(row, textCol)->GetValue());
			if (value.IsEmpty() && styleIndex == 0)
				continue;   // nothing to say about this cell at all

			ibString number;
			if (NumberOf(value, number)) {
				cells += ibString::Format(ibT("<c r=\"%s\" s=\"%u\"><v>%s</v></c>"),
					CellRef(row, col), styleIndex, number);
			}
			else if (!value.IsEmpty()) {
				cells += ibString::Format(ibT("<c r=\"%s\" s=\"%u\" t=\"inlineStr\"><is><t xml:space=\"preserve\">%s</t></is></c>"),
					CellRef(row, col), styleIndex, XmlText(value));
			}
			else {
				cells += ibString::Format(ibT("<c r=\"%s\" s=\"%u\"/>"), CellRef(row, col), styleIndex);
			}
		}

		const int height = sheet.GetRowSize(row);
		const bool ownHeight = sheet.HasRowSize(row);   // a row without one has automatic height

		// 🛑 AN EMPTY ROW CAN STILL HAVE SOMETHING TO SAY, AND IN A PRINTED FORM IT USUALLY DOES.
		// This skipped every row with no cells in it — and a blank's GAPS are exactly that: a row
		// of four or five units with nothing written on it, which is how space between blocks is
		// made when a cell has no padding of its own. Twenty-six rows carried a height in the
		// accountant's file and sixteen came back out; the ten that went were the gutters, so the
		// vertical rhythm collapsed while every visible line was still correct (2026-09-05).
		//
		// A row is now skipped only when it has nothing at all — no cells AND no height of its own.
		if (cells.IsEmpty() && !ownHeight)
			continue;
		ibString rowTag = ibString::Format(ibT("<row r=\"%d\""), row + 1);
		// A height of its own goes across as it stands, against the default declared in `sheetFormatPr`
		// above; a row without one says nothing, and the reader fits it to its text, which is what
		// automatic height means. A height of ZERO is how «Hide» is stored here, so it is written as the
		// flag rather than as a height of nothing.
		if (ownHeight && height > 0)
			rowTag += ibString::Format(ibT(" ht=\"%d\" customHeight=\"1\""), height);
		// …AND ITS PLACE IN THE OUTLINE — the depth, whether it is folded away inside a closed group,
		// and whether it is the summary line that opens one.
		const int level = (static_cast<size_t>(row) < rowLevel.size()) ? rowLevel[row] : 0;
		if (level > 0)
			rowTag += ibString::Format(ibT(" outlineLevel=\"%d\""), level);
		if (height == 0 || (static_cast<size_t>(row) < rowHidden.size() && rowHidden[row]))
			rowTag += ibT(" hidden=\"1\"");
		if (static_cast<size_t>(row) < rowCollapsed.size() && rowCollapsed[row])
			rowTag += ibT(" collapsed=\"1\"");
		rowTag += ibT(">");

		body += rowTag + cells + ibT("</row>");
	}

	body += ibT("</sheetData>");

	// --- merged cells ------------------------------------------------------------
	ibString merges;
	unsigned mergeCount = 0;
	for (int i = 0; i < cellCount; i++) {
		const ibSpreadsheetCellDescription* cell = sheet.GetCellByIdx(i);
		if (cell == nullptr)
			continue;

		int spanRows = 1, spanCols = 1;
		if (cell->GetSize(&spanRows, &spanCols) != 1)
			continue;   // not the owner of a span

		merges += ibString::Format(ibT("<mergeCell ref=\"%s:%s\"/>"),
			CellRef(cell->m_row, cell->m_col),
			CellRef(cell->m_row + spanRows - 1, cell->m_col + spanCols - 1));
		mergeCount++;
	}
	if (mergeCount > 0)
		body += ibString::Format(ibT("<mergeCells count=\"%u\">"), mergeCount) + merges + ibT("</mergeCells>");

	// --- how it goes on paper — after the merges, before the breaks (the schema's order) ---
	body += PageSetupOf(printParams);

	// --- page breaks — the sheets a workbook would have had -----------------------
	// ⭐ A PAGE STARTS AT OUR BREAK, AND AT A WORKBOOK'S: `id` is the first line of the new page, ours as it is. The
	// list's maximum is the sheet's end, not a break, and is not written — it was, one line down, as a page break
	// after the last line.
	const int rowEnd = sheet.GetMaxRowBrake();
	const int rowBreaks = sheet.GetBrakeNumberRows() - 1;
	if (rowBreaks > 0) {
		body += ibString::Format(ibT("<rowBreaks count=\"%d\" manualBreakCount=\"%d\">"), rowBreaks, rowBreaks);
		for (int i = 0; i < sheet.GetBrakeNumberRows(); i++)
			if (sheet.GetRowBrakeByIdx(i) != rowEnd)
				body += ibString::Format(ibT("<brk id=\"%d\" max=\"16383\" man=\"1\"/>"), sheet.GetRowBrakeByIdx(i));
		body += ibT("</rowBreaks>");
	}

	const int colEnd = sheet.GetMaxColBrake();
	const int colBreaks = sheet.GetBrakeNumberCols() - 1;
	if (colBreaks > 0) {
		body += ibString::Format(ibT("<colBreaks count=\"%d\" manualBreakCount=\"%d\">"), colBreaks, colBreaks);
		for (int i = 0; i < sheet.GetBrakeNumberCols(); i++)
			if (sheet.GetColBrakeByIdx(i) != colEnd)
				body += ibString::Format(ibT("<brk id=\"%d\" max=\"1048575\" man=\"1\"/>"), sheet.GetColBrakeByIdx(i));
		body += ibT("</colBreaks>");
	}

	// --- the pictures, lines and rectangles over the cells: the sheet's drawing -----
	std::vector<ibMemoryBuffer> media;
	const ibString drawing = sheet.GetDrawingCount() > 0 ? Drawing(sheet, media) : ibString();
	if (!drawing.IsEmpty())
		body += ibT("<drawing r:id=\"rId1\"/>");

	body += ibT("</worksheet>");

	// --- write the package -------------------------------------------------------
	ibZipWriter zip(output);
	AddPart(zip, ibT("[Content_Types].xml"),        ContentTypes(!drawing.IsEmpty()));
	AddPart(zip, ibT("_rels/.rels"),                RootRels());
	AddPart(zip, ibT("xl/workbook.xml"),            Workbook());
	AddPart(zip, ibT("xl/_rels/workbook.xml.rels"), WorkbookRels());
	AddPart(zip, ibT("xl/styles.xml"),              Styles(styles));
	AddPart(zip, ibT("xl/worksheets/sheet1.xml"),   body);
	if (!drawing.IsEmpty()) {
		AddPart(zip, ibT("xl/worksheets/_rels/sheet1.xml.rels"), SheetRels());
		AddPart(zip, ibT("xl/drawings/drawing1.xml"),            drawing);
		AddPart(zip, ibT("xl/drawings/_rels/drawing1.xml.rels"), DrawingRels(media.size()));
		for (size_t at = 0; at < media.size(); at++)
			if (zip.PutNextEntry(ibString::Format(ibT("xl/media/image%zu.png"), at + 1)))
				zip.Write(media[at].GetData(), media[at].GetDataLen());
	}

	// ⚠ CLOSED EXPLICITLY, and its answer read: a zip finishes with a central
	// directory written on Close, so a stream that is merely destructed can leave a
	// file that exists, has size, and is not a zip.
	return zip.Close();
}

bool ibSheetFormatXlsx::Write(std::ostream& output, const ibSpreadsheetDescription& sheet) const
{
	return WriteWorkbook(output, sheet, ibPrintParameters());
}

bool ibSheetFormatXlsx::Write(std::ostream& output, const ibSpreadsheetObject& document) const
{
	return WriteWorkbook(output, document.GetSpreadsheetDesc(), document.GetPrintParameters());
}

///////////////////////////////////////////////////////////////////////////////
//							Runtime register
///////////////////////////////////////////////////////////////////////////////

SHEET_FORMAT_REGISTER(ibSheetFormatXlsx);
