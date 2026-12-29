////////////////////////////////////////////////////////////////////////////
//	Description : our document, written out as a PDF file
////////////////////////////////////////////////////////////////////////////

// ⭐⭐ THE PRINTOUT, ONE STOREY DOWN. What the window prints (frmclient's gridPrintout.cpp, ibGrid::DrawTextRectangle)
// is laid out here by the same rules, so a sheet saved as PDF and the same sheet printed are the same pages:
//
//   the rows       a row with a height of its own keeps it; one without is as tall as its text, measured as the
//                  window measures it (ibSpreadsheetRowHeight) — in the font the page is drawn in
//   the pages      the paper, its orientation and its margins as the document says them (A4 upright, 10 mm, a sheet
//                  alone), bands of columns and of rows; a break where the sheet asks for one, never inside a merged
//                  cell unless the cell is bigger than the page; drawn at the scale the document says — as it is, a
//                  percent, or shrunk inside the margins until it goes across, down or both in one page
//   each page      the fills, then the text, then the rules — so no fill covers a neighbour's text or rule
//   a cell's text  its alignment and orientation, wrapped, cut with an ellipsis or let out over empty neighbours as
//                  its placement says, clipped to what it may cover; after the first line, whole lines only
//
// The sheet counts in pixels at 96 to the inch, which is three quarters of a point; the page in points.

#include "backend/sheetFormat/sheetFormatPdf.h"
#include "backend/backend_localization.h"   // a caption goes out in one language

#include "core/core_exception.h"         // ibCoreException — no font to write in
#include "core/fileSystem.h"        // ibProgramSubfolder, ibPathOf — the fonts the program ships
#include "core/system.h"            // ibSystemFontFolders — …and the ones the machine keeps
#include "core/graphics/fontFace.h" // ibReadFontFaces — what each of them holds
#include "core/pdf/pdfDocument.h"
#include "core/spreadsheet/spreadsheetObject.h"   // a document written whole — how it goes on paper

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>

namespace {

constexpr double kPoint = 0.75;          // one of the sheet's pixels
constexpr double kPointsInMillimetre = 72.0 / 25.4;

// The printout's numbers, in the sheet's pixels: what it takes off a cell's left before the text, the text's own
// margin at the sides, and what an automatic row leaves for the window's chrome when it breaks a line — narrower than
// the page breaks it, so paper never breaks a line the screen did not.
constexpr int kCellInset = 2;
constexpr int kTextMargin = 1;
constexpr int kChromeWrapping = 5;

/////////////////////////////////////////////////////////////////////////////
// THE FONTS THIS MACHINE HAS
/////////////////////////////////////////////////////////////////////////////

// ⭐ EVERY FACE THIS PROCESS CAN WRITE IN — the program's own folder first, then the system's, read once: a font
// installed after the first PDF is seen by the next start.
const std::vector<ibFontFace>& Faces()
{
	static const std::vector<ibFontFace> faces = [] {
		std::vector<ibFontFace> found;
		const ibString shipped = ibProgramSubfolder(ibT("fonts"));
		if (!shipped.IsEmpty())
			ibReadFontFaces(shipped, found);
		for (const ibString& folder : ibSystemFontFolders())
			ibReadFontFaces(folder, found);
		return found;
	}();
	return faces;
}

// ⭐⭐ THE FACES A SHEET'S FONT MAY BE DRAWN IN, the likeliest first: the one it names, by its family and then by its
// typographic family; for a name this machine does not have, the face its metrics were copied for, then the rest of
// its kind; then anything at all. Of a family's faces, the one that slants as asked and is nearest in weight.
std::vector<const ibFontFace*> FacesFor(const ibFont& font)
{
	const std::vector<ibFontFace>& faces = Faces();
	const bool italic = font.m_style != ibFONTSTYLE_NORMAL;

	std::vector<const ibFontFace*> chosen;
	auto offer = [&](auto&& matches) {
		const ibFontFace* best = nullptr;
		int distance = 0;
		for (const ibFontFace& face : faces) {
			if (!matches(face))
				continue;
			const int apart = (face.m_italic != italic ? 10000 : 0) + std::abs(face.m_weight - font.m_weight);
			if (best == nullptr || apart < distance) {
				best = &face;
				distance = apart;
			}
		}
		if (best != nullptr && std::find(chosen.begin(), chosen.end(), best) == chosen.end())
			chosen.push_back(best);
	};

	const ibString wanted = font.m_faceName.Lower();
	if (!wanted.IsEmpty()) {
		offer([&](const ibFontFace& face) { return face.m_family.IsSameAs(wanted, false); });
		offer([&](const ibFontFace& face) { return face.m_typographic.IsSameAs(wanted, false); });
	}

	// The kind a face is of: what it is called, else the family the sheet gave it.
	static const ibChar* const s_serif[] = { ibT("times new roman"), ibT("liberation serif") };
	static const ibChar* const s_mono[]  = { ibT("courier new"), ibT("liberation mono") };
	static const ibChar* const s_sans[]  = { ibT("arial"), ibT("liberation sans") };
	const bool serif = wanted == ibT("times new roman") || wanted == ibT("times") || wanted == ibT("liberation serif")
		|| (wanted.IsEmpty() && font.m_family == ibFONTFAMILY_ROMAN);
	const bool mono = wanted == ibT("courier new") || wanted == ibT("courier") || wanted == ibT("consolas")
		|| wanted == ibT("lucida console") || wanted == ibT("liberation mono")
		|| (wanted.IsEmpty() && (font.m_family == ibFONTFAMILY_MODERN || font.m_family == ibFONTFAMILY_TELETYPE));
	for (const ibChar* name : serif ? s_serif : mono ? s_mono : s_sans) {
		const ibString substitute(name);
		offer([&](const ibFontFace& face) {
			return face.m_family.IsSameAs(substitute, false) || face.m_typographic.IsSameAs(substitute, false);
		});
	}

	offer([](const ibFontFace&) { return true; });
	return chosen;
}

std::string FileBytes(const ibString& path)
{
	std::ifstream file(ibPathOf(path), std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

/////////////////////////////////////////////////////////////////////////////
// THE PAGES
/////////////////////////////////////////////////////////////////////////////

// A position inside the margins, in the sheet's pixels, as the PDF's points from the margins' corner — the page's
// device origin, past which the sheet is drawn at its scale (Print).
double PageX(double x) { return x * kPoint; }
double PageY(double y) { return y * kPoint; }

ibString TextOf(const ibSpreadsheetCellDescription* cell)
{
	// the text, not the stored form — see the xlsx writer
	return cell != nullptr ? ibBackendLocalization::GetTranslateGetRawLocText(cell->GetValue()) : ibString();
}

// The lines typed into a text; a line break at the very end opens none.
std::vector<ibString> LinesOf(const ibString& text)
{
	std::vector<ibString> lines;
	ibString line;
	for (const ibChar ch : text) {
		if (ch == ibT('\n')) {
			lines.push_back(line);
			line.Clear();
		}
		else if (ch != ibT('\r')) {
			line += ch;
		}
	}
	if (!line.IsEmpty())
		lines.push_back(line);
	return lines;
}

// The dashes of a rule, on and off, in points — for a line that many pixels wide.
std::vector<double> DashesOf(ibSpreadsheetPenStyle style, int width)
{
	const double unit = std::max(width, 1) * kPoint;
	switch (style) {
	case ibPenStyle_Dot:       return { unit, unit };
	case ibPenStyle_ShortDash: return { 3 * unit, 2 * unit };
	case ibPenStyle_LongDash:  return { 6 * unit, 3 * unit };
	case ibPenStyle_DotDash:   return { 6 * unit, 2 * unit, unit, 2 * unit };
	default:                   return {};
	}
}

class Printout {
public:

	// `paper` — how the document says it goes on paper: the paper, its margins, the scale.
	Printout(const ibSpreadsheetDescription& sheet, ibPdfDocument& pdf, const ibPrintParameters& paper)
		: m_sheet(sheet), m_pdf(pdf), m_rows(sheet.GetShownRows()), m_cols(sheet.GetShownCols()), m_paper(paper),
		  m_pageWidth(paper.GetPaperWidth() * kPointsInMillimetre), m_pageHeight(paper.GetPaperHeight() * kPointsInMillimetre) {}

	void Print() {
		MeasureRows();
		Paginate();
		// The margins are the page's and stay as they are, the scale or none; inside them the sheet is drawn at its scale.
		m_pdf.SetDeviceOrigin(m_paper.m_marginLeft * kPointsInMillimetre, m_paper.m_marginTop * kPointsInMillimetre);
		m_pdf.SetUserScale(m_scale, m_scale);
		// The printout's order: a band of rows, its bands of columns left to right, then the next band down.
		for (size_t rowBand = 0; rowBand < m_rowsPerPage.size(); ++rowBand)
			for (size_t colBand = 0; colBand < m_colsPerPage.size(); ++colBand)
				DrawPage(rowBand, colBand);
	}

private:

	// What a sheet's font is drawn in: the first of its faces that reads. ⚠ NONE AT ALL is a refusal, not a page
	// of empty cells — a PDF that silently drops every letter loses the document instead of showing it.
	void UseFont(const ibFont& font) {
		const std::string key = font.m_faceName.ToUtf8() + '|' + std::to_string(font.m_weight) + '|'
			+ std::to_string(font.m_style) + '|' + std::to_string(font.m_family);
		auto known = m_fontOf.find(key);
		if (known == m_fontOf.end()) {
			int number = ibNOT_FOUND;
			for (const ibFontFace* face : FacesFor(font)) {
				const auto added = m_faceOf.find(face);
				number = added != m_faceOf.end() ? added->second : m_pdf.AddFont(FileBytes(face->m_path), face->m_index);
				m_faceOf[face] = number;
				if (number != ibNOT_FOUND)
					break;
			}
			if (number == ibNOT_FOUND)
				ibCoreException::Error(_("A PDF file cannot be written: no TrueType font was found, neither in the program's \"fonts\" folder nor among the system's fonts."));
			known = m_fontOf.emplace(key, number).first;
		}
		m_pdf.SetFont(known->second, font.m_pointSize, font.m_underlined, font.m_strikethrough);
	}

	// What the window's DC answers, in the sheet's pixels: a text's width, and a line's height as a whole number of
	// them — the height the window's rows were made from.
	double Width(const ibString& text) const {
		double width = 0;
		m_pdf.GetTextExtent(text, &width);
		return width / kPoint;
	}

	double CharHeight() const {
		return static_cast<double>(std::lround(m_pdf.GetCharHeight() / kPoint));
	}

	// The width a cell's text takes drawn as it stands — its widest line, and the inset and the margin a line starts
	// from (DrawCellText) — in the sheet's pixels: what the core weighs against the room to the sheet's ends
	// (IsCellWrapped), as the desktop's ibSpreadsheetTextWidth answers it. It sets the cell's font.
	int TextWidth(int row, int col) {
		const ibSpreadsheetCellDescription* cell = m_sheet.GetCell(row, col);
		if (cell == nullptr)
			return 0;
		UseFont(cell->m_style->m_font.Over(ibDefaultSpreadsheetFont()));
		double widest = 0;
		for (const ibString& one : LinesOf(TextOf(cell)))
			widest = std::max(widest, Width(one));
		return static_cast<int>(std::ceil(widest)) + kCellInset + kTextMargin;
	}

	// One line broken at its spaces so no piece is wider than `maxWidth` — ibGrid::WrapTextLine's rule: the space
	// goes with the word before it, and a word wider than the column is cut between its letters, each piece as wide
	// as fits; a space never starts a piece, nor does the second half of a surrogate pair.
	void Wrap(const ibString& line, double maxWidth, std::vector<ibString>& lines) const {
		if (maxWidth <= 0 || line.IsEmpty() || Width(line) <= maxWidth) {
			lines.push_back(line);
			return;
		}
		ibString current;
		size_t at = 0;
		while (at < line.Len()) {
			size_t end = at;
			while (end < line.Len() && line[end] != ibT(' '))
				++end;
			if (end < line.Len())
				++end;
			const ibString word = line.Mid(at, end - at);
			at = end;
			if (!current.IsEmpty()) {
				if (Width(current + word) <= maxWidth) {
					current += word;
					continue;
				}
				lines.push_back(current);
			}
			size_t from = 0;
			if (Width(word) > maxWidth) {
				for (size_t i = 1; i < word.Len(); ++i) {
					const ibChar letter = word[i];
					if (Width(word.Mid(from, i + 1 - from)) > maxWidth && letter != ibT(' ')
						&& !(letter >= 0xDC00 && letter <= 0xDFFF)) {
						lines.push_back(word.Mid(from, i - from));
						from = i;
					}
				}
			}
			current = word.Mid(from);
		}
		if (!current.IsEmpty())
			lines.push_back(current);
	}

	// A line cut to `maxWidth` with an ellipsis at its end, its start or its middle — as the window cuts it.
	ibString Ellipsized(const ibString& line, double maxWidth, ibSpreadsheetCellDescription::ibFitMode mode) const {
		if (Width(line) <= maxWidth)
			return line;
		const ibString ellipsis(static_cast<ibChar>(0x2026));
		double room = maxWidth - Width(ellipsis);
		if (room <= 0)
			return ellipsis;

		std::vector<double> widths(line.Len());
		for (size_t i = 0; i < line.Len(); ++i)
			widths[i] = Width(ibString(line[i]));

		size_t head = 0, tail = 0;
		const bool fromHead = mode != ibSpreadsheetCellDescription::ibFitMode::Mode_EllipsizeStart;
		const bool fromTail = mode != ibSpreadsheetCellDescription::ibFitMode::Mode_EllipsizeEnd;
		for (bool turn = fromHead; head + tail < line.Len(); turn = fromHead && fromTail ? !turn : turn) {
			const double next = turn ? widths[head] : widths[line.Len() - 1 - tail];
			if (next > room)
				break;
			room -= next;
			(turn ? head : tail) += 1;
		}
		return line.Left(head) + ellipsis + line.Right(tail);
	}

	// A line wider than `maxWidth` shown as the `#` that fit in its place, one at least — ibGrid::MaskTextLine's rule.
	ibString Masked(const ibString& line, double maxWidth) const {
		if (line.IsEmpty() || Width(line) <= maxWidth)
			return line;
		const double hash = Width(ibT("#"));
		const size_t count = hash > 0 ? static_cast<size_t>(std::max(1.0, std::floor(maxWidth / hash))) : 1;
		return ibString(static_cast<ibChar>('#'), count);
	}

	// ⭐ THE ROWS AT THE HEIGHTS THE WINDOW SHOWS THEM AT (ibSpreadsheetRowHeight, frmclient's gridEditorDoc.cpp):
	// a row of its own height keeps it; one without is the default row, taller where a cell's text needs more — a
	// larger font, a line break, wrapping. The default row is one line of the default font and the padding is what
	// that leaves, so a line in the default font never makes a row grow.
	void MeasureRows() {
		m_rowHeights.assign(m_rows, s_defaultRowHeight);
		const ibFont ordinary = ibDefaultSpreadsheetFont();
		double padding = 0;
		bool measured = false;

		for (int row = 0; row < m_rows; ++row) {
			if (m_sheet.HasRowSize(row)) {
				m_rowHeights[row] = m_sheet.GetRowSize(row);
				continue;
			}
			int height = s_defaultRowHeight;
			for (int col = 0; col < m_cols; ++col) {
				const ibSpreadsheetCellDescription* cell = m_sheet.GetCell(row, col);
				if (cell == nullptr || cell->IsEmptyValue())
					continue;
				int spanRows = 1, spanCols = 1;
				if (cell->GetSize(&spanRows, &spanCols) < 0 || spanRows > 1 || cell->m_style->m_textOrient == ibOrient_Vertical)
					continue;

				const bool wrap = m_sheet.IsCellWrapped(row, col, [this](int atRow, int atCol) { return TextWidth(atRow, atCol); });
				const double points = cell->m_style->m_font.Over(ordinary).m_pointSize;
				const ibString text = TextOf(cell);
				if (text.IsEmpty())
					continue;
				if (!wrap && text.find(ibT('\n')) == ibString::npos && points <= ordinary.m_pointSize)
					continue;

				if (!measured) {
					UseFont(ordinary);
					padding = s_defaultRowHeight - CharHeight();
					measured = true;
				}
				UseFont(cell->m_style->m_font.Over(ordinary));

				std::vector<ibString> lines = LinesOf(text);
				if (wrap) {
					int width = 0;   // the whole span, and the run of a cell across selection
					const int across = m_sheet.GetCellAcrossCols(row, col, m_cols);
					for (int c = col; c < col + std::max(spanCols, 1) + across; ++c)
						width += m_sheet.GetColSize(c);
					std::vector<ibString> wrapped;
					for (const ibString& one : lines)
						Wrap(one, width - kChromeWrapping, wrapped);
					lines = std::move(wrapped);
				}
				const double need = lines.size() * CharHeight() + padding;
				height = std::max(height, static_cast<int>(std::ceil(need)));
			}
			m_rowHeights[row] = height;
		}
	}

	// ⭐ A PAGE BREAK MAY NOT FALL INSIDE A MERGED CELL: a covered cell holds the negative offset to the cell that
	// owns it, so the break belongs at that owner and the whole block goes over — one that fits the page's `room`: a
	// bigger one is torn wherever it starts, and moves no break (gridPrintout's RowBreakAt, #808).
	int RowBreakAt(int row, int room) const {
		int highest = row;
		for (int col = 0; col < m_cols; ++col) {
			int spanRows = 0, spanCols = 0;
			if (m_sheet.GetCellSize(row, col, &spanRows, &spanCols) >= 0 || row + spanRows >= highest)
				continue;
			const int owner = row + spanRows;
			int blockRows = 0, blockCols = 0;
			m_sheet.GetCellSize(owner, col + spanCols, &blockRows, &blockCols);
			int height = 0;
			for (int i = owner; i < std::min(owner + blockRows, m_rows); ++i)
				height += m_rowHeights[i];
			if (height <= room)
				highest = owner;
		}
		return highest;
	}

	int ColBreakAt(int col, int room) const {
		int leftmost = col;
		for (int row = 0; row < m_rows; ++row) {
			int spanRows = 0, spanCols = 0;
			if (m_sheet.GetCellSize(row, col, &spanRows, &spanCols) >= 0 || col + spanCols >= leftmost)
				continue;
			const int owner = col + spanCols;
			int blockRows = 0, blockCols = 0;
			m_sheet.GetCellSize(row + spanRows, owner, &blockRows, &blockCols);
			int width = 0;
			for (int i = owner; i < std::min(owner + blockCols, m_cols); ++i)
				width += m_sheet.GetColSize(i);
			if (width <= room)
				leftmost = owner;
		}
		return leftmost;
	}

	// ⭐⭐ THE BANDS, as the printout cuts them (gridPrintout's OnPreparePrinting, where each rule has its story): the
	// whole sheet is walked; the largest break is the sheet's extent and not a break; a block wider or taller than
	// the page is torn where the page ends; and a break is taken only if it moves.
	void Paginate() {
		// margins wider than a till roll leave it a pixel, not a page of no room the sheet is cut into forever
		const int pageWidth = std::max(1, static_cast<int>((m_pageWidth - (m_paper.m_marginLeft + m_paper.m_marginRight) * kPointsInMillimetre) / kPoint));
		const int pageHeight = std::max(1, static_cast<int>((m_pageHeight - (m_paper.m_marginTop + m_paper.m_marginBottom) * kPointsInMillimetre) / kPoint));

		// ⭐ AT THE DOCUMENT'S SCALE, as the printout draws it (gridPrintout's ArrangePage): a fit only ever shrinks — a
		// sheet smaller than the page keeps its size. The room is the page over the scale: at a scale below 1 more
		// columns and rows go on a page. ⚠ The room is never rounded below the sheet's width or height where the sheet
		// goes across or down in one page at that scale, or its last column or row would go to a page of its own — the
		// one thing fitting is asked to prevent.
		int sheetWidth = 0, sheetHeight = 0;
		for (int col = 0; col < m_cols; ++col)
			sheetWidth += m_sheet.GetColSize(col);
		for (int row = 0; row < m_rows; ++row)
			sheetHeight += m_rowHeights[row];
		m_scale = m_paper.GetScale(pageWidth, pageHeight, sheetWidth, sheetHeight);
		int roomWidth = static_cast<int>(pageWidth / m_scale);
		int roomHeight = static_cast<int>(pageHeight / m_scale);
		// (half a pixel of slack: a fit's scale is the page over the sheet, and back it may come a hair over the page)
		if (roomWidth < sheetWidth && sheetWidth * m_scale <= pageWidth + 0.5)
			roomWidth = sheetWidth;
		if (roomHeight < sheetHeight && sheetHeight * m_scale <= pageHeight + 0.5)
			roomHeight = sheetHeight;

		m_colsPerPage.assign(1, 0);
		const int colExtent = m_sheet.GetMaxColBrake();
		for (int i = 0, width = 0; i < m_cols; ++i) {
			const int size = m_sheet.GetColSize(i);
			const bool asked = m_colsPerPage.back() != i && i != colExtent && m_sheet.IsColBrake(i);
			if (width + size > roomWidth || asked) {
				int at = ColBreakAt(i, roomWidth);
				if (at <= m_colsPerPage.back())
					at = i;
				if (at > m_colsPerPage.back()) {
					m_colsPerPage.push_back(at);
					width = 0;
					i = at - 1;
					continue;
				}
			}
			width += size;
		}

		m_rowsPerPage.assign(1, 0);
		const int rowExtent = m_sheet.GetMaxRowBrake();
		for (int i = 0, height = 0; i < m_rows; ++i) {
			const int size = m_rowHeights[i];
			const bool asked = m_rowsPerPage.back() != i && i != rowExtent && m_sheet.IsRowBrake(i);
			if (height + size > roomHeight || asked) {
				int at = RowBreakAt(i, roomHeight);
				if (at <= m_rowsPerPage.back())
					at = i;
				if (at > m_rowsPerPage.back()) {
					m_rowsPerPage.push_back(at);
					height = 0;
					i = at - 1;
					continue;
				}
			}
			height += size;
		}
	}

	enum class Pass { Fill, Text, Rule };

	void DrawPage(size_t rowBand, size_t colBand) {
		const int fromRow = m_rowsPerPage[rowBand];
		const int toRow = rowBand + 1 < m_rowsPerPage.size() ? m_rowsPerPage[rowBand + 1] : m_rows;
		const int fromCol = m_colsPerPage[colBand];
		const int toCol = colBand + 1 < m_colsPerPage.size() ? m_colsPerPage[colBand + 1] : m_cols;

		// Where each column and row of the band begins on the page, and where the last one ends.
		std::vector<double> colX(1, 0), rowY(1, 0);
		for (int col = fromCol; col < toCol; ++col)
			colX.push_back(colX.back() + m_sheet.GetColSize(col));
		for (int row = fromRow; row < toRow; ++row)
			rowY.push_back(rowY.back() + m_rowHeights[row]);

		m_pdf.StartPage(m_pageWidth, m_pageHeight);
		for (const Pass pass : { Pass::Fill, Pass::Text, Pass::Rule }) {
			for (int row = fromRow; row < toRow; ++row) {
				for (int col = fromCol; col < toCol; ++col) {
					int spanRows = 1, spanCols = 1;
					const int span = m_sheet.GetCellSize(row, col, &spanRows, &spanCols);
					const ibSpreadsheetCellDescription* cell = m_sheet.GetCell(row, col);
					if (span < 0 || cell == nullptr)
						continue;   // covered by a merge, or nothing there

					// ⚠ ONLY AS FAR AS THIS PAGE GOES: a block torn by the pagination is drawn inside its band.
					const int lastRow = span > 0 ? std::min(row + spanRows, toRow) : row + 1;
					const int lastCol = span > 0 ? std::min(col + spanCols, toCol) : col + 1;
					const double x = colX[col - fromCol], w = colX[lastCol - fromCol] - x;
					const double y = rowY[row - fromRow], h = rowY[lastRow - fromRow] - y;
					if (w <= 0 || h <= 0)
						continue;   // a hidden row or column

					switch (pass) {
					case Pass::Fill: DrawFill(cell, x, y, w, h); break;
					case Pass::Text: DrawCellText(cell, row, col, x, y, w, h, fromCol, toCol, colX); break;
					case Pass::Rule: DrawRules(cell, x, y, w, h); break;
					}
				}
			}
		}
		DrawPictures(fromRow, toRow, fromCol, toCol, colX, rowY);
		m_pdf.EndPage();
	}

	// ⭐ THE PICTURES OVER THE CELLS, after them, on every page their place crosses — each cut to the page's band, so a
	// picture torn by the pagination continues on the next page as a table does. Its place is its corners: a row's top
	// and its offset, a column's left and its offset; a row or a column past the band's is measured on from its edge.
	void DrawPictures(int fromRow, int toRow, int fromCol, int toCol,
		const std::vector<double>& colX, const std::vector<double>& rowY) {
		const auto left = [&](int col) {
			double at = 0;
			if (col >= fromCol)
				for (int c = fromCol; c < col; ++c) at += c < toCol ? colX[c - fromCol + 1] - colX[c - fromCol] : m_sheet.GetColSize(c);
			else
				for (int c = col; c < fromCol; ++c) at -= m_sheet.GetColSize(c);
			return at;
		};
		const auto top = [&](int row) {
			double at = 0;
			if (row >= fromRow)
				for (int r = fromRow; r < row; ++r) at += r < toRow ? rowY[r - fromRow + 1] - rowY[r - fromRow] : RowHeight(r);
			else
				for (int r = row; r < fromRow; ++r) at -= RowHeight(r);
			return at;
		};
		const double bandWidth = colX.back(), bandHeight = rowY.back();
		for (int idx = 0; idx < m_sheet.GetDrawingCount(); ++idx) {
			const ibSpreadsheetDrawingDescription* drawing = m_sheet.GetDrawingByIdx(idx);
			const double x = left(drawing->m_from.m_col) + drawing->m_from.m_colOffset;
			const double y = top(drawing->m_from.m_row) + drawing->m_from.m_rowOffset;
			const double w = left(drawing->m_to.m_col) + drawing->m_to.m_colOffset - x;
			const double h = top(drawing->m_to.m_row) + drawing->m_to.m_rowOffset - y;
			// …a level line's box has no height, one straight down no width: on the page's own edge it is on the page
			const double thin = drawing->m_type == ibDrawingType_Line ? 0.5 : 0.0;
			if (x >= bandWidth || y >= bandHeight || x + w + thin <= 0 || y + h + thin <= 0)
				continue;   // not on this page
			// cut to the box (a picture at its own size larger than it) and to the page's band
			const double clipX = std::max(0.0, x), clipY = std::max(0.0, y);
			const double clipW = std::min(bandWidth, x + w) - clipX, clipH = std::min(bandHeight, y + h) - clipY;
			m_pdf.SetClippingRegion(PageX(clipX), PageY(clipY), clipW * kPoint, clipH * kPoint);
			// …what it shows, by its type
			ibRect drawn;
			if (drawing->m_type == ibDrawingType_Picture
				&& drawing->m_picture.GetDrawRect(ibSize((int)std::lround(w), (int)std::lround(h)), drawn))
				m_pdf.DrawPicture(drawing->m_picture.m_picture, PageX(x + drawn.m_x), PageY(y + drawn.m_y), drawn.m_width * kPoint, drawn.m_height * kPoint);
			else if (drawing->m_type == ibDrawingType_Rectangle && drawing->m_shape.m_backgroundColour.IsOk()) {
				m_pdf.SetBrush(drawing->m_shape.m_backgroundColour);
				m_pdf.DrawRectangle(PageX(x), PageY(y), w * kPoint, h * kPoint);
			}
			m_pdf.DestroyClippingRegion();
			// ⭐ …and the line round its box, with nothing in it too — as a cell's edges are drawn — cut to the page's band
			// only, wide by the line: cut to the box, the line standing on its edge lost its outer half.
			const double pad = std::max(drawing->m_border.m_width, 1);
			m_pdf.SetClippingRegion(PageX(-pad), PageY(-pad), (bandWidth + 2 * pad) * kPoint, (bandHeight + 2 * pad) * kPoint);
			const double edges[4][4] = {
				{ x, y, x, y + h }, { x + w, y, x + w, y + h }, { x, y, x + w, y }, { x, y + h, x + w, y + h } };
			if (drawing->m_type == ibDrawingType_Line)   // …its own, across the box
				DrawRule(drawing->m_border, x, drawing->m_shape.m_rising ? y + h : y, x + w, drawing->m_shape.m_rising ? y : y + h);
			else for (const auto& edge : edges)
				DrawRule(drawing->m_border, edge[0], edge[1], edge[2], edge[3]);
			m_pdf.DestroyClippingRegion();
		}
	}

	int RowHeight(int row) const {
		return row < m_rows ? m_rowHeights[row] : (m_sheet.HasRowSize(row) ? m_sheet.GetRowSize(row) : s_defaultRowHeight);
	}

	// The page is white already: a fill is drawn only where a cell has a colour of its own.
	void DrawFill(const ibSpreadsheetCellDescription* cell, double x, double y, double w, double h) {
		const ibColour& colour = cell->m_style->m_backgroundColour;
		if (!colour.IsOk() || colour == ibDefaultSpreadsheetBackgroundColour())
			return;
		m_pdf.SetBrush(colour);
		m_pdf.DrawRectangle(PageX(x), PageY(y), w * kPoint, h * kPoint);
	}

	// The four edges, held left, right, top, bottom — on the cell's own lines, the merged block's for a merge.
	void DrawRules(const ibSpreadsheetCellDescription* cell, double x, double y, double w, double h) {
		const double edges[4][4] = {
			{ x, y, x, y + h }, { x + w, y, x + w, y + h }, { x, y, x + w, y }, { x, y + h, x + w, y + h } };
		for (int i = 0; i < 4; ++i)
			DrawRule(cell->m_style->m_borderAt[i], edges[i][0], edges[i][1], edges[i][2], edges[i][3]);
	}

	// …one of them, a cell's or a picture's: nothing where it is not drawn.
	void DrawRule(const ibSpreadsheetBorderDescription& border, double x1, double y1, double x2, double y2) {
		if (border.m_style == ibPenStyle_Transparent)
			return;
		m_pdf.SetPen(border.m_colour.IsOk() ? border.m_colour : ibDefaultSpreadsheetTextColour(),
			std::max(border.m_width, 1) * kPoint, DashesOf(border.m_style, border.m_width));
		m_pdf.DrawLine(PageX(x1), PageY(y1), PageX(x2), PageY(y2));
	}

	// ⭐ A CELL'S TEXT AS ibGrid::DrawTextRectangle PLACES IT, in the rectangle the printout gives it (its left
	// two pixels off): the lines stacked from where the vertical alignment puts the block, each line where the
	// horizontal one puts it, a line after the first drawn only if it fits whole, the whole cut to what the cell
	// may cover. Turned on its side, the same with the two directions exchanged.
	void DrawCellText(const ibSpreadsheetCellDescription* cell, int row, int col,
		double x, double y, double w, double h, int fromCol, int toCol, const std::vector<double>& colX) {
		const ibString text = TextOf(cell);
		if (text.IsEmpty())
			return;

		const auto textWidth = [this](int atRow, int atCol) { return TextWidth(atRow, atCol); };
		int colsLeft = 0, colsRight = 0;
		m_sheet.GetCellOverflowCols(row, col, fromCol, toCol, &colsLeft, &colsRight, textWidth);
		const bool wrapped = m_sheet.IsCellWrapped(row, col, textWidth);
		int spanCols = 1;
		m_sheet.GetCellSize(row, col, nullptr, &spanCols);

		// …the cell's font after the core's questions: a text measured sets its own, a cell beside it among them
		UseFont(cell->m_style->m_font.Over(ibDefaultSpreadsheetFont()));
		m_pdf.SetTextForeground(cell->m_style->m_textColour.IsOk() ? cell->m_style->m_textColour : ibDefaultSpreadsheetTextColour());

		// ⭐ A CELL ACROSS SELECTION IS PLACED IN ITS RUN (GetCellAcrossCols), as in one cell: aligned and broken
		// across the columns it gives, as the screen and the printout place it
		const int across = m_sheet.GetCellAcrossCols(row, col, toCol);
		const double runRight = across > 0 ? colX[col + spanCols + across - fromCol] : x + w;
		const double rx = x + kCellInset, rw = runRight - x - kCellInset, ry = y, rh = h;
		const bool vertical = cell->m_style->m_textOrient == ibOrient_Vertical;
		const auto mode = cell->m_style->m_fitMode;
		const double room = (vertical ? rh : rw) - 2 * kTextMargin;

		std::vector<ibString> lines;
		for (const ibString& one : LinesOf(text)) {
			if (wrapped)
				Wrap(one, room, lines);
			else if (mode == ibSpreadsheetCellDescription::ibFitMode::Mode_EllipsizeStart
				|| mode == ibSpreadsheetCellDescription::ibFitMode::Mode_EllipsizeMiddle
				|| mode == ibSpreadsheetCellDescription::ibFitMode::Mode_EllipsizeEnd)
				lines.push_back(Ellipsized(one, room, mode));
			else if (mode == ibSpreadsheetCellDescription::ibFitMode::Mode_Mask)
				lines.push_back(Masked(one, room));
			else
				lines.push_back(one);
		}
		if (lines.empty())
			return;

		// ⭐ LET OUT OVER THE NEIGHBOURS as the screen runs it on (GetCellOverflowCols): Auto that does not break,
		// over the empty cells after it, before it or both, as it is aligned, as far as this page's band — or a cell across
		// selection, over its run. The text is placed in the cell all the same, and only its cut moves.
		const double clipLeft = colsLeft > 0 ? colX[col - colsLeft - fromCol] : rx;
		const double clipRight = colsRight > 0 ? colX[col + spanCols + colsRight - fromCol] : rx + rw;
		m_pdf.SetClippingRegion(PageX(clipLeft), PageY(ry), (clipRight - clipLeft) * kPoint, rh * kPoint);

		const double lineHeight = CharHeight();
		const double block = lines.size() * lineHeight;
		const int horz = cell->m_style->m_alignHorz, vert = cell->m_style->m_alignVert;

		if (!vertical) {
			double ty = vert == ibAlignmentVert_Bottom ? ry + rh - block
				: vert == ibAlignmentVert_Center ? ry + (rh - block) / 2 : ry;
			for (size_t l = 0; l < lines.size(); ++l) {
				if (l > 0 && ty + lineHeight > ry + rh)
					break;
				if (!lines[l].IsEmpty()) {
					const double lineWidth = Width(lines[l]);
					const double tx = horz == ibAlignmentHorz_Right ? rx + rw - lineWidth - kTextMargin
						: horz == ibAlignmentHorz_Center ? rx + (rw - lineWidth) / 2 : rx + kTextMargin;
					m_pdf.DrawText(lines[l], PageX(tx), PageY(ty));
				}
				ty += lineHeight;
			}
		}
		else {
			double tx = vert == ibAlignmentVert_Bottom ? rx + rw - block - kTextMargin
				: vert == ibAlignmentVert_Center ? rx + (rw - block) / 2 : rx + kTextMargin;
			for (size_t l = 0; l < lines.size(); ++l) {
				if (l > 0 && tx + lineHeight > rx + rw)
					break;
				if (!lines[l].IsEmpty()) {
					const double lineWidth = Width(lines[l]);
					const double ty = horz == ibAlignmentHorz_Right ? ry + lineWidth + kTextMargin
						: horz == ibAlignmentHorz_Center ? ry + rh - (rh - lineWidth) / 2 : ry + rh - kTextMargin;
					m_pdf.DrawRotatedText(lines[l], PageX(tx), PageY(ty), 90);
				}
				tx += lineHeight;
			}
		}
		m_pdf.DestroyClippingRegion();
	}

	const ibSpreadsheetDescription& m_sheet;
	ibPdfDocument& m_pdf;
	const int m_rows;
	const int m_cols;
	const ibPrintParameters m_paper;
	const double m_pageWidth;         // the paper, turned as it is printed, in points
	const double m_pageHeight;
	double m_scale = 1.0;             // the document's: 1 as it is, below it fitted or a smaller percent

	std::vector<int> m_rowHeights;
	std::vector<int> m_colsPerPage;   // the first column of each band
	std::vector<int> m_rowsPerPage;   // the first row of each band

	std::map<std::string, int> m_fontOf;          // a sheet's font → the document's
	std::map<const ibFontFace*, int> m_faceOf;    // a face → the document's font made of it, ibNOT_FOUND if it would not read
};

} // namespace

bool ibSheetFormatPdf::Read(std::istream& /*input*/, ibSpreadsheetDescription& /*sheet*/) const
{
	// See the header: a PDF is a picture of a page, not a sheet.
	return false;
}

bool ibSheetFormatPdf::Write(std::ostream& output, const ibSpreadsheetDescription& sheet) const
{
	ibPdfDocument pdf(output);
	Printout(sheet, pdf, ibPrintParameters()).Print();
	return pdf.Close();
}

bool ibSheetFormatPdf::Write(std::ostream& output, const ibSpreadsheetObject& document) const
{
	// …the document's: its sheet on the paper, at the margins and the scale it says.
	ibPdfDocument pdf(output);
	Printout(document.GetSpreadsheetDesc(), pdf, document.GetPrintParameters()).Print();
	return pdf.Close();
}

///////////////////////////////////////////////////////////////////////////////
//							Runtime register
///////////////////////////////////////////////////////////////////////////////

SHEET_FORMAT_REGISTER(ibSheetFormatPdf);
